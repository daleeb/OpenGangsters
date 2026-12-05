// The planning book's order-cost refusal gates â€” World glue
// over core/orders/group_time (0x4917D0 GroupTime for team orders) and the
// lawyer's 0x760880 order gate.
#include "core/orders/group_time.h"
#include "core/sim/election.h"
#include "core/sim/pool_pick.h"
#include "core/sim/world.h"

namespace goc::core {

namespace {

bool is_crew_head(const Entity& e) {
    return e.kind == EntityKind::Person && e.alive &&
           (e.raw_tag == 28 || e.raw_tag == 31);
}

bool money_kind(OrderKind k) {
    return k == OrderKind::BuyPremises || k == OrderKind::DeliverMoney ||
           k == OrderKind::SetUpBusiness || k == OrderKind::BribePerson;
}

}  // namespace

bool World::group_time_team(std::size_t g, std::size_t unit_index, GroupTimeTeam& team,
                            std::vector<Order>& held, std::size_t skip_entry) const {
    if (g >= gangs_.size()) return false;
    const auto& all = entities_.all();
    if (unit_index >= all.size()) return false;
    // The team: the booked person's crew head (a lieutenant / boss books on
    // his own team; a member's order runs under his head's team, the
    // retail book's team granularity). No head = no team object to price.
    const std::uint32_t u1 = static_cast<std::uint32_t>(unit_index) + 1;
    const std::uint32_t head1 = is_crew_head(all[unit_index]) ? u1 : top_crew_head(u1);
    if (head1 == 0) return false;
    const Entity& head = all[head1 - 1];

    team.cash = gangs_[g].cash;
    team.ai_gang = !gangs_[g].human;   // 0x46C4B0
    for (int i = 0; i < 5; ++i) team.guns += head.lt_armory[static_cast<std::size_t>(i)];
    team.bombs = head.lt_armory[5];
    // KIT1 (GOCS v109): the team's cars are the car entities on the head's +0x220 list.
    if (held_car_count(all, head1) > 0) team.car = true;
    // team +0x250: the team's position = the head's fine cell (reduction:
    // the retail team object's own position word is not modeled; retail's
    // pass 3 leaves +0x250 at the last packed order's start, the recode
    // re-reads the head every run).
    team.from_col = head.fine_col;
    team.from_row = head.fine_row;
    team.from_sub_x = head.sub_x;
    team.from_sub_y = head.sub_y;
    // (lane DSP1): a posted man is on the posted list +0x1BC (0x6CFB30),
    // not on the team's +0x1A0, so he is not in the +0x1AC count.
    std::vector<char> posted(all.size() + 1, 0);
    if (grid_)
        for (const Cell& c : grid_->cells())
            if (c.runner_entity > 0 && c.runner_entity <= all.size()) posted[c.runner_entity] = 1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& m = all[i];
        if (m.kind == EntityKind::Person && m.alive && i + 1 != head1 &&
            m.crew_leader_index1 == head1 && !posted[i + 1]) {
            ++team.people;   // the +0x1A0 member list count
            team.members.push_back(static_cast<std::uint32_t>(i) + 1);   // 0x407054
        }
    }
    // In planning the team's list holds its booked entries (any member's),
    // in booking order (the +0x68 counter); live bookings replace the
    // unit's queue (route_order), so the new order is the whole list.
    held.clear();
    if (planning() && g < week_plans_.size()) {
        std::size_t entry_i = 0;
        for (const CapturedOrder& c : week_plans_[g].entries) {
            if (entry_i++ == skip_entry) continue;   // 1f: the dial leaves a pending duplicate out
            if (c.unit_index1 == 0 || c.unit_index1 > all.size()) continue;
            const std::uint32_t h =
                is_crew_head(all[c.unit_index1 - 1]) ? c.unit_index1
                                                     : top_crew_head(c.unit_index1);
            if (h == head1) {
                held.push_back(c.order);
                // A card booked on a preferred man (gang_page: unit = pref) carries
                // him as its +0x58 assignee; the head's own bookings carry none.
                team.assignees.push_back(c.unit_index1 != head1 ? c.unit_index1 : 0u);
            } else if (money_kind(c.order.kind))
                team.others_money += c.order.money;   // the other teams' lists
        }
    }
    return true;
}

