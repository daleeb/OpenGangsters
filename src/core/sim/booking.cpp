// The planning book's order-cost refusal gates â€” World glue
// over core/orders/group_time (0x4917D0 GroupTime for team orders) and the
// lawyer's 0x760880 order gate.
#include "core/entity/crew_list.h"
#include "core/orders/group_time.h"
#include "core/sim/election.h"
#include "core/sim/pool_pick.h"
#include "core/sim/world.h"

namespace goc::core {

namespace {

bool is_crew_head(const Entity& e) {
    // B: a class-28 head (type 28) books under his team (top_crew_head on his crew link);
    // the team records are the command (31) and the lieutenants (raw 28, class 31).
    return e.kind == EntityKind::Person && e.alive &&
           (e.raw_tag == 31 || (e.raw_tag == 28 && e.type_index == 31));
}

bool money_kind(OrderKind k) {
    return k == OrderKind::BuyPremises || k == OrderKind::DeliverMoney ||
           k == OrderKind::SetUpBusiness || k == OrderKind::BribePerson;
}

}  // namespace

// 0x499820's inputs. HQ = gang +0x2D0 including its sub bytes
// (0x6E1350), then every Office premises (+0x54 == 10) on the gang's +0x1FC list, in
// list order (the cell's col / row, premises bytes +4 / +5).
void World::fill_team_start(std::size_t g, GroupTimeTeam& team) const {
    team.route_start = true;
    team.offices.clear();
    if (g >= gangs_.size()) return;
    team.hq_col = gangs_[g].hq_col;
    team.hq_row = gangs_[g].hq_row;
    team.hq_sub_x = gangs_[g].hq_sub_x;
    team.hq_sub_y = gangs_[g].hq_sub_y;
    for (const Cell* c : ai_premises_view(g))
        if (c->premises && c->premises->ill_type == 10)
            team.offices.emplace_back(static_cast<int>(c->fine_col), static_cast<int>(c->fine_row));
}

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
    // team +0x250, 0x499820 - the gang's HQ point or an Office premises, whichever
    // route over the list is shorter; every group_time_check computes it afresh (left187: replaces
    // int/55's head-cell reduction; the posted-man vector the lane carried is gone G).
    fill_team_start(g, team);
    // G: the +0x1AC count is the team's +0x1A0 list (0x48FF60 @0x491231 / @0x491276
    // read only it): the class-29 hoods whose crew link is the team, not parked (+0x15C) and not
    // on his +0x1E0. A class-28 head is on +0x1C0 and a posted one on the command's +0x1BC.
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& m = all[i];
        if (m.kind == EntityKind::Person && m.alive && i + 1 != head1 &&
            m.crew_leader_index1 == head1 && m.raw_tag == 29 && !m.parked && !m.held_list) {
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
    // 0x5674D0 L79 calls 0x608B00 before resetting both offsets to
    // 48. A successful snap still rolls the pavement point (0x607E80)
    // when the centre quadrant is closed. Quotes must not draw.
    env.is_anchor = [this, mv](int c, int r) {
        int x = c, y = r;
        civilians_.resolve_5c4610(x, y, *mv);
        return x == c && y == r;
    };
    IRng* snap = draw && rng_->imported_play() ? env.rng : nullptr;
    env.walkable = [grid, mv, snap](int c, int r) {
        if (snap) {
            MovementSystem::SpotRing point;
            return mv->pavement_point(c, r, *snap, point);
        }
        if (!grid || c < 0 || r < 0) return false;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0 || !(cl->attr & 1u) || cl->shape == 54) return false;
        const auto& quads = mv->walk_quad_rows();
        return cl->shape < quads.size() && quads[cl->shape] != 0;
    };
    if (snap) {
        OrderTimeEnv still;
        group_time_env(still, false);
        env.walkable_still = std::move(still.walkable);
    }
}

