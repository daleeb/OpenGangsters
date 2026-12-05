#include "core/sim/meetings.h"

#include <algorithm>

#include "core/economy/gang_finance.h"   // bank_posted_till
#include "core/entity/person_class.h"

namespace goc::core {
namespace {

// (inference, no summons anchor): 0x5226D0 sends the command
// object (class 30, the recode's raw_tag-31 boss) to its exits in both arms
// (@0x522D23-@0x522D34, @0x522839-@0x52284A), so he is never checked in and is
// not summoned.
bool is_field_unit(const Entity& e, std::uint32_t idx1, const GangCommands* commands) {
    if (e.kind != EntityKind::Person || !e.on_map()) return false;
    if (e.raw_tag == 26 || e.raw_tag == 27) return false;   // The +0x488 / +0x48C slots
    if (is_gang_command(e, idx1, commands)) return false;
    return e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31 ||
           e.source_section == 0xFF;
}

// The recode's reading of retail's removal test (+0x24 & 0x38000000 != 0),
// as the list-A purge in tick() has it: dead, or taken into custody.
bool gone(const Entity& e) { return !e.alive || e.custody; }

// 0x5226D0's no-host arms (@0x522D1E): an arriving lieutenant or boss hosts;
// a hood is promoted first (the lone-hood arm: a booked week order on a
// leaderless crew turns the first hood into a lieutenant).
// 0x5226D0 builds a 0x160 object (0x4C3760) copied by
// 0x4D9C20: class byte := 28 (type_index), +0xBC := 0, wage and demand copied, no
// re-quote; so the seat's figure keeps base 50.
// 0x4D9C20's base copy 0x6F8A70 takes +0xC0 (and +0xBC) from the
// hood before the +0xBC store, so the new head keeps his team (crew_leader_index1).
void seat_host(Meeting& m, std::uint32_t idx1, Entity& p, int& promotions) {
    if (p.raw_tag != 28 && p.raw_tag != 31) {
        p.raw_tag = 28;
        p.type_index = 28;
        p.head_index1 = 0;
        ++promotions;
    }
    m.host_index1 = idx1;
}

}  // namespace

std::uint32_t MeetingSystem::create(int gang, std::uint32_t host_index1,
                                    const std::vector<std::uint32_t>& members,
                                    std::vector<CapturedOrder> captured,
                                    EntityStore& entities, OrderSystem& orders,
                                    MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    Meeting m;
    m.id = next_id_++;
    m.gang = gang;
    // Anchor at the host (or the first member) — the crew's Monday spot.
    std::uint32_t anchor_src = host_index1;
    if (anchor_src == 0 || anchor_src > all.size())
        anchor_src = members.empty() ? 0 : members.front();
    if (anchor_src == 0 || anchor_src > all.size()) return 0;
    m.anchor_col = all[anchor_src - 1].fine_col;
    m.anchor_row = all[anchor_src - 1].fine_row;
    // 0x60BAB0 staging: nudge the anchor onto a walkable cell — and
    // specifically one CLEAR OF THE ROADWAY (adjudication): retail
    // crews "cluster on a sidewalk spot Monday morning" (the rendezvous
    // perturbation re-rolls until walkable, and the visible
    // result is a pavement huddle). Retail could seat a muster anywhere
    // because its cars never brake for big-family persons; the recode's
    // car-side hold turns an on-carriageway muster into a lane wall — the
    // round-5 8% journey-abort cluster at HQ-approach kerbs. Two-pass:
    // prefer a stand-clear cell (ring 0..4), fall back to any walkable
    // cell (the old rule) only when the neighbourhood has none.
    {
        std::uint16_t best_col = m.anchor_col, best_row = m.anchor_row;
        bool found = movement.stand_clear_of_traffic(m.anchor_col,
                                                     m.anchor_row);
        for (int r = 1; r <= 4 && !found; ++r) {
            for (int dy = -r; dy <= r && !found; ++dy)
                for (int dx = -r; dx <= r && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (movement.stand_clear_of_traffic(m.anchor_col + dx,
                                                        m.anchor_row + dy)) {
                        best_col =
                            static_cast<std::uint16_t>(m.anchor_col + dx);
                        best_row =
                            static_cast<std::uint16_t>(m.anchor_row + dy);
                        found = true;
                    }
                }
        }
        if (!found && !movement.walkable(m.anchor_col, m.anchor_row)) {
            for (int r = 1; r <= 4 && !found; ++r) {
                for (int dy = -r; dy <= r && !found; ++dy)
                    for (int dx = -r; dx <= r && !found; ++dx) {
                        if (std::max(std::abs(dx), std::abs(dy)) != r)
                            continue;
                        if (movement.walkable(m.anchor_col + dx,
                                              m.anchor_row + dy)) {
                            best_col = static_cast<std::uint16_t>(
                                m.anchor_col + dx);
                            best_row = static_cast<std::uint16_t>(
                                m.anchor_row + dy);
                            found = true;
                        }
                    }
            }
        }
        if (found) {
            m.anchor_col = best_col;
            m.anchor_row = best_row;
        }
    }
    m.captured = std::move(captured);
    for (const CapturedOrder& c : m.captured)
        if (c.order.crew > m.max_crew) m.max_crew = c.order.crew;

    // Members (host included when set) walk to the perturbed anchor with
    // mode GoingToMeeting; their queues are cleared for the week muster
    // (the original clears the leader's book + current order).
    auto summon = [&](std::uint32_t idx1) {
        if (idx1 == 0 || idx1 > all.size()) return;
        Entity& e = all[idx1 - 1];
        if (!is_field_unit(e, idx1, &commands_)) return;
        if (std::find(m.en_route.begin(), m.en_route.end(), idx1) !=
            m.en_route.end())
            return;
        e.week_order_mode = kModeGoingToMeeting;
        m.en_route.push_back(idx1);
        orders.clear(idx1 - 1);
        Order go;
        go.kind = OrderKind::GoTo;
        go.flags = kOrderAutoIssued | kOrderNoDistract;
        // Small per-member scatter so the crew clusters, not stacks — the
        // scatter target must also stand clear of the roadway: a
        // ±1 jitter off a pavement anchor otherwise seats a slice of every
        // 80-man muster ON the adjacent lane cells for the whole
        // quarter-week rendezvous window.
        const int jx = static_cast<int>(rng.next_u32() % 3) - 1;
        const int jy = static_cast<int>(rng.next_u32() % 3) - 1;
        const bool jok = movement.stand_clear_of_traffic(m.anchor_col + jx,
                                                         m.anchor_row + jy);
        go.dest_col = static_cast<std::uint16_t>(jok ? m.anchor_col + jx
                                                     : m.anchor_col);
        go.dest_row = static_cast<std::uint16_t>(jok ? m.anchor_row + jy
                                                     : m.anchor_row);
        orders.assign(idx1 - 1, go);
    };
    if (host_index1 != 0) summon(host_index1);
    for (std::uint32_t idx1 : members) summon(idx1);
    if (m.en_route.empty()) return 0;
    // The meeting is OWNED by its crew leader from creation (+0x68 host —
    // Meeting_CreateForGroups runs on the lieutenant and AddMembers him
    // first); check-in only takes over hosting for leaderless crews (the
    // 0x5226D0 lone-hood promotion arm) or a boss walk-in.
    if (host_index1 != 0 &&
        std::find(m.en_route.begin(), m.en_route.end(), host_index1) !=
            m.en_route.end())
        m.host_index1 = host_index1;
    meetings_.push_back(std::move(m));
    return meetings_.back().id;
}

// Meeting_CheckIn 0x5226D0 — the roster-transfer machine.
void MeetingSystem::check_in(Meeting& m, std::uint32_t idx1,
                             EntityStore& entities, OrderSystem& orders,
                             MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (idx1 == 0 || idx1 > all.size()) return;
    Entity& p = all[idx1 - 1];
    // Retail's class byte. The command (class 30) leaves list A
    // and takes neither arm's case: no host @0x522D23-@0x522D34 (1Ch hosts, 1Dh is
    // promoted, 1Fh hosts, else 0x522850), a host @0x522839-@0x52284A (1Ch, 1Dh, 1Fh,
    // else out). A lieutenant the recode keeps as raw_tag 28 is class 31 on his
    // type_index (person_class), and takes the 1Fh arm.
    const int cls = person_class(p, idx1, &commands_);
    if (cls == kClassCommand) return;
    p.week_order_mode = kModeAtMeeting;
    orders.clear(idx1 - 1);   // stand and wait (order type 4)
    // An arrival standing ON the carriageway steps to the nearest clear
    // spot before settling in for the wait: check-in fires within
    // cheb 1 of the anchor, so a member whose walk ended on the lane cell
    // beside a kerb anchor otherwise stands mid-road for the rendezvous
    // window (up to a quarter week) — the crowd wall the round-5 soak
    // caught. Same ring-step idiom as the pocket exits (sub 48,48 centre).
    if (!movement.stand_clear_of_traffic(p.fine_col, p.fine_row)) {
        bool moved = false;
        for (int r = 1; r <= 2 && !moved; ++r)
            for (int dy = -r; dy <= r && !moved; ++dy)
                for (int dx = -r; dx <= r && !moved; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (movement.stand_clear_of_traffic(p.fine_col + dx,
                                                        p.fine_row + dy)) {
                        p.fine_col =
                            static_cast<std::uint16_t>(p.fine_col + dx);
                        p.fine_row =
                            static_cast<std::uint16_t>(p.fine_row + dy);
                        p.sub_x = 48;
                        p.sub_y = 48;
                        moved = true;
                    }
                }
    }

    // A host index past the entity list (a save can hand one in;
    // the load-side check is save_state's) reads as no host. The host was
    // indexed below with no bounds test.
    if (m.host_index1 > all.size()) m.host_index1 = 0;
    // C8 (0x5226D0 @0x5227F9..0x52281B): every check-in first reads the
    // host's life state (+0x24 & 0x38000000) and zeroes +0x68 when he is no
    // longer alive; the arrival then takes the no-host arms. The host was
    // kept whatever became of him: arrivals joined a corpse, a second
    // lieutenant was demoted under one.
    if (m.host_index1 != 0 && gone(all[m.host_index1 - 1])) m.host_index1 = 0;

    if (m.host_index1 == 0) {
        seat_host(m, idx1, p, promotions);   // first leader hosts / promotion
        m.arrived.push_back(idx1);
        return;
    }
    if (idx1 == m.host_index1) { m.arrived.push_back(idx1); return; }

    Entity& host = all[m.host_index1 - 1];
    // Every link 0x5226D0 writes is +0xBC, the crew head
    // (head_index1: @0x522A11 / @0x522A7A / @0x522B07 / @0x522B84 / @0x522C46); it only
    // reads +0xC0 (@0x5228B9, @0x522C4C), and 0x6F8B60's copy into a hood keeps +0xC0, so
    // no man's team (crew_leader_index1) changes at a check-in.
    if (cls == 31) {
        // Lieutenant takeover (0x522B12): the host's team takes the arrival as
        // leader (+0xBC), and the host himself, whatever his class, is rebuilt as a
        // 0xCC hood (0x6F8B60 copy, +0xBC = the arrival) and his old object freed.
        // This arm belonged to the recode's raw_tag-31 boss; retail's
        // class 31 is the lieutenant record (the recode's raw 28 / type 31).
        for (std::uint32_t a1 : m.arrived) {
            if (a1 == 0 || a1 > all.size()) continue;
            all[a1 - 1].head_index1 = idx1;
            ++handovers;
        }
        host.raw_tag = 29;
        host.type_index = 29;   // A hood's class byte
        host.team_box = 0;      // The old 0x284 is freed with its +0x180
        host.head_index1 = idx1;
        ++demotions;
        m.host_index1 = idx1;
        m.arrived.push_back(idx1);
        return;
    }
    if (cls == 28) {
        // DEMOTION: a second lieutenant at the meeting becomes a hood; his
        // crew transfers to the host. His +0x114 men (the persons whose
        // +0xBC names him, head_index1) take +0xBC = the host (0x5226D0 case 28's walk).
        p.raw_tag = 29;
        p.type_index = 29;   // A hood's class byte
        p.head_index1 = m.host_index1;
        ++demotions;
        for (Entity& e : all) {
            if (e.kind != EntityKind::Person) continue;
            if (e.head_index1 == idx1) {
                e.head_index1 = m.host_index1;
                ++handovers;
            }
        }
        m.arrived.push_back(idx1);
        return;
    }
    // Hood joins the host's crew (0x5226D0 case 29: +0xBC := the host).
    p.head_index1 = m.host_index1;
    m.arrived.push_back(idx1);
}

// Person_WeekOrderComplete 0x4C3AA0 banking: the rule is gang_finance.cpp's bank_posted_till
// (the weekly remit runs it at the rollover; this wrapper is the test hook's).
void MeetingSystem::bank_till(Entity& e, std::uint32_t index1,
                              std::vector<GangDef>& gangs) {
    // The rule lives in gang_finance.cpp (bank_posted_till), run by the weekly remit.
    if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= gangs.size()) return;
    banked += bank_posted_till(e, index1, gangs[static_cast<std::size_t>(e.gang)], grid_scratch_);
}