void World::group_time_env(OrderTimeEnv& env, bool draw) const {
    env.grid = grid_ ? &*grid_ : nullptr;
    env.entities = &entities_;
    env.crimes = crime_table_;
    // The 0x4A1FB0 list sorts draw the shared LCG at booking.
    env.rng = draw ? rng_.get() : nullptr;
    // 0x609060: type 0, +0x28 bit 0, shape != 54, a walkable quadrant row.
    const CityGrid* grid = env.grid;
    const MovementSystem* mv = &movement_;
    env.walkable = [grid, mv](int c, int r) {
        if (!grid || c < 0 || r < 0) return false;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0 || !(cl->attr & 1u) || cl->shape == 54) return false;
        const auto& quads = mv->walk_quad_rows();
        return cl->shape < quads.size() && quads[cl->shape] != 0;
    };
}

int World::team_time_used(std::size_t g, std::size_t unit_index, std::size_t skip_entry) const {
    GroupTimeTeam team;
    std::vector<Order> held;
    if (!group_time_team(g, unit_index, team, held, skip_entry) || held.empty()) return 0;
    for (const Order& h : held) team.orders.push_back(&h);
    OrderTimeEnv env;
    group_time_env(env, false);
    const int r = group_time_check(team, env);
    return r > 0 ? r : 0;
}

int World::booking_refusal(std::size_t g, std::size_t unit_index, Order& o) {
    GroupTimeTeam team;
    std::vector<Order> held;
    if (!group_time_team(g, unit_index, team, held)) return kRefusalNone;
    for (const Order& h : held) team.orders.push_back(&h);
    team.orders.push_back(&o);
    // The new order's +0x58 assignee (the preferred man it is booked on).
    {
        const std::uint32_t u1 = static_cast<std::uint32_t>(unit_index) + 1;
        team.assignees.resize(held.size(), 0u);
        team.assignees.push_back(u1 != booking_head1(unit_index) ? u1 : 0u);
    }

    OrderTimeEnv env;
    group_time_env(env, true);
    int r = group_time_check(team, env);
    // 0x5B9C00: a -1/-2 on an area order runs the 0x492E80 trim.
    if (r == kRefusalNotEnoughTime || r == kRefusalNotEnoughPeople) {
        switch (o.kind) {
            case OrderKind::Explore: case OrderKind::ExtortBusiness:
            case OrderKind::CollectProtection: case OrderKind::IntimidatePerson:
            case OrderKind::Recruit:
                r = only_this_much(team, &o, env);
                break;
            default:
                break;
        }
    }
    store_bombs_counted(unit_index, team);
    return r >= 0 ? kRefusalNone : r;
}

int World::rerun_team_after_cancel(std::size_t g, std::size_t unit_index) {
    GroupTimeTeam team;
    std::vector<Order> held;
    if (!group_time_team(g, unit_index, team, held)) return kRefusalNone;
    for (const Order& h : held) team.orders.push_back(&h);
    OrderTimeEnv env;
    group_time_env(env, true);
    const int r = team.orders.empty() ? 0 : group_time_check(team, env);
    store_bombs_counted(unit_index, team);
    return r >= 0 ? kRefusalNone : r;
}

// Every 0x4917D0 run leaves team +0x19C (the Bomb count of that run); the team record
// is the booked man's crew head (group_time_team).
void World::store_bombs_counted(std::size_t unit_index, const GroupTimeTeam& team) {
    const std::uint32_t h1 = booking_head1(unit_index);
    auto& all = entities_.all_mutable();
    if (h1 != 0 && h1 <= all.size()) all[h1 - 1].lt_bombs_counted = team.bombs_counted;
}