// 0x49C890: only a 200 x 160 area (0x407603 / 0x40306C; here the city's fine size) with a set
// cell. Per block, the inner 3x3 (columns outer): a set cell that 0x5C4610 (thunk 0x408AEE) moves
// to another cell is cleared (0x40200E). A cell on the block's rim is not looked at.
// ORDER-03: the map always picks whole buildings, so the cell it moves to is set already. Handed a
// part alone, the order keeps that building instead of losing it.
void World::reduce_booked_area(Order& o) {
    if (!grid_ || o.area.empty()) return;
    const int fw = static_cast<int>(grid_->fine_width()), fh = static_cast<int>(grid_->fine_height());
    if (o.area.w != fw || o.area.h != fh) return;
    movement_.set_grid(&*grid_);
    civilians_.set_grid(&*grid_);
    std::vector<std::pair<int, int>> main_cells;
    for (int y = 0; y < fh; y += 5)
        for (int x = 0; x < fw; x += 5)
            for (int i = 1; i < 4; ++i)
                for (int j = 1; j < 4; ++j) {
                    if (!o.area.test(x + i, y + j)) continue;
                    int c = x + i, r = y + j;
                    civilians_.resolve_5c4610(c, r, movement_);
                    if (c == x + i && r == y + j) continue;
                    o.area.clear_bit(x + i, y + j);
                    if (c >= 0 && r >= 0 && c < fw && r < fh) main_cells.emplace_back(c, r);
                }
    for (const auto& [c, r] : main_cells) o.area.set(c, r);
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

std::int32_t World::team_sticks(std::size_t unit_index) const {
    const std::uint32_t h1 = booking_head1(unit_index);
    const auto& all = entities_.all();
    return h1 != 0 && h1 <= all.size() ? all[h1 - 1].lt_armory[5] : 0;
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

// 0x5B9C00 (LABEL_61) takes a refused order off the list again (0x48FAE0), but the stick it had
// moved for it stays with the team, and +0x19C goes on counting the order. With the fixes on both go back,
// as in a cancel (0x5BA630 mode 1). `had` = the team's sticks before; one it already owned stays its own.
void World::undo_refused_bomb(std::size_t g, std::size_t unit_index, const Order& o, std::int32_t had) {
    if (o.kind != OrderKind::BombBusiness || !fix_original_bugs()) return;
    rerun_team_after_cancel(g, unit_index);
    if (team_sticks(unit_index) > had) unbook_team_bomb(g, static_cast<std::uint32_t>(unit_index) + 1);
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
    const std::int32_t had = team_sticks(unit);
    book_team_bomb(g, unit, cap.order);
    es.erase(es.begin() + static_cast<std::ptrdiff_t>(entry));
    Order probe = cap.order;
    const int r = booking_refusal(g, unit, probe);
    if (r != kRefusalNone) {
        if (trimmed && r == kRefusalOnlyThisMuch) *trimmed = probe;
        undo_refused_bomb(g, unit, cap.order, had);
        return r;
    }
    es.insert(es.begin() + static_cast<std::ptrdiff_t>(entry), cap);
    return kRefusalNone;
}

int World::plan_assign(std::size_t g, std::size_t unit_index, const Order& o,
                       Order* trimmed) {
    if (g >= week_plans_.size()) return kRefusalNone;
    // The planning book's tabs are the local command's +0xFC team list only (0x5FF5E0
    // @0x5FF644, fill loop @0x5FF64E-@0x5FF67E) and 0x6D6860 walks that list (@0x6D69D1); the
    // command (class 30, raw 31) is on none of his own lists, so no planning
    // entry ever names him. Refused like a man the book cannot hold (-2).
    if (unit_index < entities_.all().size() && entities_.all()[unit_index].raw_tag == 31)
        return kRefusalNotEnoughPeople;
    const std::int32_t had = team_sticks(unit_index);
    book_team_bomb(g, unit_index, o);   // 0x5B9C00 ahead of 0x4917D0
    Order probe = o;
    reduce_booked_area(probe);   // 0x48F860 adds the reduced copy, 0x4917D0 prices it
    const int r = booking_refusal(g, unit_index, probe);
    if (r != kRefusalNone) {
        // 0x48FAE0 removes the order again; -10 hands the trimmed area back.
        if (trimmed && r == kRefusalOnlyThisMuch) *trimmed = probe;
        undo_refused_bomb(g, unit_index, o, had);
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
//    (lane teamsched): retail's early return also skips the commit's placement, the
//    arming 0x494410 and the hand-out 0x496310 for the team's other rows; the rows filled so
//    far keep their man and wait for a later +0x179 (team_handout / pump_team_schedules).
// REDUCTIONS / CHOICES:
//  - 0x49B540 scores the pool with the gang's per-tier skill masks (the ctor
//    0x6CAB20 constants, pool_pick.h) and draws one rand per pick, at the tier of
//    byte_79D538; a group takes crew - 2 men; the first failed group / whole-week pick, or
//    the second failed row pick, aborts the commit for the team (@0x4909F7). CHOICE (until)
//    : the pool's list order is entity order.
//  - the row records are no longer pre-queued on the men. They stay in the team's
//    row table (TeamSchedule) and 0x496310 hands one record per row group: a crew-n record
//    once its n adjacent rows hold it in one state, the waiting GoTo before that; each
//    record's end hands back (0x4C5D70 -> 0x495770) and re-runs the hand-out. Not ported
//    here (named): the 0x49C530 car deal (ported since), and the cut of a record whose rows run past the
//    team's rows (it is never handed, as retail's group never reaches its crew).
void World::dispatch_team_orders(std::size_t g, std::vector<CapturedOrder>& planned,
                                 std::vector<std::uint32_t>* aborted_heads) {
    // A new commit replaces the gang's row tables (0x4C3AA0 deleted last week's).
    team_scheds_.erase(std::remove_if(team_scheds_.begin(), team_scheds_.end(),
                                      [&](const TeamSchedule& t) {
                                          return t.gang == static_cast<int>(g);
                                      }),
                       team_scheds_.end());
    if (g >= gangs_.size() || !gangs_[g].human) return;
    // (lane choices): each booked record was built by the ctor 0x566900 (its
    // serial) when it was booked; the team's copies below (0x567220) keep it.
    for (CapturedOrder& c : planned) orders_.stamp_serial(c.order);
    const auto& all = entities_.all();
    const auto team_head = [&](const CapturedOrder& c) -> std::uint32_t {
        if (c.unit_index1 == 0 || c.unit_index1 > all.size()) return 0;
        const std::uint32_t h1 = booking_head1(c.unit_index1 - 1);
        if (h1 == 0 || h1 > all.size()) return 0;
        const Entity& h = all[h1 - 1];
        // The lieutenants' teams (the boss plans directly and holds no muster).
        if (h.raw_tag != 28 || h.type_index != 31 || !h.alive || h.gang != static_cast<int>(g))
            return 0;   // B: a class-31 team record
        return h1;
    };
    std::vector<std::uint32_t> heads;
    std::vector<std::uint32_t> head_of(planned.size(), 0);
    for (std::size_t i = 0; i < planned.size(); ++i) {
        head_of[i] = team_head(planned[i]);
        if (head_of[i] != 0 && std::find(heads.begin(), heads.end(), head_of[i]) == heads.end())
            heads.push_back(head_of[i]);
    }
    // r19: 0x6D6860 runs 0x48FF60 on every team of the +0xFC list
    // (@0x6D6A18 `0x407ED7` per team, the result unread), booked or not: with an empty book the
    // copies walk is skipped (L605 -> LABEL_101) and every row group with no record gets the
    // Return-to-Base (0x496310 fL406). Was: only the teams with an entry committed, so an
    // orderless lieutenant's men stood where the week left them. The teams with entries keep
    // their order; the orderless ones follow in entity order (the +0xFC list's own order is not
    // modelled: CHOICE, named, no draw order is pinned by the stock scenes).
    const std::size_t booked_heads = heads.size();
    {
        const auto& ents = entities_.all();
        for (std::size_t i = 0; i < ents.size(); ++i) {
            const Entity& h = ents[i];
            const auto h1 = static_cast<std::uint32_t>(i) + 1;
            if (h.kind != EntityKind::Person || h.raw_tag != 28 || h.type_index != 31 || !h.alive ||
                h.gang != static_cast<int>(g))
                continue;
            if (std::find(heads.begin(), heads.end(), h1) == heads.end()) heads.push_back(h1);
        }
    }
    std::vector<std::vector<CapturedOrder>> made(heads.size());
    std::vector<bool> dispatched(heads.size(), false);
    for (std::size_t k = 0; k < heads.size(); ++k) {
        const std::uint32_t h1 = heads[k];
        std::vector<std::size_t> idx;    // the team's entries, booking order
        for (std::size_t i = 0; i < planned.size(); ++i)
            if (head_of[i] == h1) idx.push_back(i);
        // 0x6D6860 runs 0x48FF60 on every team (@0x6D6A18), so a team whose
        // orders all sit on preferred men is committed too: each such man's group takes its
        // seats off the pool (step 1). Was: skipped here, and the muster then sent the whole
        // crew to a rendezvous to find the group's men.
        bool aborted = false;
        if (!commit_team(g, h1, planned, idx, made[k], &aborted)) continue;
        // (lane teamsched): the rows filled before a second failed pick keep their man
        // (+0xB8 bit 0); the rows after it have none and 0x496310 skips them.
        if (aborted && aborted_heads) aborted_heads->push_back(h1);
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
    // The orderless teams' hands (their Return-to-Base records) have no booked entry to ride on.
    for (std::size_t k = booked_heads; k < heads.size(); ++k)
        if (dispatched[k])
            for (CapturedOrder& c : made[k]) out.push_back(std::move(c));
    planned = std::move(out);
}

// Round 6: 0x48FF60 (thunk 0x407ED7) for one team, split out of
// dispatch_team_orders so the AI planner's commit runs the same body: 0x6D4690 books each of
// a team's orders with 0x48F860(order, 0, 0) - no preferred man (+0x58 := a3 = 0, 048/
// 0048F860.txt L77; record +12 |= 0x20) - prices it with 0x4917D0 (@0x6D4C8D) and commits the
// team with 0x48FF60 (@0x6D4F97; the recruit wave's quota teams @0x6D5480). So an AI team's
// records are all the team's own: the packer bins them over the team's rows, one pool man a
// row by 0x49B540, the whole-week records take their crews first, as for a human team.
bool World::commit_team(std::size_t g, std::uint32_t h1, std::vector<CapturedOrder>& planned,
                        const std::vector<std::size_t>& idx, std::vector<CapturedOrder>& made,
                        bool* aborted_out) {
    const auto& all = entities_.all();
    if (h1 == 0 || h1 > all.size()) return false;
    {
        GroupTimeTeam team;
        std::vector<Order> held;
        if (!group_time_team(g, h1 - 1, team, held)) return false;
        OrderTimeEnv env;
        group_time_env(env, true);   // 0x48FF60's sorts draw the shared LCG, as the booking
        // 0x48FF60: the sort, 0x499820 and the split over the crews (0x493D40)
        // run over the team's WHOLE list (+0x258: the head's own records and the preferred men's);
        // the group sorts reset +0x250 to that start, so the packer starts there (team.commit).
        team.orders.clear();
        team.assignees.clear();
        for (const std::size_t i : idx) {
            team.orders.push_back(&planned[i].order);
            team.assignees.push_back(planned[i].unit_index1 != h1 ? planned[i].unit_index1 : 0u);
        }
        const TeamList list = team_list(team, env);   // The base the booking took
        // The records from here on: the booked orders and, for one split, its routes.
        std::vector<CapturedOrder> recs;
        for (std::size_t n = 0; n < list.orders.size(); ++n) {
            CapturedOrder c;
            c.unit_index1 = planned[idx[list.source[n]]].unit_index1;
            c.order = *list.orders[n];
            if (n >= list.routes_from) {   // @0x493F3D: a route takes an id of its own
                c.order.serial = 0;
                orders_.stamp_serial(c.order);
            }
            recs.push_back(std::move(c));
        }
        const std::vector<std::size_t> list_walk = list.walk();
        std::vector<std::size_t> own;    // positions in recs of the head's own bookings
        for (std::size_t n = 0; n < recs.size(); ++n)
            if (recs[n].unit_index1 == h1) own.push_back(n);
        // The preferred men's groups (pass 2): each man's largest crew.
        std::vector<std::pair<std::uint32_t, int>> groups;
        for (const CapturedOrder& rec : recs) {
            const std::uint32_t u = rec.unit_index1;
            if (u == h1) continue;
            const int c = std::max<int>(1, rec.order.crew);
            auto it = std::find_if(groups.begin(), groups.end(),
                                   [u](const auto& p) { return p.first == u; });
            if (it == groups.end())
                groups.push_back({u, c});
            else
                it->second = std::max(it->second, c);
        }
        int group_crew = 0;
        for (const auto& gr : groups) group_crew += gr.second;
        TeamList own_list;
        for (const std::size_t n : own) {
            own_list.orders.push_back(&recs[n].order);
            own_list.source.push_back(n);
            if (n < list.routes_from) ++own_list.routes_from;
        }
        own_list.start = list.start;
        const TeamStart st = list.start;
        team.from_col = st.col;
        team.from_row = st.row;
        team.orders.clear();
        team.assignees.clear();
        team.people = std::max(0, team.people - group_crew);
        team.cash = 1LL << 60;     // 0x48FF60 runs no money test
        team.others_money = 0;
        team.bombs = 1 << 20;      // nor the bomb count
        team.ai_gang = true;       // nor the guns test
        team.commit = true;
        std::vector<GroupTimePlacement> pl;
        group_time_check(team, own_list, env, &pl);
        // 0x48FF60's walk over the sorted copies (@0x4907CE, newest booking
        // first as above), after the route start and the expansion, before the pool picks: a
        // copy with no men ends it (never a booked order); an Export (0x1F) runs the export
        // pass on its tile (@0x490805-@0x490872). The bomb cap (type 0x19) is not run here.
        // r19: the same walk's two return-0 exits (loc_4909F7, no pick, no
        // placement, no hand): a copy with crew byte +0x11 == 0 (@0x4907D4-@0x4907D6; 0x48F860
        // fills a zero crew from Crime.xtx, so only a hand-built order or a route left without
        // a man reaches it) and a Bomb
        // (kind 0x19) past the team's allowance: team +0x19C := 0 at @0x4902DC, ++ per Bomb
        // (@0x4907E7-@0x4907EE), `cmp [+0x198], count; jl` (@0x4907F4-@0x4907FA). +0x198 is the
        // head's armory held count (lt_armory[5], book_team_bomb's `held`).
        bool early_abort = false;
        {
            int bomb_count = 0;
            for (const std::size_t n : list_walk) {
                const Order& eo = recs[n].order;
                if (eo.crew == 0) {
                    early_abort = true;
                    break;
                }
                if (eo.kind == OrderKind::BombBusiness) {
                    ++bomb_count;
                    if (all[h1 - 1].lt_armory[5] < bomb_count) {
                        early_abort = true;
                        break;
                    }
                }
                if (eo.kind == OrderKind::ExportGoods && eo.dest_col != 0xFFFF)
                    export_week_start(g, eo.dest_col, eo.dest_row);
            }
        }
        // The pool: the team's +0x1A0 men in list order (G: the class-29 hoods, not the
        // class-28 heads on +0x1C0 nor the posted men on +0x1BC), less the preferred men (0x4A1740).
        std::vector<std::uint32_t> pool;
        for (std::size_t m = 0; m < all.size(); ++m) {
            const Entity& p = all[m];
            const auto m1 = static_cast<std::uint32_t>(m) + 1;
            if (m1 == h1 || p.kind != EntityKind::Person || !p.alive ||
                p.crew_leader_index1 != h1 || p.raw_tag != 29 || p.parked || p.held_list)
                continue;
            if (std::find_if(groups.begin(), groups.end(), [m1](const auto& gr) {
                    return gr.first == m1;
                }) == groups.end())
                pool.push_back(m1);
        }
        bool latch = false;   // v208: the team record has taken a place
        bool aborted = early_abort;   // loc_4909F7: the commit returns 0 (a)
        // 0x49B540 - the pool man by the skill-mask score of the tier, one draw a call.
        const auto pool_pick = [&](int tier) -> std::uint32_t {
            const int at = pool_pick_position(all[h1 - 1], tier, pool, all, *rng_);
            if (at < 0) return 0;
            const std::uint32_t m1 = pool[static_cast<std::size_t>(at)];
            pool.erase(pool.begin() + at);
            return m1;
        };
        const auto kind_tier = [&](std::size_t n) {
            return order_pick_tier(recs[n].order.kind);
        };
        // OFFICE-01 (GitHub #6 / #10): 0x48FF60 sets every man it picks down on the start before
        // his orders are handed - vt+4 = 0x5D1E50, setPos (@0x491024 and the loop @0x49113F: a
        // preferred man and his seats on their own group's start +0x50; @0x4912D9 / @0x49136D:
        // a whole-week leader and his crew; @0x4914C2: the man of every row, on v195). So the
        // week starts from the Office the timing was worked out from, not from the HQ.
        const auto set_down = [&](std::uint32_t m1, const TeamStart& at) {
            if (m1 == 0 || m1 > all.size() || at.col < 0 || at.row < 0) return;
            Entity& e = entities_.all_mutable()[m1 - 1];
            if (!e.alive || e.custody || e.arrested || e.aboard) return;
            const auto sx = static_cast<std::int8_t>(at.sub_x), sy = static_cast<std::int8_t>(at.sub_y);
            if (e.fine_col == at.col && e.fine_row == at.row && e.sub_x == sx && e.sub_y == sy) return;
            movement_.cancel_goto(m1 - 1);
            e.fine_col = static_cast<std::uint16_t>(at.col);
            e.fine_row = static_cast<std::uint16_t>(at.row);
            e.sub_x = sx;
            e.sub_y = sy;
            movement_.halt_walk(e, m1 - 1, *rng_);
            orders_.reset_leg(m1 - 1);
        };
        // The start of a preferred man's group: 0x499820 over his own records (@0x406F23 on the
        // group's list). With no Office it is the HQ for every list. Named reduction: the extra
        // search draws nothing (the booking's sorts keep their place in the shared stream).
        // His records stand as the sort by the men's ids leaves them (@0x4909B4, 0x4939D0), the same
        // as in the booking's pass 2 (@0x491BCB): for one man the oldest first.
        std::vector<std::pair<std::int32_t, std::size_t>> by_man;
        for (const std::size_t n : list_walk)
            if (recs[n].unit_index1 != h1 && recs[n].unit_index1 != 0 && recs[n].unit_index1 <= all.size())
                by_man.emplace_back(static_cast<std::int32_t>(all[recs[n].unit_index1 - 1].id), n);
        retail_list_sort(by_man, [](const auto& p, const auto& e) {
            return p.first < e.first ? -1 : p.first > e.first ? 1 : 0;
        }, nullptr);
        const auto group_start = [&](std::uint32_t man1) {
            if (team.offices.empty()) return list.start;
            std::vector<const Order*> mine;
            for (const auto& [id, n] : by_man)
                if (recs[n].unit_index1 == man1) mine.push_back(&recs[n].order);
            OrderTimeEnv quiet = env;
            quiet.rng = nullptr;
            return goc::core::group_start(team, mine, quiet);
        };
        const std::size_t n_ord = recs.size();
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
                if (recs[n].unit_index1 != gr.first) continue;
                runner[n] = gr.first;
                slot[n] = -1;   // his own book, in booking order
                tier = std::max(tier, kind_tier(n));
                if (at == n_ord && std::max<int>(1, recs[n].order.crew) == gr.second)
                    at = n;
            }
            if (at == n_ord) continue;
            const TeamStart from = group_start(gr.first);
            set_down(gr.first, from);
            std::vector<std::uint32_t> men{gr.first};
            for (int j = 2; j < gr.second; ++j) {
                const std::uint32_t m1 = pool_pick(tier);
                if (m1 == 0) {
                    aborted = true;
                    break;
                }
                set_down(m1, from);
                men.push_back(m1);
            }
            seat_group(at, men);
            runner[at] = gr.first;
        }
        // 2. The whole-week orders take their men.
        int whole_crew = 0;
        // 0x48FF60 walks the newest-first whole-week list.
        for (const std::size_t q : own_list.walk()) {
            const std::size_t n = own[q];
            const Order& o = recs[n].order;
            if (pl[q].row >= 0 || o.kind == OrderKind::AdjustProtection) continue;
            if (order_time_cost(o, team.from_col, team.from_row, team.car, env) != env.week())
                continue;
            if (aborted) break;
            const int crew = std::max<int>(1, o.crew);
            whole_crew += crew;
            std::vector<std::uint32_t> men;
            const int tier = kind_tier(n);
            // the leader by the kind's tier, else the team record once. The
            // leader pick has no null test in retail (it crashes); the recode aborts.
            // Round 6: the count is the live +0x1AC (`cmp ecx, [eax+1ACh]`
            // @0x491231, read per record): every pick before it was unlinked from +0x1A0 by
            // 0x4A1740 (@0x491276, `--this[3]`), so it is the pool left, not the count at the start.
            // Was: team.people (the start count), which aborted a team with a second whole-week
            // record once its pool was spent instead of letting the team record lead it.
            if (crew <= static_cast<int>(pool.size()) || latch) {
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
            set_down(men.front(), st);
            for (int j = 1; j < crew; ++j) {
                const std::uint32_t m1 = pool_pick(tier);
                if (m1 == 0) {
                    aborted = true;
                    break;
                }
                set_down(m1, st);
                men.push_back(m1);
            }
            seat_group(n, men);
            slot[n] = -1;
        }
        if (aborted)
            sim_log("team commit: g%zu team #%u aborts at a whole-week pick (crew sum %d, pool %zu "
                    "left, +0x1AC %d at the start, latch %d)", g, h1 - 1, whole_crew, pool.size(),
                    team.people, latch ? 1 : 0);
        // 3. One man per row (the tier of the row's records), the team itself once when a
        //    pick fails (v208), a second failure aborts (@0x49145C: no placement, arming,
        //    cars or hand-out for the team, so no row order is handed).
        const int rows = aborted ? 0 : std::max(0, team.people + 1 - whole_crew);
        std::vector<std::uint32_t> row_man;
        for (int r = 0; r < rows && !aborted; ++r) {
            int tier = 0;
            for (std::size_t q = 0; q < own.size(); ++q) {
                if (pl[q].row < 0) continue;
                const int crew = std::max<int>(1, recs[own[q]].order.crew);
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
        if (!aborted)
            for (const std::uint32_t m1 : row_man) set_down(m1, st);
        // The preferred men's records and the whole-week leaders' records are handed by
        // 0x48FF60 itself (0x401834 @0x4910CE / @0x491137, @0x4912E6 / @0x4912FD; fL1013 with
        // +84 := 1, fL1040), in booking order, each with its seats.
        const auto emit = [&](std::vector<CapturedOrder>& dst, std::size_t n) {
            CapturedOrder c = recs[n];
            c.unit_index1 = runner[n];
            dst.push_back(c);
            for (const std::uint32_t s1 : seats[n]) {
                CapturedOrder seat = c;
                seat.unit_index1 = s1;
                seat.order.crew = 0;   // is_squad_seat
                dst.push_back(seat);
            }
        };
        // r17: after a preferred man's group records (@0x49112B, `lea eax,
        // [ebp+var_1C0]` ... `call sub_401834` @0x491137, ecx = the man) and after each whole-
        // week leader's record (@0x4912EE-@0x4912FD, ecx = the leader), 0x48FF60 hands one more
        // order through 0x4C8BB0: the local kind-0x10 Return-to-Base built at @0x49024A
        // (0x403AD0(0, 1): no schedule bit) with its place the gang's +0x2D0 (@0x4902E6-
        // @0x4902FC). It queues behind the records, so a man whose book ends walks home instead
        // of standing where the last record left him. Not the row groups' hand (0x496310, which
        // hands its own at team_handout). `is_last_pref` marks each preferred
        // man's last record (the group's records are handed first, @0x4910CE, then the RTB).
        std::vector<bool> is_last_pref(n_ord, false);
        for (const auto& gr : groups) {
            std::size_t lastn = n_ord;
            for (std::size_t n = 0; n < n_ord; ++n)
                if (recs[n].unit_index1 == gr.first && slot[n] == -1 && runner[n] == gr.first)
                    lastn = n;
            if (lastn != n_ord) is_last_pref[lastn] = true;
        }
        const auto rtb_hand = [&](std::vector<CapturedOrder>& dst, std::uint32_t man1) {
            CapturedOrder r;
            r.unit_index1 = man1;
            r.order.kind = OrderKind::ReturnToBase;
            r.order.flags = kOrderAutoIssued;   // 0x403AD0(0, 1): no schedule bit
            r.order.crew = 1;
            if (g < gangs_.size() && gangs_[g].hq_col >= 0) {
                r.order.dest_col = static_cast<std::uint16_t>(gangs_[g].hq_col);
                r.order.dest_row = static_cast<std::uint16_t>(gangs_[g].hq_row);
                r.order.dest_sub_x = gangs_[g].hq_sub_x;
                r.order.dest_sub_y = gangs_[g].hq_sub_y;
            }
            dst.push_back(r);
        };
        // Named orders keep booking order. Whole-week leaders are
        // appended to +0x1C0 in the order in which the pool picked them.
        for (std::size_t j = 0; j < n_ord; ++j) {
            const std::size_t n = groups.empty() ? list_walk[j] : j;
            if (slot[n] != -1 || runner[n] == 0) continue;
            emit(made, n);
            const bool pref_rec = recs[n].unit_index1 != h1;
            if ((!pref_rec || is_last_pref[n])) rtb_hand(made, runner[n]);
            sim_log("team dispatch: g%zu team #%u '%s' crew %d (preferred / whole week) -> #%u "
                    "(%zu seats)",
                    g, h1 - 1, order_name(recs[n].order.kind),
                    static_cast<int>(recs[n].order.crew), runner[n] - 1,
                    seats[n].size());
        }
        // The row records stay in the team's row table (+0x248 / +0x258) and are handed
        // one per row group by 0x496310, at the commit (fL1243 / @0x491591, not after the early
        // return) and again at every +0x179 (the team tick 0x496DF0).
        TeamSchedule ts;
        ts.gang = static_cast<int>(g);
        ts.head1 = h1;
        ts.rows.resize(static_cast<std::size_t>(rows));
        for (int r = 0; r < rows; ++r)
            ts.rows[static_cast<std::size_t>(r)].man1 =
                static_cast<std::size_t>(r) < row_man.size() ? row_man[static_cast<std::size_t>(r)]
                                                             : 0;
        for (std::size_t q = 0; q < own.size(); ++q) {
            const std::size_t n = own[q];
            if (pl[q].row < 0 || pl[q].row >= rows) continue;
            TeamRecord rec;
            rec.c = recs[n];
            ts.recs.push_back(rec);
            const auto ri = static_cast<std::int16_t>(ts.recs.size());
            const int crew = std::max<int>(1, recs[n].order.crew);
            const int at = std::clamp(pl[q].slot, 0, kTeamSlots - 1);
            for (int r = pl[q].row; r < pl[q].row + crew && r < rows; ++r) {
                auto& sl = ts.rows[static_cast<std::size_t>(r)].slot;
                int s2 = at;
                while (s2 < kTeamSlots && sl[static_cast<std::size_t>(s2)] != 0) ++s2;
                if (s2 < kTeamSlots) sl[static_cast<std::size_t>(s2)] = ri;
            }
        }
        // 0x48FF60 L1241 (@0x491581), the human team's arming 0x494410.
        if (!aborted && gangs_[g].human) arm_human_team(g, ts, made);
        // 0x48FF60 L1242, the car deal, between the arming and the hand-out (the early
        // return @0x49145C skips all three).
        if (!aborted) deal_team_cars(ts);
        if (!aborted) team_handout(ts, made);
        if (!aborted) repark_team_cars(ts, st.col, st.row);
        if (!ts.recs.empty() || (!ts.rows.empty() && !gangs_[g].human)) team_scheds_.push_back(std::move(ts));
        if (aborted_out) *aborted_out = aborted;
    }
    return true;
}

// (lane teamsched): 0x496310 (thunk 0x404877), the per-record hand-out of a team's row
// table (TEAMSCHED round 2; 049/00496310.txt):
//  - each row with a man: its current record = its first non-empty slot (fL165-fL187); a man
//    with no order (+0x54) and an empty pending list (0x401E5B = 0x569220, ecx = +0x88:
//    its count +0xC) -> state 0 (@0x4963F9-@0x49643C);
//  - adjacent rows with the same current record and the same state 0 / 2 form one group; a
//    row in state 1 / 3 hands nothing; rows with no man are skipped (LABEL_58);
//  - no current record: a kind-0x10 Return-to-Base (byte +12 := 16, fL406) to 0x6E1350;
//    the rows whose man stands on the gang HQ cell (+720 / +722) leave the group, the others
//    go to state 3; 0x408E90 = 0x495C00 picks the head, 0x401834 = 0x4C8BB0 hands it;
//  - state 0 and the record's crew (+17) == the group's rows (fL648): the record is copied
//    (0x4011B3), every row -> 3, the head picked and handed, record +84 := 1 (fL671);
//  - state 0 and fewer rows: the waiting GoTo (fL690-fL760): byte +12 := 0, dest
//    0x405326 = 0x5674D0 (the record's start point; the HQ +720 / +724 when 0xFFFF), flags
//    |= 0x20 | 0x80 | 0x8000 (fL719-fL723), rows -> 1, head picked, handed;
//  - state 2 and crew == rows (fL569-fL626): the head's current order (the waiting Guard) is
//    deleted, the record copied and handed, rows -> 3, +84 := 1; fewer rows: nothing.
// 0x495C00 (the head): class 31 over 28 over 29; each other man is unlinked from his old head's
// +0x114 (@0x496091 / @0x496273) and listed under the new head (+0xBC := head); the head is
// unlinked from an old head's list (@0x495EF8-@0x495F0F); a non-head class-28 man is re-made a
// hood (his +0x114 freed). "Handed" = appended to the man's order list (0x4C8BB0 -> 0x568FE0).
// The handed records and GoTos go to `out` (each followed by its seats) and take the release
// path (MeetingSystem); the Return-to-Base is handed here.
// The car pass runs over the rows first: a row joining the open group
// takes the group's car v2 (or, after a Block, a car equal to v2 is zeroed); a free row opening
// a group flushes v2 into every row of the previous group, then takes Block := 1 and car 0 when
// its car is v2, else v2 := its car; the last group is not flushed. 0x495C00 copies the head
// row's car (v56, L102) to the head's +0x154 (L150 / L354), 0 included.
// Reductions (named): the waiting man's Guard and a member's squad copy are dropped before the hand, where retail's
// 0x4D7B90 copies the head's order over the member's current one (the same net order).
// Round 19 (STREET-MEETING P5): 0x494D50 (thunk 0x407F68), the team's
// schedule upkeep, the first call of 0x496310 (@0x496389) and of 0x495770 (@0x49579D).
//  (a) @0x494DE4-@0x494FD5, per row with a man: a man whose +0x24 & 0x38000000 is set (dead /
//      gone) is re-found by id (0x4022FC; the recode re-makes in place, so a dead man is gone)
//      and a man with +0x84 & 0x80 (held: arrested / in custody) is dropped; both leave the row
//      (+0 := 0; +0x17A / +0x280 := 1 are the team page's refresh bytes, 0x49B700). v82 = the
//      rows still holding a man.
//  (b) @0x494FDB-@0x495092, per record of +0x258: 0x404F7F (= 0x567490 on the record's +0x1C
//      target: life bits set -> rejected) false -> every row slot holding it := 0 and the
//      record is deleted (0x409066 + the vt+0 destructor).
//  (c) @0x4950F0 `+0x240 > v82`: v82 <= 0 frees the table (count := 0). Else, per record:
//      handed (+0x54) and not done (+0x50 clear): kept when a row holding a man has it current
//      (+8), else its slots := 0 and +0x50 := 1; not handed: every slot holding it := 0 and,
//      when it had one, `crew +0x11 > v82` cuts it to v82 unless Crime.xtx manpower[kind]
//      (city +32 * kind + 0x16FC) is above v82 (then it is skipped, left in no slot), and it is
//      appended (0x4044C1 = 0x4A1AC0, unique) to a local list. The rows with a man are copied
//      into a table of v82 rows (0x4954AA); then for each slot s = 0..23 and each row r (@0x4954CC
//      -@0x4956D5) whose slot s is empty, the list's first record with r + crew <= rows is written
//      into slot s of rows r..r+crew-1 (no test of those rows' slots, so a later record may
//      overwrite an earlier one) and leaves the list.
// REDUCTIONS (named): the commit's fill writes one slot per row per record, not retail's
// +0x5C = cost / slot + 1 slots (0x493230 L151), so a re-placed record takes one slot as well;
// the +0x114 unlink of a gone class-29 man and the append to the city's +0x1C4 list are the
// recode's own death handling (nothing reads the list); the page-refresh bytes are not modelled.
void World::team_upkeep_494D50(TeamSchedule& ts) {
    const auto& all = entities_.all();
    // (a)
    int live = 0;
    for (TeamRow& row : ts.rows) {
        if (row.man1 != 0) {
            const Entity* m = row.man1 <= all.size() ? &all[row.man1 - 1] : nullptr;
            if (!m || m->kind != EntityKind::Person || !m->alive || m->arrested || m->custody ||
                m->beaten_week == Entity::kBeatenOut) {
                sim_log("team upkeep: g%d team #%u row man #%u leaves (alive %d arrested %d custody %d)",
                        ts.gang, ts.head1 - 1, row.man1 - 1, m ? (m->alive ? 1 : 0) : -1,
                        m ? (m->arrested ? 1 : 0) : -1, m ? (m->custody ? 1 : 0) : -1);
                row.man1 = 0;
            }
        }
        if (row.man1 != 0) ++live;
    }
    // (b)
    std::vector<bool> dead(ts.recs.size(), false);
    bool any_dead = false;
    for (std::size_t k = 0; k < ts.recs.size(); ++k) {
        const std::uint32_t t1 = ts.recs[k].c.order.target_index1;
        if (t1 == 0 || t1 > all.size()) continue;
        const Entity& t = all[t1 - 1];
        if (t.kind == EntityKind::Person && !t.alive) {
            dead[k] = true;
            any_dead = true;
        }
    }
    if (any_dead) {
        std::vector<std::int16_t> remap(ts.recs.size() + 1, 0);
        std::int16_t next = 0;
        for (std::size_t k = 0; k < ts.recs.size(); ++k)
            if (!dead[k]) remap[k + 1] = ++next;
        for (TeamRow& row : ts.rows)
            for (std::int16_t& sl : row.slot)
                if (sl > 0) sl = remap[static_cast<std::size_t>(sl)];
        std::vector<TeamRecord> kept;
        for (std::size_t k = 0; k < ts.recs.size(); ++k)
            if (!dead[k]) kept.push_back(std::move(ts.recs[k]));
        ts.recs = std::move(kept);
    }
    // (c)
    if (static_cast<int>(ts.rows.size()) <= live) return;
    if (live <= 0) {
        ts.rows.clear();
        return;
    }
    const auto first_slot = [](const TeamRow& row) -> std::int16_t {
        for (const std::int16_t sl : row.slot)
            if (sl != 0) return sl;
        return 0;
    };
    const auto clear_rec = [&](std::int16_t ri) {
        bool found = false;
        for (TeamRow& row : ts.rows)
            for (std::int16_t& sl : row.slot)
                if (sl == ri) {
                    sl = 0;
                    found = true;
                }
        return found;
    };
    const auto eff_crew = [](const TeamRecord& tr) {
        return tr.rows != 0 ? static_cast<int>(tr.rows)
                            : std::max<int>(1, static_cast<int>(tr.c.order.crew));
    };
    std::vector<std::int16_t> cut;   // the local list, in encounter order
    // The rows' current records as the last hand-out left them (+8), read before any slot moves.
    std::vector<std::int16_t> cur(ts.rows.size(), 0);
    for (std::size_t r = 0; r < ts.rows.size(); ++r) cur[r] = first_slot(ts.rows[r]);
    for (std::size_t k = 0; k < ts.recs.size(); ++k) {
        TeamRecord& tr = ts.recs[k];
        const auto ri = static_cast<std::int16_t>(k + 1);
        if (tr.handed) {
            if (tr.done) continue;
            bool live_row = false;
            for (std::size_t r = 0; r < ts.rows.size() && !live_row; ++r)
                if (ts.rows[r].man1 != 0 && cur[r] == ri) live_row = true;
            if (!live_row) {
                clear_rec(ri);
                tr.done = true;
            }
            continue;
        }
        if (!clear_rec(ri)) continue;
        const int crew = eff_crew(tr);
        if (crew > live) {
            int authored = 1;
            const auto kr = static_cast<std::size_t>(tr.c.order.kind);
            if (crime_table_ && kr < crime_table_->size() && (*crime_table_)[kr].manpower > 0)
                authored = (*crime_table_)[kr].manpower;
            if (authored > live) continue;   // LABEL_115: skipped, in no slot
            if (tr.rows != 0) tr.rows = static_cast<std::uint8_t>(live);
            tr.c.order.crew = static_cast<std::uint8_t>(live);
        }
        cut.push_back(ri);
    }
    // The rows with a man, in order (@0x4954AA: `*v61 = man; advance when man != 0`).
    std::vector<TeamRow> rows;
    for (TeamRow& row : ts.rows)
        if (row.man1 != 0) rows.push_back(row);
    ts.rows = std::move(rows);
    const int nrows = static_cast<int>(ts.rows.size());
    for (int s = 0; s < kTeamSlots && !cut.empty(); ++s) {
        for (int r = 0; r < nrows && !cut.empty(); ++r) {
            if (ts.rows[static_cast<std::size_t>(r)].slot[static_cast<std::size_t>(s)] != 0)
                continue;
            for (std::size_t c = 0; c < cut.size(); ++c) {
                const TeamRecord& tr = ts.recs[static_cast<std::size_t>(cut[c] - 1)];
                const int crew = eff_crew(tr);
                if (r + crew > nrows) continue;   // -2: past the rows
                if (fix_original_bugs_ && std::any_of(ts.rows.begin() + r, ts.rows.begin() + r + crew,
                    [s](const TeamRow& row) { return row.slot[static_cast<std::size_t>(s)] != 0; }))
                    continue;
                for (int k = 0; k < crew; ++k)
                    ts.rows[static_cast<std::size_t>(r + k)].slot[static_cast<std::size_t>(s)] =
                        cut[c];
                cut.erase(cut.begin() + static_cast<std::ptrdiff_t>(c));
                break;
            }
        }
    }
}

void World::team_handout(TeamSchedule& ts, std::vector<CapturedOrder>& out) {
    team_upkeep_494D50(ts);   // 0x496310 @0x496389
    auto& all = entities_.all_mutable();
    if (ts.gang < 0 || static_cast<std::size_t>(ts.gang) >= gangs_.size()) return;
    const GangDef& gd = gangs_[static_cast<std::size_t>(ts.gang)];
    const auto man_ok = [&](std::uint32_t m1) {
        return m1 != 0 && m1 <= all.size() && all[m1 - 1].alive &&
               all[m1 - 1].kind == EntityKind::Person;
    };
    std::vector<std::int16_t> cur(ts.rows.size(), 0);
    for (std::size_t r = 0; r < ts.rows.size(); ++r) {
        TeamRow& row = ts.rows[r];
        if (!man_ok(row.man1)) continue;
        const OrderQueue* q = orders_.queue(row.man1 - 1);
        const bool orderless = !q || (!q->has_current() && q->pending_count() == 0);
        // REDUCTION (named): a handed record whose man is orderless again in state 3 was spent
        // through a recode order end that bypasses 0x4C5D70 (an in-place retype, a queue
        // clear, a meeting check-in); its row counts it handed back (its slot cleared here),
        // so it is not handed a second time. In retail every such end reaches 0x495770.
        if (orderless && row.state == kRowHanded)
            for (std::int16_t& sl : row.slot)
                if (sl != 0) {
                    if (ts.recs[static_cast<std::size_t>(sl - 1)].handed) sl = 0;
                    break;
                }
        for (const std::int16_t sl : row.slot)
            if (sl != 0) {
                cur[r] = sl;
                break;
            }
        if (orderless) row.state = kRowOpen;
    }
    // 0x496310's car pass (fL163-fL342, `Block` / v2 / the v113 group list).
    {
        std::uint32_t v2 = 0;
        bool block = false;
        std::int16_t prev_rec = 0;   // v105
        int prev_state = 100;        // HIBYTE(i)
        bool have_group = false;
        std::vector<std::size_t> group;
        for (std::size_t r = 0; r < ts.rows.size(); ++r) {
            TeamRow& row = ts.rows[r];
            if (row.man1 == 0) continue;   // LABEL_58
            const int st = row.state;
            if (cur[r] == prev_rec && st == prev_state && (st == kRowOpen || st == kRowGathered)) {
                group.push_back(r);   // 0x40581C
                if (block) {
                    if (v2 == row.car1) row.car1 = 0;
                    else {
                        block = false;
                        v2 = row.car1;
                    }
                } else if (v2 != 0) {
                    row.car1 = v2;
                } else {
                    v2 = row.car1;
                }
                continue;
            }
            if (st == kRowOpen || st == kRowGathered) {
                if (have_group)
                    for (const std::size_t gr : group) ts.rows[gr].car1 = v2;
                group.clear();
                have_group = true;
                group.push_back(r);
                if (v2 == row.car1) {
                    block = true;
                    row.car1 = 0;
                } else {
                    block = false;
                    v2 = row.car1;
                }
            }
            prev_rec = cur[r];
            prev_state = st;
        }
    }
    const auto rank = [&](std::uint32_t m1) {
        if (m1 == ts.head1 || all[m1 - 1].raw_tag == 31) return 2;
        return all[m1 - 1].raw_tag == 28 ? 1 : 0;
    };
    // 0x495C00: the head and the relinks.
    const auto pick_head = [&](const std::vector<std::uint32_t>& men) -> std::uint32_t {
        std::uint32_t best = 0;
        for (const std::uint32_t m1 : men)
            if (best == 0 || rank(m1) > rank(best)) best = m1;
        // v56 = the head row's car (L102), stored to his +0x154 (L150 / L354). A head
        // who is no row's man (an AI pool seat) takes the group's first row's car.
        if (best != 0) {
            std::uint32_t car = 0;
            bool found = false;
            for (const TeamRow& row : ts.rows)
                if (row.man1 == best) {
                    car = row.car1;
                    found = true;
                    break;
                }
            for (std::size_t k = 0; !found && k < men.size(); ++k)
                for (const TeamRow& row : ts.rows)
                    if (row.man1 == men[k]) {
                        car = row.car1;
                        found = true;
                        break;
                    }
            all[best - 1].car_slot1 = car;
        }
        for (const std::uint32_t m1 : men) {
            Entity& m = all[m1 - 1];
            if (m1 == best) {
                if (m.squad_leader1 != 0 && m.squad_leader1 <= all.size()) {
                    auto& l = all[m.squad_leader1 - 1].squad;
                    l.erase(std::remove(l.begin(), l.end(), m1), l.end());
                }
                m.squad_leader1 = 0;
                if (m.head_index1 != 0 && m.head_index1 != m1) m.head_index1 = 0;
                continue;
            }
            orders_.leave_squads(m1 - 1, entities_);
            if (m.raw_tag == 28 && m.type_index == 28) {   // A: re-made a 0xCC hood
                m.raw_tag = 29;
                m.type_index = 29;
                m.car_slot1 = 0;   // A 0xCC hood has no +0x154
            }
            m.head_index1 = 0;
        }
        return best;
    };
    const auto drop_waiting = [&](std::uint32_t m1) {
        const OrderQueue* q = orders_.queue(m1 - 1);
        if (q && q->has_current() &&
            (q->current()->flags & (kOrderHandedBack | kOrderAutoIssued)) != 0) {
            movement_.cancel_goto(m1 - 1);
            orders_.drop_current(m1 - 1);
        }
    };
    const auto hand = [&](std::vector<std::uint32_t> men, const Order& o,
                          const std::vector<std::uint32_t>* extra = nullptr) {
        if (extra)
            for (const std::uint32_t m1 : *extra)
                if (man_ok(m1) && std::find(men.begin(), men.end(), m1) == men.end())
                    men.push_back(m1);
        const std::uint32_t h = pick_head(men);
        for (const std::uint32_t m1 : men) drop_waiting(m1);
        CapturedOrder c;
        c.unit_index1 = h;
        c.order = o;
        c.order.crew = static_cast<std::uint8_t>(std::max<std::size_t>(1, men.size()));
        out.push_back(c);
        for (const std::uint32_t m1 : men) {
            if (m1 == h) continue;
            CapturedOrder seat = c;
            seat.unit_index1 = m1;
            seat.order.crew = 0;   // is_squad_seat
            out.push_back(seat);
        }
        sim_log("team handout: g%d team #%u '%s' -> #%u (%zu men)", ts.gang, ts.head1 - 1,
                order_name(o.kind), h - 1, men.size());
    };
    // 0x496310 L714 -> 0x405326 = 0x5674D0: where the order happens.
    const auto start_point = [&](const Order& o, int& col, int& row) {
        OrderTimeEnv env;
        group_time_env(env, true);
        if (order_place(o, env, col, row)) return;
        col = row = -1;
        if (o.dest_col != 0xFFFF) {
            col = o.dest_col;
            row = o.dest_row;
        }
    };
    std::size_t r = 0;
    while (r < ts.rows.size()) {
        if (!man_ok(ts.rows[r].man1) ||
            (ts.rows[r].state != kRowOpen && ts.rows[r].state != kRowGathered)) {
            ++r;
            continue;
        }
        const std::int16_t rec = cur[r];
        const std::uint8_t st = ts.rows[r].state;
        std::vector<std::size_t> grp{r};
        std::size_t n = r + 1;
        for (; n < ts.rows.size(); ++n) {
            if (!man_ok(ts.rows[n].man1)) continue;
            if (cur[n] != rec || ts.rows[n].state != st) break;
            grp.push_back(n);
        }
        r = n;
        std::vector<std::uint32_t> men;
        for (const std::size_t g2 : grp) men.push_back(ts.rows[g2].man1);
        if (rec == 0) {
            if (st != kRowOpen) continue;
            std::vector<std::uint32_t> away;
            for (const std::size_t g2 : grp) {
                const Entity& m = all[ts.rows[g2].man1 - 1];
                if (m.fine_col == gd.hq_col && m.fine_row == gd.hq_row) continue;
                ts.rows[g2].state = kRowHanded;
                away.push_back(ts.rows[g2].man1);
            }
            if (away.empty()) continue;
            const std::uint32_t h = pick_head(away);
            for (const std::uint32_t m1 : away) drop_waiting(m1);
            Order rtb;
            rtb.kind = OrderKind::ReturnToBase;
            rtb.flags = kOrderAutoIssued;   // 0x403AD0(0, 1): no schedule bit
            int bc = -1, br = -1;
            if (orders_.gang_base_of(all[h - 1], bc, br, &rtb)) {
                rtb.dest_col = static_cast<std::uint16_t>(bc);
                rtb.dest_row = static_cast<std::uint16_t>(br);
            }
            orders_.assign(h - 1, rtb);
            std::vector<std::uint32_t> rest;
            for (const std::uint32_t m1 : away)
                if (m1 != h) rest.push_back(m1);
            if (!rest.empty()) orders_.form_squad(h - 1, rest, entities_);
            sim_log("team handout: g%d team #%u Return to Base -> #%u (%zu men)", ts.gang,
                    ts.head1 - 1, h - 1, away.size());
            continue;
        }
        TeamRecord& tr = ts.recs[static_cast<std::size_t>(rec - 1)];
        const int crew = tr.rows != 0 ? tr.rows : std::max<int>(1, tr.c.order.crew);
        if (static_cast<int>(grp.size()) >= crew) {
            for (const std::size_t g2 : grp) ts.rows[g2].state = kRowHanded;
            hand(men, booked_order(tr.c.order), &tr.seats);
            tr.handed = true;
            continue;
        }
        if (st != kRowOpen) continue;   // state 2, rows short: wait (fL569)
        Order go;
        go.kind = OrderKind::GoTo;
        int sc = -1, sr = -1;
        start_point(tr.c.order, sc, sr);
        if (sc < 0) {
            sc = gd.hq_col;
            sr = gd.hq_row;
        }
        if (sc >= 0) {
            go.dest_col = static_cast<std::uint16_t>(sc);
            go.dest_row = static_cast<std::uint16_t>(sr);
        }
        go.flags = kOrderReport | kOrderCopy80 | kOrderHandedBack;
        for (const std::size_t g2 : grp) ts.rows[g2].state = kRowWaiting;
        hand(men, go);
    }
}

// The commit's car deal 0x49C530 (thunk 0x403D32), run by 0x48FF60 at L1242 after the
// arming (L1241) and before the hand-out (L1243); `this` = the team record (ts.head1), whose
// +0x220 list (car_list, car_seq order) is walked by one cursor (+0x228):
//  - the rows in table order: the key is the row's slot-0 record (`**(row+4)`); the
//    same key as the previous row -> the same car; a new non-zero key -> the cursor's car (0
//    once the list is spent); key 0 -> no store (the row keeps the 0 its constructor 0x49CCA0
//    wrote); a row whose man is the team record sets the latch v19;
//  - the team record, when he is no row's man and cars are left: +0x154 := the next car (L111);
//  - each +0x1C0 head (this[112], in list order) while both lists last: +0x154 := the next car.
//The recode's +0x1C0: the class-28 heads (not the 31 record) whose team link
//    crew_leader_index1 is the team record, in append order.
void World::deal_team_cars(TeamSchedule& ts) {
    auto& all = entities_.all_mutable();
    if (ts.gang < 0 || ts.head1 == 0 || ts.head1 > all.size()) return;
    const std::vector<std::size_t> cars = car_list(static_cast<std::size_t>(ts.gang), ts.head1);
    std::size_t k = 0;
    bool more = !cars.empty();   // v4
    const auto take = [&]() -> std::uint32_t {
        const std::uint32_t c = k < cars.size() ? static_cast<std::uint32_t>(cars[k]) + 1 : 0;
        if (k < cars.size()) ++k;
        more = k < cars.size();
        return c;
    };
    std::int16_t key_prev = 0;   // v1
    std::uint32_t car = 0;       // v16
    bool team_is_row = false;    // v19
    for (TeamRow& row : ts.rows) {
        if (row.man1 == ts.head1) team_is_row = true;
        const std::int16_t key = row.slot[0];
        if (key != key_prev) {
            key_prev = key;
            if (key == 0) continue;
            car = more ? take() : 0;
        }
        if (key_prev != 0) row.car1 = car;
    }
    if (!team_is_row && more) all[ts.head1 - 1].car_slot1 = take();
    if (!more) return;
    for (const auto h : ordered_squad_heads(all, ts.head1 - 1)) {
        if (!more) break;
        all[h].car_slot1 = take();
    }
}

// (round 4): the commit's weekly re-park, 0x48FF60, after the hand-out
// (L1243): block +0x250 := the team position v195, then every car of the team record's +0x220
// list (this[136], L1248) takes vt+0x3C(&v195) (L1264) = 0x614E10: the 0x6161E0 parking spiral
// from that position, one rand(0x2F3) a car (park_new_car_at_hq, KIT1). The early
// return (@0x49145C) skips it. The team position is v195 = the commit's start (L616, copied from +0x250 after 0x499820 over the whole
// list at L601: the gang's HQ or the shortest-route Office; the caller passes it). Reduction (named): a
// car someone is driving keeps its trip (the recode's journey would be torn).
void World::repark_team_cars(const TeamSchedule& ts, int pc, int pr) {
    if (!grid_ || ts.gang < 0 || ts.head1 == 0) return;
    auto& all = entities_.all_mutable();
    if (ts.head1 > all.size()) return;
    for (const std::size_t ci : car_list(static_cast<std::size_t>(ts.gang), ts.head1)) {
        Entity& car = all[ci];
        if (car.driver_index1 != 0) continue;
        (void)DrivingSystem::park_new_car_at_hq(entities_, *grid_, pc, pr, car, rng_.get());
        driving_.note_placed(static_cast<std::uint32_t>(ci), car);
        traffic_.reseat_gang_car(entities_, ci);   // round 18: 0x614E10's tail on the mover's state
    }
}

// The gang weekly's car walks (the remainder; player reports on 1.5, "traffic
// jams"). Each car of the garage +0x19C (0x6CFB30, after the HQ check and ahead of every
// member) takes vt+0x34 = 0x615B90 and has its rider bank +0x28 freed. Each car of a
// class-31 lieutenant's +0x220 (0x48E140, every arm reaches it) first takes vt+0x3C =
// 0x614E10 with the command's +0x2D0 (v188, the HQ point), then the same two. So no gang car keeps
// a route over the rollover. Without it a car caught in a turn kept the turn's node through the
// commit's re-park (0x614E10 frees no route), was thrown back to that corner on the next tick, drove
// home with nobody in it, met its own hold (+0x2C bit 7) there and stood in the lane all week with
// the traffic behind it (Scene1 week 2, the corner by the HQ at 107, 47).
void World::weekly_gang_cars(std::size_t g, std::uint32_t holder1) {
    if (!grid_ || g >= gangs_.size()) return;
    const VehicleAuxTable* aux = aux_table_.ready() ? &aux_table_ : nullptr;
    const GangDef& gd = gangs_[g];
    for (const std::size_t ci : car_list(g, holder1)) {
        if (holder1 != 0 && gd.hq_col >= 0 && gd.hq_row >= 0) {
            Entity& car = entities_.all_mutable()[ci];
            if (DrivingSystem::park_new_car_at_hq(entities_, *grid_, gd.hq_col, gd.hq_row, car, rng_.get())) {
                driving_.note_placed(static_cast<std::uint32_t>(ci), car);
                traffic_.reseat_gang_car(entities_, ci);
            }
        }
        traffic_.week_reset_gang_car(entities_, ci, *rng_, aux);
        driving_.end_car_week(entities_, ci, movement_);
        driving_.note_placed(static_cast<std::uint32_t>(ci), entities_.all()[ci]);
    }
}

// 0x495770's rows part (049/00495770.txt), behind the caller's +0xC0 test. The money
// part (kinds 7 / 0x12 / 0x15, fL41-fL66) is OrderSystem::order_target_handback. The record
// whose id (+6) is the order's (+2) takes the order's +28 back (+32, fL70-fL100). With 0x20:
//  - 0x80 clear (a record): every slot of every row holding the record := 0 (fL110-fL122); the
//    rows of the man and of his +0x114 men -> state 0 (fL124-fL145); the record +80 := 1;
//  - 0x80 set (the waiting GoTo): those rows -> 0, then 2 when 0x40 is clear (fL172-fL187);
//  - the team +0x179 := 1 (fL162).
// The recode's id is the order serial (the copies 0x567220 keep it). A
// squad member's copy (kOrderAutoIssued, the 0x4D7B90 clone) is run goals-only in retail
// (0x6F22D0) and never reaches 0x4C5D70, so it hands nothing back here.
void World::team_handback(std::size_t person, const Order& o) {
    if ((o.flags & kOrderReport) == 0 || (o.flags & kOrderAutoIssued) != 0) return;
    const auto& all = entities_.all();
    if (person >= all.size()) return;
    const auto p1 = static_cast<std::uint32_t>(person) + 1;
    const std::uint32_t team = box_head_of(all, p1);
    TeamSchedule* ts = nullptr;
    for (TeamSchedule& t : team_scheds_)
        if (t.gang == all[person].gang && team != 0 && t.head1 == team) ts = &t;
    if (!ts) return;   // the +0xC0 == 0 gate, or a team with no table this week
    team_upkeep_494D50(*ts);   // 0x495770 @0x49579D, before the record match
    std::vector<std::uint32_t> men = crew_list(all, p1);
    for (const std::uint32_t m1 : all[person].squad)
        if (std::find(men.begin(), men.end(), m1) == men.end()) men.push_back(m1);
    men.push_back(p1);
    const bool goto80 = (o.flags & kOrderCopy80) != 0;
    std::int16_t ri = 0;
    for (std::size_t k = 0; k < ts->recs.size() && o.serial != 0; ++k)
        if (ts->recs[k].c.order.serial == o.serial) {
            ri = static_cast<std::int16_t>(k + 1);
            ts->recs[k].c.order.money = o.money;   // +32 := +28
            break;
        }
    for (TeamRow& row : ts->rows) {
        if (!goto80 && ri != 0)
            for (std::int16_t& sl : row.slot)
                if (sl == ri) sl = 0;
        if (std::find(men.begin(), men.end(), row.man1) == men.end()) continue;
        row.state = kRowOpen;
        if (goto80 && (o.flags & kOrderReleased40) == 0) row.state = kRowGathered;
    }
    if (!goto80 && ri != 0) ts->recs[static_cast<std::size_t>(ri - 1)].done = true;
    ts->want_handout = true;
}

// The waiting Guard 0x4CB0C0 phase 1 with 0x8000 (@0x4CB2D6-@0x4CB2E1): his team
// (+0xC0) +0x179 := 1, then Stop(0, 32) and the exec again.
void World::team_poke(std::size_t person) {
    const auto& all = entities_.all();
    if (person >= all.size()) return;
    const std::uint32_t team = box_head_of(all, static_cast<std::uint32_t>(person) + 1);
    for (TeamSchedule& t : team_scheds_)
        if (team != 0 && t.head1 == team && t.gang == all[person].gang) t.want_handout = true;
}

// (round 12): +0xB8 bit 0 of 0x4C3DD0's orderless arm (@0x4C4D33), the recode's
// "a row man of a team schedule" (the same stand-in the pump below reads).
bool World::team_row_man(std::size_t person) const {
    for (const TeamSchedule& ts : team_scheds_)
        for (const TeamRow& row : ts.rows)
            if (row.man1 == person + 1) return true;
    return false;
}

// A beaten man walks home by himself. He leaves his meeting (0x522570), and a hood of a crew is made a
// gangster off his leader's list, as 0x6DA6D0 makes the man who walks for a street order: so he takes street
// orders, and goes on home after one (0x4C3DD0 with no order). His row of the week goes at the next 0x494D50.
void World::beaten_leaves(std::size_t person) {
    auto& all = entities_.all_mutable();
    if (person >= all.size()) return;
    const auto p1 = static_cast<std::uint32_t>(person) + 1;
    (void)meetings_.leave_522570(p1, entities_);
    Entity& e = all[person];
    if (e.raw_tag == 29 && (e.head_index1 != 0 || e.squad_leader1 != 0)) {
        orders_.leave_squads(person, entities_);
        e.raw_tag = 28;
        e.type_index = 28;
        link_head(all, person, 0);
        append_team_head(all, e);
    }
    e.week_order_mode = 0;   // kModeNormal
    const std::uint32_t team = box_head_of(all, p1);
    for (TeamSchedule& t : team_scheds_)
        if (team != 0 && t.head1 == team && t.gang == e.gang) t.want_handout = true;
}

// The team tick 0x496DF0 (`if (+0x179) { 0x404877; +0x179 := 0 }`) per team,
// after 0x4C3DD0's orderless arm (fL205-fL209, @0x4C4D33): a class-28 / 31 man with no order
// (+0x54 == 0), not held (+0x84 & 0x80), with a gang, off the cell 0x6E1350 returns, who is a
// row man (+0xB8 bit 0) of a team (+0xC0) sets that team's +0x179. (Its other arm, the
// Return-to-Base of a non-row man, is the idle rule's: not ported here.) The pump runs on the
// person-update tick, where 0x4C3DD0 and 0x496DF0 run.
void World::pump_team_schedules() {
    auto& all = entities_.all_mutable();
    for (std::size_t k = 0; k < team_scheds_.size(); ++k) {
        TeamSchedule& ts = team_scheds_[k];
        for (const TeamRow& row : ts.rows) {
            if (ts.want_handout) break;
            const std::uint32_t m1 = row.man1;
            if (m1 == 0 || m1 > all.size()) continue;
            const Entity& m = all[m1 - 1];
            if (!m.alive || !m.on_map() || m.arrested || m.custody || m.gang != ts.gang) continue;
            if (m.raw_tag != 28 && m.raw_tag != 31) continue;   // 0x4C3DD0 is the 28 / 31 tick
            const OrderQueue* q = orders_.queue(m1 - 1);
            if (q && (q->has_current() || q->pending_count() != 0)) continue;
            int bc = -1, br = -1;
            if (!orders_.gang_base_of(m, bc, br)) continue;
            if (m.fine_col == bc && m.fine_row == br) continue;
            ts.want_handout = true;
        }
        if (!ts.want_handout) continue;
        ts.want_handout = false;
        std::vector<CapturedOrder> out;
        team_handout(ts, out);
        if (!out.empty()) meetings_.release_direct(ts.gang, out, entities_, orders_);
    }
}

// 0x760880 â€” the lawyer's order-list gate, per order (the recode's lawyer
// verbs apply one at a time, so the list time sum Î£ CrimeTime > 12000 -> -1
// has no list to sum).
int World::lawyer_order_refusal(std::size_t g, OrderKind kind,
                                std::int64_t amount) const {
    if (g >= gangs_.size() || g >= gang_slots()) return kRefusalNone;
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

// 0x760880 walks the WHOLE list, the new order last. Per order the kind arms
// (38 / 42 / 43 pass, 41 needs the cash, 39 / 40 the politics gates), and the sum of the Crime
// table's order times (Crime.xtx rows 38-43: 12000 / 12000 / 12000 / 12000 / 0 / 0) must stay
// <= 12000 (city+0x86E8) or the verdict is -1. The recode's lawyer list holds only the
// book-booked lawyer orders, so only those kinds are walked (a stray non-lawyer kind in the queue
// is not one of retail's list).
int World::lawyer_time_used(std::size_t g) const {
    int used = 0;
    lawyer_schedule(g, nullptr, used);
    return used;
}

int World::lawyer_list_refusal(std::size_t g, const Order& next) const {
    int used = 0;
    return lawyer_schedule(g, &next, used);
}

int World::lawyer_schedule(std::size_t g, const Order* next, int& used) const {
    if (g >= gangs_.size() || g >= gang_slots()) return kRefusalNone;
    const std::uint32_t law1 = gangs_[g].attorney_index1;
    std::vector<const Order*> list;
    if (law1 != 0) {
        if (const OrderQueue* q = orders_.queue(law1 - 1)) {
            if (const Order* c = q->current()) list.push_back(c);
            for (const Order& o : q->pending()) list.push_back(&o);
        }
        if (planning())
            for (const CapturedOrder& ce : week_plan(g).entries)
                if (ce.unit_index1 == law1) list.push_back(&ce.order);
    }
    if (next) list.push_back(next);
    const auto lawyer_kind = [](OrderKind k) {
        return k == OrderKind::EmployPolice || k == OrderKind::BribeOfficial ||
               k == OrderKind::ResumeCrime || k == OrderKind::WithdrawCampaign ||
               k == OrderKind::GoStraight || k == OrderKind::RunForOffice;
    };
    std::int64_t sum = 0;
    for (const Order* o : list) {
        if (!lawyer_kind(o->kind)) continue;
        if (next) {
            const int r = lawyer_order_refusal(g, o->kind, o->money);
            if (r != kRefusalNone) return r;
        }
        const bool long_order = o->kind == OrderKind::EmployPolice ||
                                o->kind == OrderKind::BribeOfficial ||
                                o->kind == OrderKind::GoStraight ||
                                o->kind == OrderKind::RunForOffice;
        const auto row = static_cast<std::size_t>(o->kind);
        sum += crime_table_ && row < crime_table_->size() ? (*crime_table_)[row].order_time
                                                          : (long_order ? week_time() : 0);
    }
    used = static_cast<int>(std::clamp<std::int64_t>(sum, 0, week_time()));
    return sum > week_time() ? kRefusalNotEnoughTime : kRefusalNone;
}

}  // namespace goc::core