void MeetingSystem::finish(Meeting& m, EntityStore& entities,
                           OrderSystem& orders) {
    auto& all = entities.all_mutable();
    // Crew-size prune (Meeting_Update step 2). Capacity per the 0x522EA0
    // contract = list A (members still en route) + the checked-in crew —
    // the original counts the WHOLE expected group, not just arrivals, so
    // slow walkers (watchdog finishes) don't shrink the crew on paper;
    // their jobs hand over to the host on release anyway. Orders whose
    // crew requirement exceeds that capacity are cancelled and the gang's
    // failure mask learns the kind (recruiting consumes it) — the muster
    // pre-drafts crews (world.cpp), so this fires only for deaths/edges.
    int capacity = static_cast<int>(m.arrived.size());
    for (std::uint32_t idx1 : m.en_route) {
        if (idx1 == 0 || idx1 > all.size()) continue;
        const Entity& e = all[idx1 - 1];
        if (e.alive && !e.custody) ++capacity;
    }
    // U7 (the ORD follow-up): 0x522EA0 walks the queue only when the
    // group holds fewer men than its cached most demanding kind (this[35]) and
    // drops an order whose kind's AUTHORED manpower (Crime.xtx +4, game dword
    // 1471 + 8 * kind) passes the men; a kept order's crew byte is not read
    // there. The team's schedule rebuild 0x494D50 then cuts a kept
    // order whose crew +17 passes the men to the men (one whose authored
    // manpower passes them is skipped). The recode tested the order's own crew,
    // so a human card booked over the men there (its spinner caps at the team
    // + 1) was dropped though its kind needs fewer. CHOICE: the cut
    // sits here, at the release (the recode has no per-team schedule rebuild);
    // without Crime.xtx (fixtures) the crew stands in for the column.
    const auto authored = [&](const CapturedOrder& c) {
        const auto row = static_cast<std::size_t>(c.order.kind);
        if (crimes_ && row < crimes_->size() && (*crimes_)[row].manpower > 0)
            return (*crimes_)[row].manpower;
        return static_cast<int>(c.order.crew);
    };
    std::vector<CapturedOrder> kept;
    kept.reserve(m.captured.size());
    bool pruned_seats = true;   // a seat with no order ahead of it is dropped
    for (CapturedOrder& c : m.captured) {
        // (lane DSP1): a squad seat rides with its order (kept or dropped).
        if (is_squad_seat(c)) {
            if (!pruned_seats) kept.push_back(std::move(c));
            continue;
        }
        if (authored(c) > capacity) {
            if (gangs_scratch_ && m.gang >= 0 &&
                static_cast<std::size_t>(m.gang) < gangs_scratch_->size() &&
                static_cast<int>(c.order.kind) < 32)
                (*gangs_scratch_)[static_cast<std::size_t>(m.gang)]
                    .failed_kinds |= 1u << static_cast<int>(c.order.kind);
            if (telemetry_) ++telemetry_->wk_crew_drops;
            sim_log("muster prune: gang %d '%s' manpower %d > capacity %d "
                    "(order cancelled, failure mask set)",
                    m.gang, order_name(c.order.kind), authored(c), capacity);
            pruned_seats = true;   // its seats go with it
            continue;
        }
        pruned_seats = false;
        if (static_cast<int>(c.order.crew) > capacity)   // 0x494D50 L444
            c.order.crew = static_cast<std::uint8_t>(capacity);
        kept.push_back(std::move(c));
    }
    // Release: each captured order goes to its planned unit when it
    // attended, else to the host (jobs hand over with the crew). A
    // hostless watchdog finish (leaderless crew still walking) releases
    // to the planned unit directly. An order whose taker is off
    // the map by now goes with him, as in retail (0x522EA0 splices the
    // captured queues into the host's book whatever his state, and into
    // nobody's when there is no host); a host lost before the finish has
    // been replaced by then (check_in, the list-A purge in tick()).
    std::vector<std::pair<std::uint32_t, int>> crews;   // unit1, max crew
    const bool ai_meeting = gangs_scratch_ && m.gang >= 0 &&
                            static_cast<std::size_t>(m.gang) < gangs_scratch_->size() &&
                            !(*gangs_scratch_)[static_cast<std::size_t>(m.gang)].human;
    // (lane DSP1): each seat's man goes to the squad of the unit its order
    // was handed to (0x495C00: the row group's men, +0xBC = the head).
    std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> seated;
    std::vector<std::uint32_t> seat_men;
    std::uint32_t last_unit1 = 0;
    for (CapturedOrder& c : kept) {
        if (is_squad_seat(c)) {
            if (last_unit1 == 0 || c.unit_index1 == 0 || c.unit_index1 == last_unit1) continue;
            auto it = std::find_if(seated.begin(), seated.end(),
                                   [&](const auto& p) { return p.first == last_unit1; });
            if (it == seated.end()) {
                seated.push_back({last_unit1, {}});
                it = seated.end() - 1;
            }
            if (std::find(it->second.begin(), it->second.end(), c.unit_index1) ==
                it->second.end())
                it->second.push_back(c.unit_index1);
            if (std::find(seat_men.begin(), seat_men.end(), c.unit_index1) == seat_men.end())
                seat_men.push_back(c.unit_index1);
            continue;
        }
        last_unit1 = 0;
        std::uint32_t unit1 = c.unit_index1;
        const bool attended =
            std::find(m.arrived.begin(), m.arrived.end(), unit1) !=
            m.arrived.end();
        if (!attended && m.host_index1 != 0) unit1 = m.host_index1;
        if (unit1 == 0 || unit1 > all.size()) continue;
        if (!all[unit1 - 1].on_map()) continue;
        orders.assign(unit1 - 1, booked_order(c.order));
        ++releases;
        last_unit1 = unit1;
        // S34b / C17.2 (step 3): an AI week's schedule commit 0x48FF60 -> 0x496310 ->
        // 0x495C00 picks each row's head (class 31 over 28 over 29); a class-29 hood is copied
        // into a new 0x160 class-28 record (0x4D9C20 @0x495D47, wage and demand copied, no
        // re-quote) whose +0xC0 is the team, and the row's orders are handed to him (0x4C8BB0
        // @0x496A44). C17 counter 5: 22 of 23 kept Collects went to such a head, 1 to the
        // team's own class-31 record; counters 0-5 ran 87 class 28, 14 class 31, 0 hoods. The
        // recode's team is the host; his own orders stay his. Reductions: the record stays (no
        // new id), and the promotion sits at the release, after the check-ins (whose
        // second-leader arm would demote a rank-28 arrival).
        // 0x4D9C20 copies +0xC0 (his team, crew_leader_index1, the
        // muster's draft) through 0x6F8A70 and stores +0xBC := 0.
        if (ai_meeting && unit1 != m.host_index1) {
            Entity& r = all[unit1 - 1];
            if (r.raw_tag == 29) {
                r.raw_tag = 28;
                r.type_index = 28;
                r.head_index1 = 0;
            }
        }
        auto it = std::find_if(crews.begin(), crews.end(),
                               [&](const auto& p) { return p.first == unit1; });
        if (it == crews.end())
            crews.emplace_back(unit1, static_cast<int>(c.order.crew));
        else if (static_cast<int>(c.order.crew) > it->second)
            it->second = static_cast<int>(c.order.crew);
    }
    // Squad assembly (0x48FF60): a unit given a
    // crew-n order takes n-1 squad members from the assembled crew — the
    // attendees left without a released order of their own (the retail
    // pool +0x1A0 minus the picked missions), each unlinked from the pool
    // once picked. The 0x49B540 score pick ((m+0x80 + Σ masked skills +
    // noise)/(1+n) >= 32) reads the per-tier skill-mask rows gang+0xF4[tier],
    // whose writer is not located: the recode takes the pool in arrival
    // order (documented reduction). A short pool leaves the squad short
    // (a failed pick jumps out @0x4909F7, nothing aborts). The boss (tag 31)
    // never joins a squad.
    for (const auto& [unit1, crew] : crews) {
        if (crew <= 1) continue;
        std::vector<std::uint32_t> picks;
        // (lane DSP1): a dispatched team's crew order takes its own rows' men
        // (the seats), those that came; a seat short leaves the squad short, as a failed
        // 0x49B540 pick does (@0x4909F7).
        const auto st = std::find_if(seated.begin(), seated.end(),
                                     [&](const auto& p) { return p.first == unit1; });
        if (st != seated.end()) {
            for (const std::uint32_t a1 : st->second) {
                if (static_cast<int>(picks.size()) >= crew - 1) break;
                if (a1 == 0 || a1 > all.size() || a1 == unit1) continue;
                if (std::find(m.arrived.begin(), m.arrived.end(), a1) == m.arrived.end())
                    continue;
                const Entity& p = all[a1 - 1];
                // A seat man's own row orders were released above; the squad copy goes
                // over them (clone_to_squad) and they resume when the squad lets him go.
                if (!p.on_map() || p.raw_tag == 31 || p.squad_leader1 != 0 ||
                    !p.squad.empty())
                    continue;
                picks.push_back(a1);
            }
            if (!picks.empty()) orders.form_squad(unit1 - 1, picks, entities);
            continue;
        }
        for (std::uint32_t a1 : m.arrived) {
            if (std::find(seat_men.begin(), seat_men.end(), a1) != seat_men.end())
                continue;   // Another order's seat
            if (static_cast<int>(picks.size()) >= crew - 1) break;
            if (a1 == 0 || a1 > all.size() || a1 == unit1) continue;
            if (std::find_if(crews.begin(), crews.end(), [&](const auto& p) {
                    return p.first == a1;
                }) != crews.end())
                continue;
            const Entity& p = all[a1 - 1];
            if (!p.on_map() || p.raw_tag == 31 || p.squad_leader1 != 0 ||
                !p.squad.empty())
                continue;
            const OrderQueue* q = orders.queue(a1 - 1);
            if (q && q->has_current()) continue;
            picks.push_back(a1);
        }
        if (!picks.empty()) orders.form_squad(unit1 - 1, picks, entities);
    }
    // Attendees leave in week-order mode; the completion sweep banks their
    // take when the released orders finish.
    for (std::uint32_t a1 : m.arrived) {
        if (a1 == 0 || a1 > all.size()) continue;
        all[a1 - 1].week_order_mode = kModeInWeekOrder;
    }
    m.done = true;
}