// The team a booking prices, as group_time_team picks it.
std::uint32_t World::booking_head1(std::size_t unit_index) const {
    const auto& all = entities_.all();
    if (unit_index >= all.size()) return 0;
    const std::uint32_t u1 = static_cast<std::uint32_t>(unit_index) + 1;
    return is_crew_head(all[unit_index]) ? u1 : top_crew_head(u1);
}

// 0x5B9C00 mode 1 (@0x5BA03E-@0x5BA083: card +0x2DD0 == 21, team = card +0x2E28, gang =
// team +0x74): if (team+0x198 - team+0x19C <= 0 && gang+0x340 != 0 && team+0x198 < 200)
// { gang+0x340 -= 1; team+0x198 += 1; } then 0x4917D0. 0x682450 (the network submit, kind
// 25, @0x6825F2-@0x682620) runs the same move.
void World::book_team_bomb(std::size_t /*g*/, std::size_t unit_index, const Order& o) {
    if (o.kind != OrderKind::BombBusiness) return;
    const std::uint32_t h1 = booking_head1(unit_index);
    auto& all = entities_.all_mutable();
    if (h1 == 0 || h1 > all.size()) return;
    Entity& head = all[h1 - 1];
    if (head.gang < 0) return;
    const std::size_t hg = static_cast<std::size_t>(head.gang);
    if (armories_.size() < (hg + 1) * kArmorySlots) return;
    std::int32_t& pool = armories_[hg * kArmorySlots + kArmoryBomb];
    std::int32_t& held = head.lt_armory[5];
    if (held - head.lt_bombs_counted <= 0 && pool != 0 && held < 200) {
        --pool;
        ++held;
    }
}

// 0x5BA630 mode 1 (@0x5BA6CF-@0x5BA709), once 0x48FAE0 has removed the order and 0x4917D0
// re-counted +0x19C: if (team+0x198 - team+0x19C > 0 && gang+0x340 < 200)
// { team+0x198 -= 1; gang+0x340 += 1; }.
void World::unbook_team_bomb(std::size_t /*g*/, std::uint32_t unit_index1) {
    if (unit_index1 == 0) return;
    const std::uint32_t h1 = booking_head1(unit_index1 - 1);
    auto& all = entities_.all_mutable();
    if (h1 == 0 || h1 > all.size()) return;
    Entity& head = all[h1 - 1];
    if (head.gang < 0) return;
    const std::size_t hg = static_cast<std::size_t>(head.gang);
    if (armories_.size() < (hg + 1) * kArmorySlots) return;
    std::int32_t& pool = armories_[hg * kArmorySlots + kArmoryBomb];
    std::int32_t& held = head.lt_armory[5];
    if (held - head.lt_bombs_counted > 0 && pool < 200) {
        --held;
        ++pool;
    }
}

// 1b.2 (0x48F860): the duplicate press APPENDS the order with no gate run.
std::size_t World::plan_book_raw(std::size_t g, std::size_t unit_index, const Order& o) {
    if (g >= week_plans_.size()) return SIZE_MAX;
    plan_append(g, unit_index, o);
    return week_plans_[g].entries.size() - 1;
}

// 1b.3 (0x5B9C00 L139 = 0x4917D0, the return dropped): one run over the team's list
// as it stands; it draws the shared LCG and stores team +0x19C.
int World::plan_group_time(std::size_t g, std::size_t unit_index) {
    return rerun_team_after_cancel(g, unit_index);
}

// 1d (0x5B9C00, the YES re-entry): the Bomb move reads the +0x19C the
// duplicate press stored (it counted the entry), 0x4917D0 runs over the list WITH the entry,
// and a refusal removes the entry (0x48FAE0 only - no Bomb hand-back) after the -1 / -2
// trim (0x492E80). The entry is lifted off the plan for the run because booking_refusal
// prices the order it is handed as the list's last member; it goes back at its index.
int World::plan_gate_booked(std::size_t g, std::size_t entry, Order* trimmed) {
    if (g >= week_plans_.size() || entry >= week_plans_[g].entries.size()) return kRefusalNone;
    auto& es = week_plans_[g].entries;
    const CapturedOrder cap = es[entry];
    if (cap.unit_index1 == 0) return kRefusalNone;
    const std::size_t unit = cap.unit_index1 - 1;
    book_team_bomb(g, unit, cap.order);
    es.erase(es.begin() + static_cast<std::ptrdiff_t>(entry));
    Order probe = cap.order;
    const int r = booking_refusal(g, unit, probe);
    if (r != kRefusalNone) {
        if (trimmed && r == kRefusalOnlyThisMuch) *trimmed = probe;
        return r;
    }
    es.insert(es.begin() + static_cast<std::ptrdiff_t>(entry), cap);
    return kRefusalNone;
}

int World::plan_assign(std::size_t g, std::size_t unit_index, const Order& o,
                       Order* trimmed) {
    if (g >= week_plans_.size()) return kRefusalNone;
    book_team_bomb(g, unit_index, o);   // 0x5B9C00 ahead of 0x4917D0
    Order probe = o;
    const int r = booking_refusal(g, unit_index, probe);
    if (r != kRefusalNone) {
        // 0x48FAE0 removes the order again; -10 hands the trimmed area back.
        if (trimmed && r == kRefusalOnlyThisMuch) *trimmed = probe;
        return r;
    }
    plan_append(g, unit_index, o);
    return kRefusalNone;
}

// (lane DSP1). The human weekly 0x6D6860 runs 0x48FF60 (thunk 0x407ED7) on
// every team of the gang (item 4), as the AI planner does. 0x48FF60:
//  - prices the team's list with 0x4917D0's bin-packer, 0x493230 per bin list
//    (@0x490DCE / @0x490E32 / @0x490E9A / @0x490F02): each binned order gets a person row
//    and a start slot (24 slots of 500 sim-ms) on the team's +0x240 rows;
//  - takes men off the team's pool +0x1A0 with 0x49B540 (thunk 0x401BBD) and unlinks
//    them (0x4A1740): first each preferred man's group (its crew - 1 more), then each
//    whole-week order (t == 12000; its crew, the team itself leading only when the crew
//    passes the pool count +0x1AC), then one man per row (the +0x248 row loop before
//    @0x491591); when the pool is spent the team record itself takes the place once (the
//    v208 latch);
//  - runs 0x494410 (the arming) and 0x496310 (thunk 0x404877, @0x491591): rows whose
//    current record is the same order form one group, 0x495C00 picks the group's head
//    (class 31 over 28 over 29; the others become his men, +0xBC = the head) and
//    0x4C8BB0 @0x496A44 hands him the order. 0x496310 runs again whenever a squad comes
//    back (+0x179, the team tick 0x496DF0), so each row's records are handed in slot order.
// C17.2 confirmed the chain at run time for the AI (23 kept Collects -> 23 heads).
// The recode put every team booking on the booked unit, the lieutenant (gang_page: unit =
// sel_ent): his men stood all week at the muster (the 1.2 playtest's two reports).
// The start slot is the row's order, not a clock: 0x496310 hands a row's first unhanded
// record whatever the time, and the team's current-slot word +0x244 (0x496DF0 L26) has no
// reader (writers 0x496DF0 / 0x48C950 / 0x48E140, save / load 0x498B80 / 0x497A30 only).
// So each man's queue is his row's orders in slot order and nothing new is saved.
// The packing run (lane DSP1 follow-up, main's rulings 2026-12-01):
//  - 0x48FF60 runs only the packer at the commit, not 0x4917D0's pass 1 money / guns / bomb
//    tests, so those are neutralised here (cash, bombs, the AI byte).
//  - A preferred man's orders are not binned (0x4917D0 L365: +0x58 set -> LABEL_33, pass 2's
//    groups) and his group takes its largest crew off the rows (pass 3: +0x1AC - Î£whole -
//    Î£group + 1, v113): the run packs the head's own bookings over that many rows. 0x48FF60's
//    v199 loop then picks the group's crew - 1 more men off the pool as his men (+0xBC =
//    him): written as his seats.
//  - Dropped, as retail: an order whose row has no man (the pool spent and the v208 latch
//    used: the second failed pick jumps to loc_4909F7 @0x49145C, which frees the locals
//    and returns 0 - 0x496310 is not reached and the row's records are never handed),
//    and an order the packer could not place (its bin list freed after a negative
//    0x493230, @0x490DCE / @0x490E32 / @0x490E9A / @0x490F02). 0x6D6860 ignores the
//    return; no bark, Msg or result row is made (the schedule is deleted unreported at
//    the week's end, 0x4C3AA0), so the player sees only the order not done.
//    REDUCTION: retail's early return also skips the commit's 0x496310 for the team's other
//    rows (they wait for a later +0x179); the recode hands those rows as usual.
// REDUCTIONS / CHOICES:
//  - 0x49B540 scores the pool with the gang's per-tier skill masks (the ctor
//    0x6CAB20 constants, pool_pick.h) and draws one rand per pick, at the tier of
//    byte_79D538; a group takes crew - 2 men; the first failed group / whole-week pick, or
//    the second failed row pick, aborts the commit for the team (@0x4909F7). CHOICE (until)
//    : the pool's list order is entity order.
//  - A crew-n order on rows r..r+n-1 goes to the rows' best-class man (the lieutenant over
//    a class-28 sub-head over a hood, else row r's man); the other row men are his seats
//    (MeetingSystem::finish makes them his squad). The seat men keep their own row orders
//    under the squad copy (OrderSystem::clone_to_squad), and the squad lets them go when
//    the head's next order is his own (hold_for_squad, 0x4C5D70 / 0x495770 / 0x496310).
//    REDUCTION: a man's crew-n orders go first in his queue (the packer places the largest
//    crews first, cmp_fit, so they mostly sit at slot 0); retail waits until every row of
//    the record has reached it.
void World::dispatch_team_orders(std::size_t g, std::vector<CapturedOrder>& planned) {
    if (g >= gangs_.size() || !gangs_[g].human || planned.empty()) return;
    const auto& all = entities_.all();
    const auto team_head = [&](const CapturedOrder& c) -> std::uint32_t {
        if (c.unit_index1 == 0 || c.unit_index1 > all.size()) return 0;
        const std::uint32_t h1 = booking_head1(c.unit_index1 - 1);
        if (h1 == 0 || h1 > all.size()) return 0;
        const Entity& h = all[h1 - 1];
        // The lieutenants' teams (the boss plans directly and holds no muster).
        if (h.raw_tag != 28 || !h.alive || h.gang != static_cast<int>(g)) return 0;
        return h1;
    };
    std::vector<std::uint32_t> heads;
    std::vector<std::uint32_t> head_of(planned.size(), 0);
    for (std::size_t i = 0; i < planned.size(); ++i) {
        head_of[i] = team_head(planned[i]);
        if (head_of[i] != 0 && std::find(heads.begin(), heads.end(), head_of[i]) == heads.end())
            heads.push_back(head_of[i]);
    }
    std::vector<std::vector<CapturedOrder>> made(heads.size());
    std::vector<bool> dispatched(heads.size(), false);
    for (std::size_t k = 0; k < heads.size(); ++k) {
        const std::uint32_t h1 = heads[k];
        std::vector<std::size_t> idx;    // the team's entries, booking order
        std::vector<std::size_t> own;    // positions in idx of the head's own bookings
        for (std::size_t i = 0; i < planned.size(); ++i)
            if (head_of[i] == h1) {
                if (planned[i].unit_index1 == h1) own.push_back(idx.size());
                idx.push_back(i);
            }
        if (own.empty()) continue;   // every order on a preferred man
        GroupTimeTeam team;
        std::vector<Order> held;
        if (!group_time_team(g, h1 - 1, team, held)) continue;
        // The preferred men's groups (pass 2): each man's largest crew.
        std::vector<std::pair<std::uint32_t, int>> groups;
        for (std::size_t n = 0; n < idx.size(); ++n) {
            const std::uint32_t u = planned[idx[n]].unit_index1;
            if (u == h1) continue;
            const int c = std::max<int>(1, planned[idx[n]].order.crew);
            auto it = std::find_if(groups.begin(), groups.end(),
                                   [u](const auto& p) { return p.first == u; });
            if (it == groups.end())
                groups.push_back({u, c});
            else
                it->second = std::max(it->second, c);
        }
        int group_crew = 0;
        for (const auto& gr : groups) group_crew += gr.second;
        team.orders.clear();
        for (const std::size_t n : own) team.orders.push_back(&planned[idx[n]].order);
        team.people = std::max(0, team.people - group_crew);
        team.cash = 1LL << 60;     // 0x48FF60 runs no money test
        team.others_money = 0;
        team.bombs = 1 << 20;      // nor the bomb count
        team.ai_gang = true;       // nor the guns test
        OrderTimeEnv env;
        group_time_env(env, true);   // 0x48FF60's sorts draw the shared LCG, as the booking
        std::vector<GroupTimePlacement> pl;
        group_time_check(team, env, &pl);
        pl.resize(own.size());
        // The pool: the team's men in list order, less the preferred men (0x4A1740) and
        // the posted men (retail's posted class-28 heads are on +0x1BC, not +0x1A0).
        std::vector<char> posted(all.size() + 1, 0);
        if (grid_)
            for (const Cell& c : grid_->cells())
                if (c.runner_entity > 0 && c.runner_entity <= all.size())
                    posted[c.runner_entity] = 1;
        std::vector<std::uint32_t> pool;
        for (std::size_t m = 0; m < all.size(); ++m) {
            const Entity& p = all[m];
            const auto m1 = static_cast<std::uint32_t>(m) + 1;
            if (m1 == h1 || p.kind != EntityKind::Person || !p.alive ||
                p.crew_leader_index1 != h1 || p.raw_tag == 26 || p.raw_tag == 27 ||
                posted[m1])
                continue;
            if (std::find_if(groups.begin(), groups.end(), [m1](const auto& gr) {
                    return gr.first == m1;
                }) == groups.end())
                pool.push_back(m1);
        }
        bool latch = false;   // v208: the team record has taken a place
        bool aborted = false;   // loc_4909F7: the commit returns 0 (a)
        // 0x49B540 - the pool man by the skill-mask score of the tier, one draw a call.
        const auto pool_pick = [&](int tier) -> std::uint32_t {
            const int at = pool_pick_position(all[h1 - 1], tier, pool, all, *rng_);
            if (at < 0) return 0;
            const std::uint32_t m1 = pool[static_cast<std::size_t>(at)];
            pool.erase(pool.begin() + at);
            return m1;
        };
        const auto kind_tier = [&](std::size_t n) {
            return order_pick_tier(planned[idx[n]].order.kind);
        };
        const std::size_t n_ord = idx.size();
        std::vector<std::uint32_t> runner(n_ord, 0);   // 0 = dropped
        std::vector<std::vector<std::uint32_t>> seats(n_ord);
        std::vector<int> slot(n_ord, kGroupTimeSlots);
        const auto class_rank = [&](std::uint32_t m1) {
            if (m1 == h1) return 2;                      // the team record (class 31)
            return all[m1 - 1].raw_tag == 28 ? 1 : 0;    // a class-28 head over a hood
        };
        const auto seat_group = [&](std::size_t n, const std::vector<std::uint32_t>& men) {
            std::uint32_t best = 0;
            for (const std::uint32_t m1 : men)
                if (m1 != 0 && (best == 0 || class_rank(m1) > class_rank(best))) best = m1;
            runner[n] = best;
            for (const std::uint32_t m1 : men)
                if (m1 != 0 && m1 != best &&
                    std::find(seats[n].begin(), seats[n].end(), m1) == seats[n].end())
                    seats[n].push_back(m1);
        };
        // 1. The preferred men keep their orders; the largest crew's order takes crew - 1
        //    more pool men as his seats (the v199 loop).
        //    (0x48FF60 L706 / L781 +0x2C := crew - 1, L964 decrements it again, the
        //    pick loop @0x49113F runs while it is > 0): crew - 2 men, at the tier of the
        //    highest byte_79D538 over the group's records; the first null pick
        //    aborts the commit (L1046 -> @0x4916F5). The group's records are handed first
        //    (L1013), so they stay.
        for (const auto& gr : groups) {
            if (aborted) break;
            std::size_t at = n_ord;
            int tier = 0;
            for (std::size_t n = 0; n < n_ord; ++n) {
                if (planned[idx[n]].unit_index1 != gr.first) continue;
                runner[n] = gr.first;
                slot[n] = -1;   // his own book, in booking order
                tier = std::max(tier, kind_tier(n));
                if (at == n_ord && std::max<int>(1, planned[idx[n]].order.crew) == gr.second)
                    at = n;
            }
            if (at == n_ord) continue;
            std::vector<std::uint32_t> men{gr.first};
            for (int j = 2; j < gr.second; ++j) {
                const std::uint32_t m1 = pool_pick(tier);
                if (m1 == 0) {
                    aborted = true;
                    break;
                }
                men.push_back(m1);
            }
            seat_group(at, men);
            runner[at] = gr.first;
        }
        // 2. The whole-week orders take their men.
        int whole_crew = 0;
        for (std::size_t q = 0; q < own.size(); ++q) {
            const std::size_t n = own[q];
            const Order& o = planned[idx[n]].order;
            if (pl[q].row >= 0 || o.kind == OrderKind::AdjustProtection) continue;
            if (order_time_cost(o, team.from_col, team.from_row, team.car, env) !=
                kGroupTimeBudget)
                continue;
            if (aborted) break;
            const int crew = std::max<int>(1, o.crew);
            whole_crew += crew;
            std::vector<std::uint32_t> men;
            const int tier = kind_tier(n);
            // the leader by the kind's tier, else the team record once. The
            // leader pick has no null test in retail (it crashes); the recode aborts.
            if (crew <= team.people || latch) {
                const std::uint32_t m1 = pool_pick(tier);
                if (m1 == 0) {
                    aborted = true;
                    break;
                }
                men.push_back(m1);
            } else {
                latch = true;
                men.push_back(h1);
            }
            for (int j = 1; j < crew; ++j) {
                const std::uint32_t m1 = pool_pick(tier);
                if (m1 == 0) {
                    aborted = true;
                    break;
                }
                men.push_back(m1);
            }
            seat_group(n, men);
            slot[n] = -1;
        }
        // 3. One man per row (the tier of the row's records), the team itself once when a
        //    pick fails (v208), a second failure aborts (@0x49145C: no placement, arming,
        //    cars or hand-out for the team, so no row order is handed).
        const int rows = aborted ? 0 : std::max(0, team.people + 1 - whole_crew);
        std::vector<std::uint32_t> row_man;
        for (int r = 0; r < rows && !aborted; ++r) {
            int tier = 0;
            for (std::size_t q = 0; q < own.size(); ++q) {
                if (pl[q].row < 0) continue;
                const int crew = std::max<int>(1, planned[idx[own[q]]].order.crew);
                if (r >= pl[q].row && r < pl[q].row + crew)
                    tier = std::max(tier, kind_tier(own[q]));
            }
            std::uint32_t m1 = pool_pick(tier);
            if (m1 == 0) {
                if (!latch) {
                    latch = true;
                    m1 = h1;
                } else {
                    aborted = true;
                    break;
                }
            }
            row_man.push_back(m1);
        }
        if (aborted) row_man.clear();
        for (std::size_t q = 0; q < own.size(); ++q) {
            const std::size_t n = own[q];
            if (aborted) break;
            if (pl[q].row < 0 || pl[q].row >= rows) continue;
            const int crew = std::max<int>(1, planned[idx[n]].order.crew);
            std::vector<std::uint32_t> men;
            for (int r = pl[q].row; r < pl[q].row + crew && r < rows; ++r)
                men.push_back(row_man[static_cast<std::size_t>(r)]);
            // A row with no man: the record is never handed.
            if (men.empty() || men.front() == 0) continue;
            seat_group(n, men);
            slot[n] = pl[q].slot;
        }
        // Each man's orders: his crew-n orders first, then slot order.
        std::vector<std::size_t> order_of(n_ord);
        for (std::size_t n = 0; n < n_ord; ++n) order_of[n] = n;
        std::stable_sort(order_of.begin(), order_of.end(), [&](std::size_t a2, std::size_t b2) {
            const bool ca = !seats[a2].empty(), cb = !seats[b2].empty();
            if (ca != cb) return ca;
            return slot[a2] < slot[b2];
        });
        for (const std::size_t n : order_of) {
            CapturedOrder c = planned[idx[n]];
            if (runner[n] == 0) {
                sim_log("team dispatch: g%zu team #%u '%s' crew %d dropped (no man for its "
                        "row, or not placed)",
                        g, h1 - 1, order_name(c.order.kind), static_cast<int>(c.order.crew));
                continue;
            }
            c.unit_index1 = runner[n];
            made[k].push_back(c);
            for (const std::uint32_t s1 : seats[n]) {
                CapturedOrder seat = c;
                seat.unit_index1 = s1;
                seat.order.crew = 0;   // is_squad_seat
                made[k].push_back(seat);
            }
            sim_log("team dispatch: g%zu team #%u '%s' crew %d slot %d -> #%u (%zu seats)",
                    g, h1 - 1, order_name(c.order.kind), static_cast<int>(c.order.crew),
                    slot[n], runner[n] - 1, seats[n].size());
        }
        dispatched[k] = true;
    }
    std::vector<CapturedOrder> out;
    out.reserve(planned.size());
    std::vector<bool> emitted(heads.size(), false);
    for (std::size_t i = 0; i < planned.size(); ++i) {
        std::size_t k = heads.size();
        for (std::size_t j = 0; j < heads.size(); ++j)
            if (head_of[i] != 0 && heads[j] == head_of[i]) k = j;
        if (k == heads.size() || !dispatched[k]) {
            out.push_back(std::move(planned[i]));
            continue;
        }
        if (emitted[k]) continue;
        emitted[k] = true;
        for (CapturedOrder& c : made[k]) out.push_back(std::move(c));
    }
    planned = std::move(out);
}