void MeetingSystem::tick(EntityStore& entities, OrderSystem& orders,
                         MovementSystem& movement,
                         std::vector<GangDef>& gangs, const CityGrid* grid,
                         std::uint32_t ticks_per_week, int tick_scale) {
    gangs_scratch_ = &gangs;
    grid_scratch_ = grid;
    auto& all = entities.all_mutable();

    // Week-order completion sweep: a unit in mode 1 whose queue emptied returns to Normal
    // (the take stays carried until the rollover banks it).
    for (Entity& e : all) {
        if (e.kind != EntityKind::Person) continue;
        if (e.week_order_mode != kModeInWeekOrder) continue;
        if (!e.alive || e.custody) {
            e.week_order_mode = kModeNormal;
            continue;
        }
        const std::uint32_t idx =
            static_cast<std::uint32_t>(&e - all.data());
        const OrderQueue* q = orders.queue(idx);
        if (q && q->has_current()) continue;   // still working the week
        // No bank here. 0x4C3AA0's only callers are the class-28 vt+0x50 slot and
        // 0x48E140 (0x4049B2 @0x48F42A / @0x48F597 / @0x48F624), the rollover's weeklies; no
        // meeting function and no Person_Tick (0x4C3DD0) calls it or writes +0x514 / +0x4F0.
        e.week_order_mode = kModeNormal;
    }

    // Watchdog budget: a quarter week, clamped for tiny test weeks. Both
    // sides in SCALED units (m.ticks ages by tick_scale below) — a real-
    // tick age against the scaled ticks_per_week let a stuck muster hold
    // its crew (and the week's whole captured order book) for 2.5 weeks
    // at 10X before releasing (cold-seed starvation feeder).
    const int watchdog =
        std::max<int>(60, static_cast<int>(ticks_per_week / 4));

    for (Meeting& m : meetings_) {
        if (m.done) continue;
        // Staggered update (1/16 by id, the +0x24 phase byte), on the
        // 32-scaled-unit lattice: fire when the id-shifted age crosses a
        // 32-unit boundary. Pure function of the SERIALIZED age (m.ticks)
        // — a transient call counter here diverged the A/B save replays
        // (zero-divergence contract), and an `& 0xF` mask on a
        // tick_scale-strided age never fires for half the ids.
        // One call is one person update (the
        // World calls this on its heavy tick only), two base ticks, so the
        // age steps 2 * tick_scale and keeps its meaning in ticks (the
        // quarter-week watchdog, the 32-tick check-in). 0x663EF0
        // fires vt+0x10 when ((obj+0x20 + (city+0x504 >> 1)) & 0xF) == 0 inside
        // the heavy branch: once per 16 person updates, 32 ticks; the lattice
        // fires every 16 calls at speed 1. Reduction kept: retail's counter
        // city+0x504 steps 1 a tick whatever the speed, the recode's age by
        // tick_scale.
        const int aged = m.ticks + 2 * tick_scale;
        const bool fire = ((aged + 2 * static_cast<int>(m.id)) >> 5) !=
                          ((m.ticks + 2 * static_cast<int>(m.id)) >> 5);
        m.ticks = aged;
        if (!fire) continue;

        // Purge dead/removed members; arrivals check in.
        std::vector<std::uint32_t> still;
        still.reserve(m.en_route.size());
        for (std::uint32_t idx1 : m.en_route) {
            if (idx1 == 0 || idx1 > all.size()) continue;
            Entity& e = all[idx1 - 1];
            if (gone(e)) {   // died on the way
                // The host named at creation was lost before he
                // checked in. Retail seats no host until a check-in (the
                // ctor 0x521F90 zeroes +0x68, 0x5226D0 writes it, and this
                // purge, 0x522EA0 step 1, only unlinks list A), so a leader
                // who dies on the way never hosted: the first arrival did, a
                // lone hood by promotion, and the later arrivals joined him.
                // The recode names the host at creation, so the same end is
                // reached here: the earliest arrival still standing is
                // seated by the no-host arms and the arrived crew is his.
                // With nobody in yet the next check-in seats the host.
                // (CHOICE: the mapping onto the creation-time host is the
                // recode's; retail has no host to lose at this point.)
                if (idx1 == m.host_index1) {
                    m.host_index1 = 0;
                    for (const std::uint32_t a1 : m.arrived) {
                        if (a1 == 0 || a1 > all.size() || gone(all[a1 - 1]))
                            continue;
                        seat_host(m, a1, all[a1 - 1], promotions);
                        break;
                    }
                    if (m.host_index1 != 0)
                        for (const std::uint32_t a1 : m.arrived) {
                            if (a1 == 0 || a1 > all.size() ||
                                a1 == m.host_index1)
                                continue;
                            all[a1 - 1].head_index1 = m.host_index1;
                            ++handovers;
                        }
                }
                continue;
            }
            const int d = std::max(
                std::abs(static_cast<int>(e.fine_col) - m.anchor_col),
                std::abs(static_cast<int>(e.fine_row) - m.anchor_row));
            const OrderQueue* q =
                orders.queue(static_cast<std::size_t>(idx1 - 1));
            const bool walk_done = !q || !q->has_current();
            if (d <= 1 || (walk_done && m.ticks > 32)) {
                check_in(m, idx1, entities, orders, movement);
                continue;
            }
            still.push_back(idx1);
        }
        m.en_route = std::move(still);

        // Everyone in (or the watchdog fired): finish — release orders.
        // finish() runs BEFORE the en-route reset so the capacity count
        // still sees the stragglers (0x522EA0 counts list A as crew).
        if (m.en_route.empty() || m.ticks > watchdog) {
            if (m.host_index1 == 0 && m.arrived.empty() &&
                m.en_route.empty()) {
                m.done = true;   // nobody made it
            } else {
                finish(m, entities, orders);
            }
            for (std::uint32_t idx1 : m.en_route) {
                // Unarrived members drop back to Normal (mode reset).
                if (idx1 > 0 && idx1 <= all.size())
                    all[idx1 - 1].week_order_mode = kModeNormal;
            }
            m.en_route.clear();
        }
    }
    meetings_.erase(std::remove_if(meetings_.begin(), meetings_.end(),
                                   [](const Meeting& m) { return m.done; }),
                    meetings_.end());
}

}  // namespace goc::core