// 0x760880 â€” the lawyer's order-list gate, per order (the recode's lawyer
// verbs apply one at a time, so the list time sum Î£ CrimeTime > 12000 -> -1
// has no list to sum).
int World::lawyer_order_refusal(std::size_t g, OrderKind kind,
                                std::int64_t amount) const {
    if (g >= gangs_.size() || g > 3) return kRefusalNone;
    switch (kind) {
        case OrderKind::EmployPolice: case OrderKind::WithdrawCampaign:
        case OrderKind::ResumeCrime:
            return kRefusalNone;   // cases 0x26 / 0x2A / 0x2B
        case OrderKind::GoStraight:   // case 0x27 -> 0x761B00
            if (politics_.straight[g]) return kRefusalNone;
            switch (go_straight_gate(g)) {
                case StraightGate::kLawyerHeld:
                case StraightGate::kAssets: return kRefusalNotEnoughMoney;    // -7
                case StraightGate::kCases:
                case StraightGate::kIllegal: return kRefusalCrimesPending;    // -11
                default: return kRefusalNone;
            }
        case OrderKind::RunForOffice: {   // case 0x28
            const int min_blocks = data::constant_or(
                constants_, data::GameConstants::kElectionMinBlocks, 100);
            const int divisor = data::constant_or(
                constants_, data::GameConstants::kElectionCostDivisor, 4);
            const int r = election::office_gate(politics_, grid_ ? &*grid_ : nullptr,
                                                static_cast<int>(g), gangs_[g].cash,
                                                min_blocks, divisor);
            return r < 0 ? r : kRefusalNone;
        }
        case OrderKind::BribeOfficial:   // case 0x29: cash >= order+0x20
            return gangs_[g].cash >= amount ? kRefusalNone : kRefusalNotEnoughMoney;
        default:
            return kRefusalNotEnoughTime;   // default -> -1
    }
}

}  // namespace goc::core
