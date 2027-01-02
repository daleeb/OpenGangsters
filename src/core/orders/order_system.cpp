#include "core/orders/order_system.h"
#include "core/orders/order_display.h"
#include "core/orders/detail_pursuit.h"
#include "core/rng/draw_trace.h"

#include "core/map/gang_host.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstdio>

#include "core/economy/economy.h"
#include "core/economy/gang_finance.h"   // unpost_displaced
#include "core/entity/crew_list.h"   // The +0x114 crew list
#include "core/entity/person_arms.h"   // 4A: vt+0x148
#include "core/entity/weapon_pose.h"
#include "core/entity/person_class.h"
#include "core/map/ring_walk.h"   // 0x60AD60, the bar spiral
#include "core/orders/group_time.h"   // 0x608B00's snap
#include "core/move/civilian_route.h"
#include "core/move/civilian_director.h"   // S34: 0x607530, the Collect's door point
#include "core/move/driving.h"
#include "core/move/reporter_patrol.h"   // The newspaper staff walkers
#include "core/police/justice.h"
#include "core/sim/election.h"   // The race record helpers
#include "core/police/payroll.h"
#include "core/police/witness.h"   // vt+0x64 valueScore
#include "core/sim/gang.h"   // gang_hostility_direct
#include "core/sim/sim_log.h"
#include "core/sim/world.h"   // wage_quote, the 0x460A20 quote the hire register pays

namespace goc::core {

namespace {
// S39 (main's ruling): the destination arm of the route entry 0x564060
// (@0x564159 onward). A walk's destination inside a building is moved to the door point of the
// door scan 0x6071E0 (none found: the master 0x5C4610 and the scan again), so a built
// destination whose door the scan finds is handed to the walk as it is, and the walk's plan
// ends it at that door point (MovementSystem::pick_directed_step, its two draws on the world's
// stream). A building with no door keeps the ring anchor (col, row) the caller found.
void walk_to_door(const MovementSystem& movement, int built_col, int built_row, int& col,
                  int& row) {
    if (!movement.walkable(built_col, built_row) && movement.door_start(built_col, built_row)) {
        col = built_col;
        row = built_row;
    }
}

// S39: a travel_leg to a built destination that ended at its door point (walk_to_door) has
// arrived, however far that door stands from the order's cell: retail's executors test the
// arrival on the building at the order's position (0x609F40 / 0x40764E = 0x4DD1B0), not by
// distance. The recode's distance guards stay for every other leg.
bool leg_reached(const MovementSystem& movement, std::size_t index, const Entity& e, int col,
                 int row, int reach) {
    return std::max(std::abs(col - static_cast<int>(e.fine_col)),
                    std::abs(row - static_cast<int>(e.fine_row))) <= reach ||
           movement.goto_arrived(index);
}

// 0x60B040(pos, r) (thunk 0x4033A5). Each try draws x then y as
// pos + rand(0x11) % (2r) - r, clamped to 0..199 / 0..159, and takes the first type 1..11
// cell that passes 0x609CF0 (0x408C33 = CivilianDirector::site_gate, its own rand % 4),
// moved to its master (0x408AEE), sub bytes (48, 48) (@this[2] = 0x3030). Fifty tries
// without one widen r by 5, with no other exit (1e: retail loops for ever). GUARD (a
// state retail would hang in): r stops at 16383, where retail's 16-bit `pos + rand % 2r - r`
// (@0x60B08F-@0x60B097) first wraps - about 163,000 tries, past any map that can pass the gate.
bool watch_scatter_point(const CityGrid* grid, const CivilianDirector* civ,
                         const MovementSystem& movement, IRng& rng, int& col, int& row) {
    if (!grid || !civ) return false;
    for (int r = 25; r <= 16383; r += 5) {
        for (int k = 0; k < 50; ++k) {
            const auto span = static_cast<std::uint32_t>(2 * r);
            int x = col + static_cast<int>(rng.next_u32() % span) - r;
            int y = static_cast<int>(rng.next_u32() % span) + row - r;
            x = std::clamp(x, 0, grid->search_w() - 1);
            y = std::clamp(y, 0, grid->search_h() - 1);
            const Cell* c = grid->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type < 1 || c->type > 11) continue;
            if (!civ->site_gate(x, y, movement, &rng)) continue;
            if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
                x = c->master_col;
                y = c->master_row;
            }
            col = x;
            row = y;
            return true;
        }
    }
    return false;
}
}  // namespace

namespace {
// The exec's "face the site" step (0x5D7FA0 @0x4D2F40 /
// 0x4D3829 / 0x4D40E1, after the Stop(32) push): the world-px delta from
// me to the order's site through the 0x5D7FA0 quantizer. The person stands
// (the Stop goal's action 2 = an 8-facing stand row) so the 8-facing 2:1
// octant arm runs. 0x5D7FA0 includes both pairs of sub bytes.
void face_site(const MovementSystem& movement, Entity& e, const Order& o) {
    const int dx = 96 * (static_cast<int>(o.dest_col) - e.fine_col) + o.dest_sub_x - e.sub_x;
    const int dy = 96 * (static_cast<int>(o.dest_row) - e.fine_row) + o.dest_sub_y - e.sub_y;
    std::uint8_t flip = 0;
    MovementSystem::face_toward(dx, dy, movement.row_facings(e), e.facing, flip);   // 0x5D7FA0 @0x5D7FE2
}
}  // namespace

const char* order_name(OrderKind k) {
    switch (k) {
        case OrderKind::GoTo: return "Go to";
        case OrderKind::GuardLocation: return "Guard location";
        case OrderKind::RunBusiness: return "Run business";
        case OrderKind::Shoot: return "Shoot target";
        case OrderKind::Stand: return "Stand";
        case OrderKind::AdjustProtection: return "Adjust protection";
        case OrderKind::BuyPremises: return "Buy premises";
        case OrderKind::CollectProtection: return "Collect protection";
        case OrderKind::DeliverMoney: return "Deliver money";
        case OrderKind::SetUpBusiness: return "Set up business";
        case OrderKind::Explore: return "Explore";
        case OrderKind::WorkAtBusiness: return "Work at business";
        case OrderKind::Patrol: return "Patrol";
        // 0x0F adjudicated RECRUIT this wave: OrderFailed
        // canonical 0xF "recruit"; status 0xF "Recruiting"; the
        // 0x4CF0A0 body is the offer/pool-insert machine (orders.h note).
        case OrderKind::Recruit: return "Recruit";
        case OrderKind::ReturnToBase: return "Return to base";
        case OrderKind::BribePerson: return "Bribe person";
        case OrderKind::ExtortBusiness: return "Extort business";
        case OrderKind::IntimidatePerson: return "Intimidate person";
        case OrderKind::Kidnap: return "Kidnap";
        case OrderKind::Raid: return "Raid business";
        case OrderKind::Meeting: return "Meeting";
        case OrderKind::Ambush: return "Ambush";
        case OrderKind::AssaultPerson: return "Assault person";
        case OrderKind::BombBusiness: return "Bomb business";
        case OrderKind::KillPerson: return "Kill person";
        case OrderKind::SmashUpBusiness: return "Smash up business";
        case OrderKind::TorchBusiness: return "Torch business";
        case OrderKind::TailPerson: return "Tail person";
        case OrderKind::GuardPosition: return "Guard position";
        case OrderKind::ExportGoods: return "Export goods";
        case OrderKind::ArrestEscort: return "Arrest escort";
        case OrderKind::Investigate: return "Investigate";
        case OrderKind::Audit: return "Audit";
        case OrderKind::EvadeTax: return "Evade tax";
        case OrderKind::EmployPolice: return "Employ police";
        case OrderKind::GoStraight: return "Go straight";
        case OrderKind::RunForOffice: return "Run for office";
        case OrderKind::BribeOfficial: return "Bribe official";
        case OrderKind::WithdrawCampaign: return "Withdraw campaign";
        case OrderKind::ResumeCrime: return "Resume crime";
        default: return "Unknown";
    }
}

void OrderSystem::bind(EntityStore& entities, bool preserve) {
    std::vector<Slot> old;
    std::vector<std::int32_t> old_of;
    if (preserve) {
        old = std::move(slots_);
        old_of = std::move(slot_of_);
    } else {
        abductions_.clear();   // escort links don't survive a fresh bind
        feedback_.clear();
        result_log_.clear();   // A fresh scene's log is empty
        next_serial_ = 1;      // 0x650EE0 L868 zeroes word_79D59C (0 skipped)
        seen_rival_log_.clear();
        dead_log_.clear();
        buy_book_.clear();         // A fresh scene's book is empty
        fight_emitters_.clear();   // (transient)
        combat_cues_.clear();
        // A fresh scene starts the person-update alternator and
        // the flee queue as a new OrderSystem has them. Both outlived the
        // scene: the rebuilt world ticked its burning / falling / flee
        // updates on the parity the old session stopped on (an in-session
        // load and a fresh process disagreed), and a flee queued on the old
        // session's last tick named indices of a store that was gone.
        choreo_heavy_ = false;
        flee_requests_.clear();
    }
    slots_.clear();
    const auto& all = entities.all();
    slot_of_.assign(all.size(), -1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        Slot s;
        if (preserve && i < old_of.size() && old_of[i] >= 0) {
            s = std::move(old[static_cast<std::size_t>(old_of[i])]);
            s.leg_active = false;   // movement legs re-issue after the rebind
        } else {
            s.entity_index = static_cast<std::uint32_t>(i);
            s.anchor_col = e.fine_col;
            s.anchor_row = e.fine_row;
        }
        slot_of_[i] = static_cast<std::int32_t>(slots_.size());
        slots_.push_back(std::move(s));
    }
    // Order-report watch: re-anchor the generation shadow so a
    // rebind (fresh load / roster growth) never fires phantom
    // completed/starting reports for orders that were already in flight.
    gen_shadow_.assign(slots_.size(), 0);
    for (std::size_t k = 0; k < slots_.size(); ++k) {
        gen_shadow_[k] = slots_[k].q.generation();
        slots_[k].squad_gen = slots_[k].q.generation();
        slots_[k].stop12_gen = slots_[k].q.generation();  // Round 9
    }
}

void OrderSystem::extend(EntityStore& entities) {
    const auto& all = entities.all();
    const std::size_t from = slot_of_.size();
    if (all.size() <= from) return;
    slot_of_.resize(all.size(), -1);
    gen_shadow_.resize(slots_.size(), 0);
    for (std::size_t i = from; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        Slot s;
        s.entity_index = static_cast<std::uint32_t>(i);
        s.anchor_col = e.fine_col;
        s.anchor_row = e.fine_row;
        s.squad_gen = s.q.generation();   // As bind stamps it
        slot_of_[i] = static_cast<std::int32_t>(slots_.size());
        gen_shadow_.push_back(s.q.generation());
        slots_.push_back(std::move(s));
    }
}

OrderSystem::Slot* OrderSystem::slot_for(std::size_t entity_index) {
    if (entity_index >= slot_of_.size()) return nullptr;
    const std::int32_t i = slot_of_[entity_index];
    return i < 0 ? nullptr : &slots_[static_cast<std::size_t>(i)];
}
const OrderSystem::Slot* OrderSystem::slot_for(std::size_t entity_index) const {
    if (entity_index >= slot_of_.size()) return nullptr;
    const std::int32_t i = slot_of_[entity_index];
    return i < 0 ? nullptr : &slots_[static_cast<std::size_t>(i)];
}

// 0x6D9CA0: the caller checks OTGT+8 & 0x20 for the log and
// the command's nibbles independently of telegram delivery.
// 0x437DC0 then walks the log for a type 0/7 node of the same order and
// merges, else appends; it returns first for a reporter whose gang pointer
// +0x74 is null (the g < 0 test).
// 0x6DE6D0, the reporter's command's handler (0x6D9CA0 runs it after
// the log's 0x437DC0; this = the command, this[248] its gang g):
//  - kinds 0x15 / 0x19 / 0x1B / 0x1C (Raid, Bomb, Smash Up, Torch) with code 1: the order's
//    cell (+16 / +18), type 1..10, takes vt+0xA4(g, 0) (a part forwards to its master,
//    0x6B7C10); codes 0 / 3 / 4 run 0x40631B(g) instead (not a nibble write);
//  - kind 0x12 (Extort): each person of the a5 list that is not a tag-28 man of another gang
//    steps his home cell's (+0x3E / +0x3F, type 1..10) nibble g by one while it is <= 3.
// Extort's person list and keeper home bytes are collected below.
void OrderSystem::gang_report_nibbles(int g, OrderKind kind, std::uint16_t dest_col,
                                      std::uint16_t dest_row, std::uint8_t code,
                                      const std::vector<std::uint32_t>& names_index1,
                                      std::uint32_t target_index1) {
    CityGrid* grid = world_.grid;
    if (!grid || g < 0 || g >= kMaxGangs) return;
    const auto building_master = [&](int col, int row) -> Cell* {
        if (col < 0 || row < 0) return nullptr;
        Cell* c = grid->at_mutable(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!c || c->type < 1 || c->type > 10) return nullptr;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
            Cell* m = grid->at_mutable(c->master_col, c->master_row);
            if (m) c = m;
        }
        return c;
    };
    switch (kind) {
        case OrderKind::Raid:
        case OrderKind::BombBusiness:
        case OrderKind::SmashUpBusiness:
        case OrderKind::TorchBusiness:
            if (dest_col == 0xFFFF) return;
            if (code != kResultCompleted) {
                // 0x6DE6D0 (@0x6DE865): a Failed / Outnumbered / ReporterDead
                // result (codes 0 / 3 / 4) steps the ATTACKER's tier on the exact dest cell
                // (no master redirect; the type test goes through vt+0x20, a part forwards).
                if (code == 0 || code == 3 || code == 4) {
                    Cell* d = grid->at_mutable(dest_col, dest_row);
                    const Cell* t = d;
                    if (d && (d->master_col != 0xFFFF || d->master_row != 0xFFFF))
                        t = grid->at(d->master_col, d->master_row);
                    if (d && t && t->type >= 1 && t->type <= 10) step_gang_tier(*d, g);
                }
                return;
            }
            if (Cell* m = building_master(dest_col, dest_row)) set_gang_nibble(*m, g, 0);
            return;
        case OrderKind::AssaultPerson:
        case OrderKind::KillPerson: {
            // 0x6DE6D0 cases 0x18 / 0x1A (@0x6DE8CB-@0x6DE90C): codes 0 / 3
            // / 4, the report's +0x18 man present, his +0x24 & 0x38000000 clear (alive, not
            // burning, not falling) and of class 0x1C / 0x1D / 0x1F / 0x1A / 0x1B take 0x462C60
            // (thunk 0x403701) for the reporter's gang on his +0xA8. Its only reader is task 28's
            // 0x73B3A0, never planted in retail (AIWEIGHT).
            if (code != 0 && code != 3 && code != 4) return;
            if (!world_.store || target_index1 == 0 ||
                target_index1 > world_.store->all().size())
                return;
            Entity& t = world_.store->all_mutable()[target_index1 - 1];
            if (t.kind != EntityKind::Person || !t.alive || t.burning || t.falling) return;
            const int cls = person_class(t, target_index1, world_.gang_command);
            if (cls != 28 && cls != 29 && cls != 31 && cls != 26 && cls != 27) return;
            person_tier_step(t, g);
            return;
        }
        case OrderKind::ExtortBusiness: {
            if (!world_.store) return;
            const auto& all = world_.store->all();
            for (const std::uint32_t p1 : names_index1) {
                if (p1 == 0 || p1 > all.size()) continue;
                const Entity& p = all[p1 - 1];
                // 0x6DE6D0 L109: a class-28 man of another gang (a class-31 lieutenant is
                // stepped at his home).
                if (p.raw_tag == 28 && p.type_index != 31 && p.gang != g) continue;
                Cell* m = building_master(p.home_col, p.home_row);
                if (m && gang_nibble(*m, g) <= 3) set_gang_nibble(*m, g, gang_nibble(*m, g) + 1);
            }
            return;
        }
        default:
            return;
    }
}

// 0x4C7DE0 and 0x49B700, case 0xF: is the man the order was for on the gang's list of recruits, or, for an
// order without a man, anybody of the class it asked for?
bool OrderSystem::recruit_listed(int gang, std::uint32_t target_index1, std::uint8_t recruit_class) const {
    if (!world_.recruit_lists || !world_.store || gang < 0 || gang >= kMaxGangs) return false;
    const auto& all = world_.store->all();
    for (const std::uint32_t p1 : (*world_.recruit_lists)[static_cast<std::size_t>(gang)])
        if (target_index1 != 0 ? p1 == target_index1
                               : p1 > 0 && p1 <= all.size() && all[p1 - 1].raw_tag == recruit_class)
            return true;
    return false;
}

// B141: 0x49B700 asks at the rollover, for the Recruit orders that ended during the week too: 1 when the list has
// one, else LABEL_139's 0. Whoever was found after the order's end counts.
void OrderSystem::settle_recruit_results(int gang) {
    for (OrderResult& r : result_log_)
        if (r.gang == gang && r.kind == OrderKind::Recruit && (r.code == kResultCompleted || r.code == kResultFailed))
            r.code = recruit_listed(gang, r.target_index1, r.terms.recruit_class) ? kResultCompleted : kResultFailed;
}

// 0x4C7DE0, the living man's half (a dead man's orders are filed when he dies, step_slot). v2, the
// code of an unfinished order, is 7 for an arrested reporter (+0x84 & 0x80), else 2. The orders
// behind the current one take v2 with no list (the L120 loop, all but Return to Base).
// The settled kinds (a Buy, Run or Set Up that stands at its site) are filed by settle_week_buys.
void OrderSystem::file_week_end_results(std::size_t entity_index) {
    const Slot* s = slot_for(entity_index);
    if (!s || !world_.store || entity_index >= world_.store->all().size()) return;
    const Entity& e = world_.store->all()[entity_index];
    if (e.kind != EntityKind::Person || !e.alive || e.gang < 0) return;
    const std::uint8_t v2 = e.arrested ? std::uint8_t{kResultArrested} : std::uint8_t{kResultOutOfTime};
    const auto file = [&](const Order& o, std::uint8_t code, bool list) {
        // A held man and a team walking to a meeting have no Move to file.
        if (internal_move(o, &o == s->q.current() && stop12_hold_of(entity_index))) return;
        // A squad man's copy is his leader's order.
        if ((o.flags & kOrderReport) == 0 || (o.flags & kOrderAutoIssued) != 0) return;
        log_order_result(entity_index, e, o.kind, o.dest_col, o.dest_row, code, {},
                         o.target_index1, &o.area, o.serial, list, order_terms(o));
    };
    if (const Order* o = s->q.current()) {
        // Cases 0x19 / 0x1B / 0x1C: no building left 0; the building down (vt+0xC8, +0x38 & 7) or
        // the job at its last phase 1.
        const auto struck = [&](int state) -> std::uint8_t {
            const Cell* c = world_.grid ? world_.grid->at(o->dest_col, o->dest_row) : nullptr;
            if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                c = world_.grid->at(c->master_col, c->master_row);
            if (!c || c->type < 1 || c->type > 10) return kResultFailed;
            const int now = c->works_state & 7;
            if (state < 0 ? now != 0 : now == state) return kResultCompleted;
            const int last = (o->flags & kOrderAreaSmall) != 0 ? 4 : 3;
            return o->phase() == last ? std::uint8_t{kResultCompleted} : v2;
        };
        switch (o->kind) {
            case OrderKind::GoTo:
            case OrderKind::GuardPosition:
                if ((o->flags & kOrderHandedBack) == 0) file(*o, kResultCompleted, true);
                break;
            case OrderKind::GuardLocation:
                file(*o, (o->flags & kOrderDone) != 0 ? std::uint8_t{kResultCompleted} : v2, true);
                break;
            case OrderKind::Patrol:
            case OrderKind::Ambush: file(*o, kResultCompleted, true); break;
            case OrderKind::CollectProtection:
                file(*o, collect_report_cells(e.gang, o->area).empty()
                             ? std::uint8_t{kResultCompleted}
                             : v2,
                     true);
                break;
            case OrderKind::Recruit:
                file(*o, recruit_listed(e.gang, o->target_index1, o->recruit_class) ? std::uint8_t{kResultCompleted} : v2, true);
                break;
            case OrderKind::ReturnToBase:
            case OrderKind::ExtortBusiness: break;
            case OrderKind::BombBusiness: file(*o, struck(3), true); break;
            case OrderKind::SmashUpBusiness: file(*o, struck(-1), true); break;
            case OrderKind::TorchBusiness: file(*o, struck(2), true); break;
            default: file(*o, v2, true); break;
        }
    }
    for (const Order& p : s->q.pending())
        if (p.kind != OrderKind::ReturnToBase) file(p, v2, false);
}

// The Extort report's list (0x4D0F90 0x49AE90: x outer, y
// inner over the order's area bitmap, type 3 / 9 cells, the cell's occupier) and 0x6DE6D0's
// case 0x12 step at the rollover.
//  - a keeper (class 15) whose shop's racket owner is not the reporter's command is listed
//Once per shop (0x45F970 is a unique append); its home is its shop's master
//    (0x525710 case 0xF), so the master's nibble steps;
//  - a class 26..31 man of the reporter's gang is not listed (0x712D30); a class-28
//    man of another gang is listed but 0x6DE6D0 skips it (L109), a class-31 one steps his home;
//  - (lane simrest): a class-30 host of another gang (a cell its command hosts,
//    no stationed man) is listed like any occupier outside the reporter's 26..31 (0x712D30),
//    once (0x45F970), and 0x6DE6D0 steps HIS home cell (+0x3E / +0x3F). The command's home has
//    no writer in 0x525710's case 0x1E; its ctor 0x6CBE10 zeroes the dword +0x3C
//    (L130 `this[15] = 0`, the bytes +0x3E / +0x3F included), and the only writers after it
//    are the ones that write any order man's home (the Run 0x4CC360 @0x4CC40E / @0x4CC43F,
//    the Buy's install). The recode's boss (the command, person_class 30) is
//    spawned with home (0, 0) and takes the same Run / Buy writes, so his home_col / home_row
//    are retail's bytes: a (0, 0) home is an edge cell outside types 1..10 and steps nothing.
void OrderSystem::report_extort_area_nibbles(std::size_t reporter_index, const Order& o) {
    if (!world_.store || !world_.grid || o.kind != OrderKind::ExtortBusiness ||
        o.area.empty() || (o.flags & kOrderReport) == 0) return;
    const auto& all = world_.store->all();
    if (reporter_index >= all.size()) return;
    log_order_result(reporter_index, all[reporter_index], o.kind, o.dest_col, o.dest_row,
                     kResultCompleted, {}, o.target_index1, &o.area, o.serial, true, order_terms(o));
}

void OrderSystem::log_order_result(std::size_t reporter_index,
                                   const Entity& reporter, OrderKind kind,
                                   std::uint16_t dest_col,
                                   std::uint16_t dest_row, std::uint8_t code,
                                   const std::vector<std::uint32_t>& supplied_names,
                                   std::uint32_t target_index1,
                                   const OrderArea* area, std::uint16_t serial, bool list,
                                   const OrderTerms& terms) {
    const int g = reporter.gang;
    if (g < 0 || g >= kMaxGangs) return;
    const auto rep1 = static_cast<std::uint32_t>(reporter_index) + 1;
    static const OrderArea kNoArea;
    const OrderArea& oa = area ? *area : kNoArea;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> cells;
    std::vector<std::uint8_t> late;
    std::vector<std::uint32_t> names_index1 = supplied_names;
    // 0x4C7DE0 -> 0x4D0F90 L60,79-82,97-134. A living
    // reporter's empty list completes, a refusal overrides all late entries.
    // Save the home bytes in list order for 0x439E30, even for a
    // command or runner who moves before the player presses Retry.
    const bool sweep = list && kind == OrderKind::ExtortBusiness && code != kResultReporterDead &&
                       supplied_names.empty() && !oa.empty() && world_.grid && world_.store;
    if (sweep) {
        const auto& all = world_.store->all();
        auto* grid = world_.grid;
        code = kResultCompleted;
        for (int x = 0; x < oa.w; ++x) {
            for (int y = 0; y < oa.h; ++y) {
                if (!oa.test(x, y)) continue;
                Cell* c = grid->at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                    c = grid->at_mutable(c->master_col, c->master_row);
                if (!c || (c->type != 3 && c->type != 9)) continue;
                std::uint32_t id = c->runner_entity;
                if (!id && c->runner_gang >= 0 && c->runner_gang < kMaxGangs && world_.gang_command)
                    id = (*world_.gang_command)[static_cast<std::size_t>(c->runner_gang)];
                if (id) {
                    if (id > all.size()) continue;
                    const Entity& man = all[id - 1];
                    if (man.raw_tag >= 26 && man.raw_tag <= 31 && man.gang == g) continue;
                    if (std::find(names_index1.begin(), names_index1.end(), id) != names_index1.end())
                        continue;
                    cells.emplace_back(man.home_col, man.home_row);
                    late.push_back(0);
                } else {
                    if (c->runner_gang >= 0 || !c->occupied || c->racket_gang == g) continue;
                    const std::pair<std::uint16_t, std::uint16_t> home{c->fine_col, c->fine_row};
                    bool seen = false;
                    for (std::size_t k = 0; k < cells.size(); ++k)
                        if (!names_index1[k] && cells[k] == home) { seen = true; break; }
                    if (seen) continue;
                    cells.push_back(home);
                    late.push_back((c->order_flags & 6) == 0 ? 1 : 0);
                    if (gang_nibble(*c, g) <= 3) set_gang_nibble(*c, g, gang_nibble(*c, g) + 1);
                }
                names_index1.push_back(id);   // zero denotes the keeper at cells[k]
                if (!late.back()) code = kResultRefused;
                else if (code == kResultCompleted) code = kResultOutOfTime;
            }
        }
    }
    gang_report_nibbles(g, kind, dest_col, dest_row, code, names_index1, target_index1);
    // 0x4C7DE0 case 7 -> 0x4CDDA0: dead reporters file no shops.
    if (list && kind == OrderKind::CollectProtection && code != kResultReporterDead)
        cells = collect_report_cells(g, oa);
    // 0x4C7DE0 case 0x13 0x49B700 case 0x13: a
    // living reporter's Intimidate with no target (+0x18 == 0) reports through 0x4D2060 alone,
    // whatever the end (the 2 / 7 / 1 the generic arms pass is not used); the dead reporter's
    // code 4 is filed before the switch.
    if (list && kind == OrderKind::IntimidatePerson && target_index1 == 0 &&
        code != kResultReporterDead && !oa.empty())
        code = intimidate_report_cells(oa, cells, late);
    // 0x4D2060 0x4D0F90 write a shared keeper bit.
    // 0x439B30 consults it live, even for an earlier report.
    // Update before the serial merge (which may discard a duplicate).
    for (std::size_t k = 0; k < late.size() && k < cells.size(); ++k) {
        if (k < names_index1.size() && names_index1[k]) continue;
        for (OrderResult& older : result_log_) {
            if (older.kind != OrderKind::IntimidatePerson &&
                older.kind != OrderKind::ExtortBusiness) continue;
            for (std::size_t j = 0; j < older.list_cells.size(); ++j) {
                if (older.list_cells[j] != cells[k] ||
                    (j < older.names_index1.size() && older.names_index1[j])) continue;
                older.list_late.resize(older.list_cells.size(), 0);
                older.list_late[j] = late[k];
            }
        }
    }
    // (lane choices): 0x437DC0 looks the report up by the order's serial
    // alone (@0x437E3A-@0x437E5A: node type 0 / 7 - every order node - and the node copy's word
    // +0 equal to the order's): the reporter, kind and cell are not part of the key. A found
    // node takes the report only when its copy's area width (+0x24, 0x412620 = this[1]) is
    // set and equal to the order's (@0x437EB0-@0x437EED): the code merge, the
    // person list union, the area OR (0x4030E9 on +0x24, L426). Otherwise (a cell / person
    // order, or the widths differ) the report is dropped (loc_43827D frees the scratch copy
    // and returns): the first report of an order stands. An unstamped order (serial 0, no
    // retail counterpart) keeps its own node.
    for (OrderResult& r : result_log_) {
        if (serial == 0 || r.serial != serial) continue;
        if (r.area.w == 0 || r.area.w != oa.w) return;   // loc_43827D: dropped
        r.code = merge_order_result_code(r.code, code);
        if (r.area.h == oa.h && r.area.bits.size() == oa.bits.size())
            for (std::size_t b = 0; b < oa.bits.size(); ++b)   // 0x4030E9: the area OR
                r.area.bits[b] = static_cast<std::uint8_t>(r.area.bits[b] | oa.bits[b]);
        if (sweep) {
            // 0x437DC0: union by person (a keeper by his shop).
            for (std::size_t k = 0; k < cells.size(); ++k) {
                bool seen = false;
                for (std::size_t j = 0; j < r.names_index1.size(); ++j)
                    if (r.names_index1[j] == names_index1[k] &&
                        (names_index1[k] || (j < r.list_cells.size() && cells[k] == r.list_cells[j]))) {
                        seen = true;
                        break;
                    }
                if (seen) continue;
                r.names_index1.push_back(names_index1[k]);
                r.list_cells.push_back(cells[k]);
                r.list_late.push_back(late[k]);
            }
            return;
        }
        for (const std::uint32_t p : names_index1)   // the a5 list union
            if (std::find(r.names_index1.begin(), r.names_index1.end(), p) ==
                r.names_index1.end())
                r.names_index1.push_back(p);
        for (std::size_t k = 0; k < cells.size(); ++k)   // 0x437DC0: unique append
            if (std::find(r.list_cells.begin(), r.list_cells.end(), cells[k]) ==
                r.list_cells.end()) {
                if (!late.empty()) r.list_late.resize(r.list_cells.size(), 0);
                r.list_cells.push_back(cells[k]);
                if (!late.empty()) r.list_late.push_back(k < late.size() ? late[k] : 0);
            }
        return;
    }
    if (result_log_.size() >= 4096) return;   // bounded (a week's reports)
    OrderResult r;
    r.reporter_index1 = rep1;
    r.gang = static_cast<std::int8_t>(g);
    r.kind = kind;
    r.code = code;
    r.dest_col = dest_col;
    r.dest_row = dest_row;
    r.names_index1 = names_index1;
    r.target_index1 = target_index1;
    r.area = oa;
    r.list_cells = std::move(cells);
    r.list_late = std::move(late);
    r.serial = serial;
    r.terms = terms;
    result_log_.push_back(std::move(r));
}

// 0x4A6C60, the prisoner record's ctor (0x4D45B0 @0x4D578C / @0x4D5A1D, tags
// 26 / 27 and 28 / 31 only). What he could tell is drawn now, from his +0x9D: age >> 3
// persons off his gang's roster (0x6D93B0) and age >> 4 of its buildings (+0x1DC), each from
// those the captor's gang doesn't know yet, without repeats. 0x4A7A10 reveals these and
// nothing else. Retail's draws are rand 0x269 / 0x26A: here a private LCG, the street look's
// no-draw doctrine, so a kidnap can't shift the main stream.
void OrderSystem::draw_prisoner_told(Abduction& ab, EntityStore& entities, bool crew_record) {
    ab.told_persons.clear();
    ab.told_cells.clear();
    const auto& all = entities.all();
    if (ab.captor_index1 == 0 || ab.captor_index1 > all.size() || ab.captive_index1 == 0 ||
        ab.captive_index1 > all.size())
        return;
    const Entity& captor = all[ab.captor_index1 - 1];
    const Entity& captive = all[ab.captive_index1 - 1];
    const int bg = captor.gang, vg = captive.gang;
    if (bg < 0 || bg >= kMaxGangs || vg < 0 || vg >= kMaxGangs || bg == vg) return;
    // The jumptable @0x4D5785 takes cases 28 and 31 to the record
    // (0x4D5A1B); class 30, the boss (raw_tag 31 here), is a default case (0x4D59FD).
    // Round 5: the gate is the victim's class (the jumptable); a crew record is made
    // for each man of a 28 / 31 victim by the same ctor, so it draws whatever the man's class.
    if (!crew_record) {
        if (captive.raw_tag != 26 && captive.raw_tag != 27 && captive.raw_tag != 28 &&
            captive.raw_tag != 31)
            return;
        if (is_gang_command(captive, ab.captive_index1, world_.gang_command)) return;
    }
    const std::uint32_t week = world_.week ? *world_.week : 0;
    const int age = captive.age_weeks(week);
    const auto bbit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(bg));
    std::uint32_t seed = captor.id * 2654435761u ^ captive.id * 16777619u ^ (week + 0x269u);
    Msvc1998Rng draw(seed ? seed : 1u);

    std::vector<std::uint32_t> people;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == vg &&
            !(all[i].identity_known_mask & bbit))
            people.push_back(static_cast<std::uint32_t>(i) + 1);
    for (int k = 0; k < (age >> 3) && !people.empty(); ++k) {
        const std::size_t at = draw.below(static_cast<std::uint32_t>(people.size()));
        ab.told_persons.push_back(people[at]);
        people.erase(people.begin() + static_cast<std::ptrdiff_t>(at));
    }
    if (!world_.grid) return;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> sites;
    for (const Cell& c : world_.grid->cells()) {
        if (c.type < 1 || c.type > 10) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const bool theirs = c.racket_gang == vg || c.runner_gang == vg ||
                            (c.premises && c.premises->owner_gang == vg);
        if (theirs && !(c.known_mask & bbit)) sites.emplace_back(c.fine_col, c.fine_row);
    }
    for (int k = 0; k < (age >> 4) && !sites.empty(); ++k) {
        const std::size_t at = draw.below(static_cast<std::uint32_t>(sites.size()));
        ab.told_cells.push_back(sites[at]);
        sites.erase(sites.begin() + static_cast<std::ptrdiff_t>(at));
    }
}

// The fight emitter 0x672540 (count = a2; thresh = 8 * (rand
// 0x181 & 3) + 8; the world point from the a3 cell + sub bytes).
void OrderSystem::add_fight_emitter(int count, std::uint16_t col,
                                    std::uint16_t row, std::int8_t sub_x,
                                    std::int8_t sub_y) {
    if (fight_emitters_.size() >= 64) return;   // bounded (transient)
    FightEmitter f;
    f.count = count;
    f.thresh = 8 * static_cast<int>(emitter_rng_.next_u32() & 3u) + 8;
    f.col = col;
    f.row = row;
    f.sub_x = sub_x;
    f.sub_y = sub_y;
    fight_emitters_.push_back(f);
}

// SmokeEmitter_Tick 0x6725A0 once per city tick (the +0x184 list
// slot, 0x40622B): phase 0 voices cat 3 every 8th tick until the tick
// passes thresh, then phase 1 (thresh 8) voices a gunshot every 8th tick —
// cat 4 when rand 0x182 has bit 0, else cat 5 — counting `count` down
// (0 = done, unlinked); passing thresh returns to phase 0 with thresh
// 8 * (rand 0x183 & 3) + 8. Deleted records leave the list (slot 3).
void OrderSystem::step_fight_emitters() {
    const auto cue = [&](const FightEmitter& f, std::uint8_t cat) {
        if (combat_cues_.size() >= 256) return;
        CombatSoundCue c;
        c.category = cat;
        c.col = f.col;
        c.row = f.row;
        c.sub_x = f.sub_x;
        c.sub_y = f.sub_y;
        combat_cues_.push_back(c);
    };
    for (FightEmitter& f : fight_emitters_) {
        if (f.done) continue;
        if (f.phase == 0) {
            const int t = f.tick;
            if ((t & 7) == 0) cue(f, 3);
            if (f.thresh < t) {
                f.phase = 1;
                f.thresh = 8;
                f.tick = 1;   // this[3] = 0, then the early-return ++
                continue;
            }
        } else if (f.phase == 1) {
            const int t = f.tick;
            if ((t & 7) == 0) {
                cue(f, (emitter_rng_.next_u32() & 1u) != 0 ? 4 : 5);
                if (--f.count <= 0) f.done = true;
            }
            if (f.thresh < t) {
                f.phase = 0;
                f.tick = 0;
                f.thresh = 8 * static_cast<int>(emitter_rng_.next_u32() & 3u) + 8;
            }
        }
        ++f.tick;
    }
    fight_emitters_.erase(
        std::remove_if(fight_emitters_.begin(), fight_emitters_.end(),
                       [](const FightEmitter& f) { return f.done; }),
        fight_emitters_.end());
}

// 0x568380, called by the normal completion path at 0x4C5E45. Some
// orders never get a completion telegram, even with Priority selected.
bool Order::priority_complete() const {
    if (!priority_notice() || team_trip(*this)) return false;
    const bool targeted = target_index1 != 0 || target_id != 0 || target_place != kTargetEntity;
    const auto p = phase();
    switch (kind) {
        case OrderKind::GoTo:
        case OrderKind::GuardLocation:
        case OrderKind::RunBusiness:
        case OrderKind::SetUpBusiness:
        case OrderKind::BribeOfficial: return p >= 2;
        case OrderKind::DeliverMoney:
        case OrderKind::ExportGoods:
        case OrderKind::Audit: return p >= 3;
        case OrderKind::BuyPremises:
        case OrderKind::CollectProtection:
        case OrderKind::Explore:
        case OrderKind::BribePerson:
        case OrderKind::ExtortBusiness:
        case OrderKind::Raid: return p >= 4;
        case OrderKind::Recruit: return p >= (targeted ? 2 : 5);
        case OrderKind::IntimidatePerson: return p >= (targeted ? 4 : 3);
        case OrderKind::Kidnap: return targeted && p >= 7;
        case OrderKind::AssaultPerson: return targeted && p >= (target_place == kTargetKeeper ? 4 : 5);
        case OrderKind::KillPerson: return targeted && p >= 2;
        case OrderKind::BombBusiness:
        case OrderKind::SmashUpBusiness:
        case OrderKind::TorchBusiness: return p >= ((flags & kOrderAreaSmall) ? 4 : 3);
        default: return false;
    }
}

void OrderSystem::assign(std::size_t entity_index, const Order& o_in) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    // (Person_CommandToOrder 0x4C8BB0, the one compiler every order
    // passes): bomb / smash-up / torch aimed at a block-CENTRE cell (dest % 5
    // == 2 on both axes — the illegal-premises site) carry the small-area
    // bit2 on top of the job card's own (@0x4C94AF / 0x4C959E / 0x4C9635).
    // Bit2 picks the walk-in-and-plant machine (the block-centre
    // site cannot be thrown at from the street) and the 0x4DE430 walk
    // radius 2.
    Order o = o_in;
    // Issue 16. The original arrival test reads the selected tile's own
    // door. Keep that test and its draws intact. With fixes enabled, route
    // a purchase from a doorless corner to the same shop's working front.
    if (fix_original_bugs_ && o.kind == OrderKind::BuyPremises && world_.grid &&
        world_.civilians && world_.boarding_movement) {
        const Cell* part = world_.grid->at(o.dest_col, o.dest_row);
        if (part && part->master_col != 0xFFFF && part->master_row != 0xFFFF) {
            const Cell* master = world_.grid->at(part->master_col, part->master_row);
            const auto door = [&](const Cell& c) {
                return world_.civilians->own_door(c.fine_col, c.fine_row, *world_.boarding_movement);
            };
            if (master && (master->type == 3 || master->type == 9) && !door(*part) && door(*master)) {
                o.dest_col = master->fine_col;
                o.dest_row = master->fine_row;
            }
        }
    }
    stamp_serial(o);   // 0x566900's serial; a copy arrives with its own
    o.timer = hand_timer(o.kind);   // 0x4C8BB0: the record's +8 (crime.txt row +0 of the kind)
    if ((o.kind == OrderKind::BombBusiness ||
         o.kind == OrderKind::SmashUpBusiness ||
         o.kind == OrderKind::TorchBusiness) &&
        o.dest_col != 0xFFFF && o.dest_col % 5 == 2 && o.dest_row % 5 == 2)
        o.flags |= kOrderAreaSmall;
    // An order without a picked area records its destination
    // point (the 0x5B8DC0 one-cell / one-block record).
    seed_area(o);
    s->q.assign(o);
}

void OrderSystem::reset_slot(Slot& s) {
    s.q.clear();
    // The head Stop 0x49C1A0 pushes (0x565C30(0, n), Slot::lead_stop) sits on the order's goal
    // list: emptying the queue frees the order with its goals (0x4C8940 / 0x5631B0, as set_order
    // drops it for 0x4C8A70), so the Stop goes too. Was: kept, holding the next order assigned
    // for the rest of the meeting's count (the merge-136 red s39_g3_men_leave_the_hq_by_its_door).
    s.lead_stop = 0;
    s.leg_active = false;
    s.chase_col = 0xFFFF;
    s.chase_row = 0xFFFF;
    s.wait_ticks = 0;
    s.hold_ticks = 0;
    s.served_mask = 0;
    s.scan_count = 0;
    s.holster_complete = false;   // SHOOT-ANIM: the pin goes at the next tick
    s.squad_short_parked = false;
    s.stop12 = false;   // goal 12 lives on the order's goal stack (round 9)
    s.stop12_hold = false;
    s.stop12_crew = false;
    s.stop12_count = 0;
    s.stop12_target1 = 0;
    s.gate_state = 0;   // The gather state lives on the order (its goals)
    s.copy_walk = false;
    s.copy_target1 = 0;
    s.gather_stop = false;
    // The arrest machine's stage byte goes too — a cleared
    // escort (phase 1) used to leave the NEXT ArrestEscort starting at
    // the drag stage with a never-cuffed target. Its cuffed captive is
    // released by the escort-link upkeep at the next tick.
    s.phase = 0;
    // A cancelled kidnap releases its captive (escort-controller drop):
    // the entry stays on the list and the next update() upkeep — which
    // holds the entity/movement handles — sees the captor no longer
    // runs a Kidnap order and frees the un-held captive. REGISTERED
    // custody (Abduction::held) survives order churn: the
    // retail order is already complete at that point.
}

// (lane DSP1): retail keeps a team's booked records in the team's row table
// (+0x248), not on the man: 0x4C8BB0 hands a row man one record at a time, and when a squad's
// record ends (0x4C5D70: every member +0xB8 |= 2, the record handed back by 0x495770 -> the
// team's +0x179 -> 0x496310) each row's next record goes to its own man. The recode keeps a
// man's booked records on his own queue, so a squad copy must sit over them and leave them
// standing when it goes.
void OrderSystem::drop_squad_copy(Slot& s) {
    if (s.q.has_current() && (s.q.current()->flags & kOrderAutoIssued) != 0) {
        s.q.complete_current();
    }
    s.leg_active = false;
    s.chase_col = 0xFFFF;
    s.chase_row = 0xFFFF;
    s.wait_ticks = 0;
    s.hold_ticks = 0;
    s.served_mask = 0;
    s.scan_count = 0;
    s.holster_complete = false;
    s.phase = 0;
    s.copy_walk = false;   // The copied walk goes with the copy
    s.copy_target1 = 0;
}

// The squad links of one man, both ways. As a member he leaves his
// leader's list; as a leader his men are freed, and each loses the copy of
// the leader's order he was running (run_squad_member's leave arm: "a cloned
// order is dropped"). A man the player has re-tasked keeps his own order.
void OrderSystem::dissolve_squad_links(std::size_t entity_index,
                                       EntityStore& entities) {
    auto& all = entities.all_mutable();
    if (entity_index >= all.size()) return;
    const auto me1 = static_cast<std::uint32_t>(entity_index) + 1;
    Entity& e = all[entity_index];
    if (e.squad_leader1 != 0) {
        if (e.squad_leader1 <= all.size()) {
            auto& list = all[e.squad_leader1 - 1].squad;
            list.erase(std::remove(list.begin(), list.end(), me1), list.end());
        }
        e.squad_leader1 = 0;
    }
    if (e.squad.empty()) return;
    const std::vector<std::uint32_t> men = std::move(e.squad);
    e.squad.clear();
    e.squad_released = false;
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size()) continue;
        Entity& m = all[m1 - 1];
        if (m.squad_leader1 != me1) continue;
        m.squad_leader1 = 0;
        Slot* ms = slot_for(m1 - 1);
        if (ms && ms->q.has_current() &&
            (ms->q.current()->flags & kOrderAutoIssued) != 0)
            drop_squad_copy(*ms);   // His own booked orders stay
    }
}

void OrderSystem::clear(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    reset_slot(*s);
    // The man is out of his squad now, not at his next tick. The
    // links were dissolved only from the member's own tick, and a man with
    // no order gets none: after the weekly recall (World clears every
    // drafted man's queue) or a Stop on the whole crew they stood for good.
    // The muster passed such men over, form_squad refused them, and the
    // leader's next crew order cloned itself over whatever his old members
    // had been given since.
    if (EntityStore* store = live_store()) dissolve_squad_links(entity_index, *store);
}

// 0x7450F0: the promoted man's own record goes away,
// then the old head's +54 is copied and 0x569660 replaces
// the pending list. No promotion of a pending order into a null +54.
void OrderSystem::inherit_police_orders(std::size_t fallen, std::size_t heir) {
    Slot* old = slot_for(fallen);
    if (!old || heir == fallen) return;
    if (Slot* next = slot_for(heir)) {
        reset_slot(*next);
        if (old->q.current()) next->q.assign(*old->q.current());
        next->q.pending_mutable() = old->q.pending();
        // A guard post names its own head. The patrol leader uses zero,
        // while the parked copies name him. Also repair suspended duties.
        const auto heir1 = static_cast<std::uint32_t>(heir + 1);
        const auto relink = [&](Order& duty) {
            if (duty.target_index1 != fallen + 1) return;
            const bool post = duty.kind == OrderKind::Stand && duty.money <= 0 &&
                              !(duty.flags & (kOrderStop12Stand | kOrderSquadCopy));
            if (duty.kind == OrderKind::Patrol || post || duty.kind == OrderKind::GuardPosition ||
                duty.kind == OrderKind::GuardLocation) {
                duty.target_index1 = heir1;
                post_men_built_ = false;
            }
        };
        const auto repair = [&](Slot& officer) {
            if (Order* cur = officer.q.current_mutable()) relink(*cur);
            for (auto& queued : officer.q.pending_mutable()) relink(queued);
        };
        repair(*next);
        if (world_.police_squads) {
            if (const auto* squad = world_.police_squads->find(heir1))
                for (const auto member : squad->members)
                    if (member) {
                        if (Slot* follower = slot_for(member - 1)) repair(*follower);
                    }
        }
    }
    reset_slot(*old);
}

void OrderSystem::delete_current(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    s->q.delete_current();
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->holster_complete = false;
    s->phase = 0;
}

// Lane squads: 0x568F20 under a new current order (order_system.h). 0x74A360 / 0x5871C0 read
// in full (SQUADS): every arm ends in 0x404A5C, which deletes the order's
// goal list (+0x5C, +0x58 count) and links it in front of the queue head (this[1]); nothing is
// deleted. World::police_squad_take pushes the 0x20 phase-3 captive Stop first.
void OrderSystem::suspend_install(std::size_t entity_index, const Order& o_in,
                                  SuspendRule rule) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    Order o = o_in;
    stamp_serial(o);
    if (Order* c = s->q.current_mutable(); c && (c->flags & kOrderSquadCopy) != 0) {
        s->q.delete_current();   // 0x747F90: the copy is written over his +0x54 record
    } else if (c) {
        // Lane squads r7: every arm ends in 0x404A5C = 0x568F20, which deletes the order's goal
        // list (+0x5C): the squad goals the order holds go with it.
        c->flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals);
        const unsigned k = static_cast<unsigned>(c->kind);
        const unsigned ph = c->phase();
        const bool squad = rule == SuspendRule::Squad, detail = rule == SuspendRule::Detail;
        if (rule == SuspendRule::PhaseClear) {
            c->set_phase(0);
        } else if (squad || detail) {
            switch (k) {
                case 0x00: case 0x03: case 0x0C: case 0x0E: case 0x10: case 0x15: case 0x1A:
                case 0x1D: case 0x22: case 0x23:
                    c->set_phase(0);
                    break;
                case 0x01:
                    if (squad) c->flags &= ~static_cast<std::uint32_t>(kOrderDone);
                    c->set_phase(0);
                    break;
                case 0x1E:
                    if (squad) {
                        c->flags &= ~static_cast<std::uint32_t>(kOrderDone);
                        c->set_phase(0);
                    }
                    break;
                case 0x20:
                    if (ph != 0 && ph != 2) c->set_phase(0);
                    break;
                case 0x21:
                    if (ph == 3) c->set_phase(2);
                    else if (ph != 0 && ph != 2) c->set_phase(0);
                    break;
                default:
                    break;
            }
        }
    }
    s->q.preempt(o);   // the old current (if any) to the front of the queue
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->holster_complete = false;
    s->phase = 0;
}

void OrderSystem::police_shoot_target(std::size_t index, std::uint32_t target1, bool shift,
                                       MovementSystem& movement, EntityStore& entities) {
    Slot* s = slot_for(index);
    if (!s || index >= entities.size()) return;
    Order* c = s->q.current_mutable();
    if (!c || (c->flags & kOrderPoliceShoot) == 0) return;
    Entity& e = entities.all_mutable()[index];
    shoot_goal_target(*s, *c, target1, entities);
    if (!target1) {
        // 0x516A70 0x425A90: draw/aim/fire
        // put the weapon away. Approach and run pop at once.
        if (goal_phase(*s) == 5 || shoot_holster_begin(*s, e, movement)) return;
        shoot_pin(*s, movement, false);
        drop_current(index);
        movement.cancel_goto(index);
    } else if (shift) {
        // 0x516A70 and: after vt+44 fails or a null
        // pick succeeds, 3/4 -> 2, 5 -> 1. A re-found man does not shift.
        s->holster_complete = false;
        shoot_new_target_phase(*s, e, movement);
    }
}

// Lane squads r8: 0x516A70 on a police man whose order (his squad's copy) has no goal
// left: Stop(1, 0) and the order's kind := 4. The recode's kind 4 is the Stand order; it stays
// a squad copy (World::police_squad_copies keeps it while the squad's Kill is on).
void OrderSystem::park_squad_copy(Slot& s) {
    Order* c = s.q.current_mutable();
    if (!c) return;
    Order st;
    st.kind = OrderKind::Stand;
    st.flags = kOrderAutoIssued | kOrderSquadCopy | (c->flags & kOrderFbiDetail);
    st.target_index1 = c->target_index1;
    st.serial = c->serial;
    *c = st;
    s.leg_active = false;
    s.chase_col = 0xFFFF;
    s.chase_row = 0xFFFF;
    s.wait_ticks = 0;
    s.hold_ticks = 0;
    s.phase = 0;
}

void OrderSystem::drop_police_squad_copy(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s || !s->q.has_current() || (s->q.current()->flags & kOrderSquadCopy) == 0) return;
    drop_squad_copy(*s);
}

void OrderSystem::push_lead_stop(std::size_t entity_index, std::uint16_t ticks, bool meeting) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    if (!s->q.has_current()) {
        Order o;
        o.kind = OrderKind::Stand;   // 0x49C1A0 @0x49C246 / @0x49C2FA / @0x49C3DC / @0x49C476: type byte +0x10 := 4
        o.flags = kOrderAutoIssued;
        assign(entity_index, o);
    }
    // Slot zero still pops the meeting Stop on the first person update,
    // then dismisses the Stand underneath it before resuming the booked order.
    if (meeting && !ticks) {
        if (s->q.current()->kind != OrderKind::Stand) {
            Order idle;
            idle.kind = OrderKind::Stand;
            idle.flags = kOrderAutoIssued;
            idle.money = 1;
            s->q.preempt(idle);
        }
        ticks = 1;
    }
    s->lead_stop = ticks;
}

void OrderSystem::command_hold(std::size_t entity_index, std::uint16_t ticks) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    if (Order* c = s->q.current_mutable()) {
        c->kind = OrderKind::GoTo;   // +0x10 := 0
        c->set_phase(0);
    }
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->phase = 0;
    push_lead_stop(entity_index, ticks);   // the caller cancels his walk
}

void OrderSystem::meeting_walk_4C3DD0(std::size_t entity_index, bool leader, int col, int row,
                                      int sub_x, int sub_y, MovementSystem& movement) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    // The goal list is rebuilt: the walk (and a man's Stop) replace whatever goals his order had
    // (0x5631B0 on the man's order, @0x4C4EAF; the leader's order is new), and vt+0x80 re-plans
    // his step (@0x4C4EFC / @0x4C4F58).
    movement.cancel_goto(entity_index);
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->holster_complete = false;
    s->lead_stop = 0;
    s->phase = 0;
    const auto place = [&](Order& o) {   // 0x404656 -> 0x60BAB0's Pos6 into +0x14
        o.dest_col = static_cast<std::uint16_t>(col);
        o.dest_row = static_cast<std::uint16_t>(row);
        o.dest_sub_x = static_cast<std::int8_t>(sub_x);
        o.dest_sub_y = static_cast<std::int8_t>(sub_y);
        o.door_col = 0xFFFF;   // the recode's 0x607530 cache of the old place
        o.door_row = 0xFFFF;
        o.kind = OrderKind::GoTo;   // +0x10 := 0 (@0x4C4DF9 / @0x4C4EE4)
    };
    if (leader) {
        // @0x4C4DC6-@0x4C4E37: `+0x54 := new 0x70` over whatever he holds (case 1 runs with none).
        Order o;
        place(o);
        o.flags = kOrderReport | kOrderCopy80 | kOrderPlanned | kOrderMeetWalk;
        s->q.delete_current();
        assign(entity_index, o);
        return;
    }
    if (Order* c = s->q.current_mutable()) {
        // @0x4C4EAA-@0x4C4EF2: his own order, in place.
        place(*c);
        c->flags = static_cast<std::uint32_t>((c->flags & ~kOrderSquadGoals) | kOrderPlanned |
                                              kOrderMeetStop | kOrderMeetWalk);
        return;
    }
    // @0x4C4E7B-@0x4C4EA8: a new 0x70 at +0x54 (a fresh record's +0x0C is 0, then |= 0x10).
    // kOrderAutoIssued is the recode's no-report mark (the exec-begin Msg_OrderStarting never
    // runs on it: the exec waits under the goals).
    Order o;
    place(o);
    o.flags = kOrderAutoIssued | kOrderPlanned | kOrderMeetStop | kOrderMeetWalk;
    assign(entity_index, o);
}

void OrderSystem::meeting_stand_4C3DD0(std::size_t entity_index,
                                       const std::vector<std::uint32_t>& men1,
                                       MovementSystem& movement, IRng& rng) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    const auto fresh_scratch = [&](Slot& t) {
        t.leg_active = false;
        t.chase_col = 0xFFFF;
        t.chase_row = 0xFFFF;
        t.wait_ticks = 0;
        t.hold_ticks = 0;
        t.served_mask = 0;
        t.scan_count = 0;
        t.holster_complete = false;
        t.lead_stop = 0;
        t.phase = 0;
    };
    // @0x4C4F8F-@0x4C4FC7 / @0x4C4FF2-@0x4C502A: kind 4 over Stop(1, 0). A fresh record's +0x0C
    // is 0: kOrderAutoIssued is the recode's no-report mark (as meeting_walk_4C3DD0's).
    Order st;
    st.kind = OrderKind::Stand;
    st.flags = kOrderAutoIssued | kOrderMeetStop;
    movement.cancel_goto(entity_index);
    fresh_scratch(*s);
    s->q.delete_current();   // case 2 / 3 run with none
    assign(entity_index, st);
    const Order* mine = s->q.current();
    if (!mine) return;
    const Order copy = *mine;   // 0x568CF0 copies the record (its serial too) and its goals
    // vt+0xC8 = 0x4D7B90 (@0x4C4FD0 / @0x4C5033): over each man's +0x54, in place (@0x4D7BD2).
    for (const std::uint32_t m1 : men1) {
        if (m1 == 0 || m1 - 1 == entity_index) continue;
        Slot* ms = slot_for(m1 - 1);
        if (!ms) continue;
        // 0x4C4FD0 -> 0x4D7B90 replaces the man's held goals with the Stop.
        if (EntityStore* store = live_store(); store && world_.driving)
            world_.driving->end_ride(*store, m1 - 1, movement);
        movement.cancel_goto(m1 - 1);
        fresh_scratch(*ms);
        if (Order* c = ms->q.current_mutable()) {
            *c = copy;
        } else {
            ms->q.assign(copy);
        }
        (void)rng.next_u32();   // his vt+0x80 (0x6F65C0 -> 0x5D7110 L86): rand(0x296)
    }
    (void)rng.next_u32();   // the arrival's vt+0x80 (@0x4C4FDA / @0x4C503D), after vt+0xC8
}

void OrderSystem::meeting_exit_4C3DD0(std::size_t entity_index, const Entity& man,
                                      MovementSystem& movement) {
    Slot* s = slot_for(entity_index);
    if (!s || !s->q.has_current()) return;
    // @0x4C3F19-@0x4C3F63: each +0x88 record off the list, |= 0x40, onto +0x140 (0x568FE0).
    // The recode keeps no +0x140 list; the records go. r17 (closed): retail's
    // +0x140 has no runner (only ctor / dtor / save / load / class re-make copy / clear touch
    // it), so storing them there and dropping them here are the same.
    s->q.pending_mutable().clear();
    // @0x4C3F65-: the current record re-made in place: goals freed (0x5631B0), kind byte 16, the
    // place 0x6E1350 (the gang's base spot for him); its other bits stay.
    Order* c = s->q.current_mutable();
    int col = man.fine_col, row = man.fine_row;
    (void)gang_base_of(man, col, row, c);
    c->kind = OrderKind::ReturnToBase;
    c->dest_col = static_cast<std::uint16_t>(col);
    c->dest_row = static_cast<std::uint16_t>(row);
    c->door_col = 0xFFFF;
    c->door_row = 0xFFFF;
    c->flags = static_cast<std::uint32_t>(c->flags & ~(kOrderMeetStop | kOrderMeetWalk |
                                                       kOrderSquadGoals));
    movement.cancel_goto(entity_index);
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->lead_stop = 0;
    s->phase = 0;
}

void OrderSystem::drop_pending(std::size_t entity_index) {
    if (Slot* s = slot_for(entity_index)) s->q.pending_mutable().clear();
}

void OrderSystem::meeting_finish_522EA0(std::size_t host_index, MovementSystem* movement) {
    Slot* s = slot_for(host_index);
    if (!s) return;
    if (movement) movement->cancel_goto(host_index);
    s->q.clear();   // +0x54 freed (@0x522FDD), +0x88 reassigned (0x569660 frees the old nodes)
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->holster_complete = false;
    s->lead_stop = 0;
    s->phase = 0;
}

void OrderSystem::reset_leg(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
}

void OrderSystem::set_order(std::size_t entity_index, const Order& o) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    s->q.replace_current(o);
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->phase = 0;
    // Teamsched round 9 (the merge-111 red s11_kill_walks_in_on_a_man_his_gang_has_seen):
    // 0x4C8A70 aborts the old order with its goals (0x40760D = 0x4C8940) and the new +0x54 is a
    // fresh record that carries over only a goal 10, so the head Stop
    // 0x49C1A0 put on the old order's goals (Slot::lead_stop) goes with it. Was: kept, holding
    // the new order for the rest of the meeting's count.
    s->lead_stop = 0;
}

void OrderSystem::push_goal_host(std::size_t entity_index, const Order& o) {
    if (Slot* s = slot_for(entity_index)) s->q.preempt(o);
}

namespace {
// 0x4DBF10 / 0x4DC130 / 0x4DC2E0 open on the same gate: not arrested
// (+0x84 & 0x80) and not dead (+0x24 & 0x38000000).
bool watch_verb_ok(const EntityStore* store, std::size_t entity_index) {
    if (!store || entity_index >= store->all().size()) return false;
    const Entity& e = store->all()[entity_index];
    return e.kind == EntityKind::Person && e.alive && !e.arrested && !e.custody;
}
}  // namespace

bool OrderSystem::cancel_current(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s || !watch_verb_ok(live_store(), entity_index)) return false;
    const Order* cur = s->q.current();
    // 0x4DBF10: no current order, or kind 0x10 (ReturnToBase): nothing.
    if (!cur || cur->kind == OrderKind::ReturnToBase) return false;
    // 0x4DBF10: a schedule order (0x20) hands back to the man's team
    // (0x402040 -> 0x495770 when +0xC0 is set; no 0x80 / 0x8000 test on this site), then L80
    // sets 0x40 before deletion. Cancel at 0x4DBF89 tests the priority bits
    // directly, without the normal end-of-order phase check.
    if (cur->priority_notice() && !internal_move(*cur, stop12_hold_of(entity_index)) && !is_police_tag(live_store()->all()[entity_index]))
        telegram_event(TelegramKind::OrderCompleted, static_cast<std::uint32_t>(entity_index) + 1,
                       static_cast<std::uint8_t>(cur->kind));
    if (Order* c = s->q.current_mutable()) {
        if ((c->flags & kOrderReport) != 0) {
            order_target_handback(entity_index, c->kind);
            // The same 0x495770 runs the rows part, before L80's 0x40.
            if (world_.team_handback) world_.team_handback(entity_index, *c);
        }
        c->flags |= kOrderReleased40;
    }
    // The order is freed and the next one popped into +0x54 (0x5691A0)
    // inside the press; its executor starts fresh (set_order's resets).
    s->q.complete_current();
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->lead_stop = 0;   // the meeting's Stop is a goal of the deleted order
    s->phase = 0;
    return true;
}

bool OrderSystem::wait_hold(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    EntityStore* store = live_store();
    if (!s || !watch_verb_ok(store, entity_index)) return false;
    const Order* cur = s->q.current();
    // 0x4DC130: a man already on a kind-0x1E order is left alone
    // (0x487EF0 case 15 sends him to 0x4DC2E0 instead).
    if (cur && cur->kind == OrderKind::GuardPosition) return false;
    const std::uint8_t prev = cur ? static_cast<std::uint8_t>(cur->kind) : 0;
    const Entity& e = store->all()[entity_index];
    // The kind-0x1E order over the current one, at his cell - the ambush hold's shape. 0x4C8A70
    // -> 0x4C8940 puts the current order back on his queue without its goals and at phase 0: it
    // starts again after Continue. An order left in its walking phase with the walk gone read
    // "no way there" at its next step and ended as failed.
    // CHOICE: 0x4C8940 keeps a booked order (0x20) only and a street order under the hold is
    // lost; here it waits as well.
    Order hold;
    hold.kind = OrderKind::GuardPosition;
    hold.flags = kOrderAutoIssued;
    hold.dest_col = e.fine_col;
    hold.dest_row = e.fine_row;
    s->q.suspend_current(true);
    set_order(entity_index, hold);
    // 0x4041EC -> 0x481480 with the held order's kind, gang 15 not.
    if (!is_police_tag(e))
        telegram_event(TelegramKind::OrderWaiting,
                       static_cast<std::uint32_t>(entity_index) + 1, prev);
    return true;
}

bool OrderSystem::release_hold(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s || !watch_verb_ok(live_store(), entity_index)) return false;
    Order* cur = s->q.current_mutable();
    if (!cur || cur->kind != OrderKind::GuardPosition) return false;
    // 0x4DC2E0: +12 |= 1. The hold is not ended inside the press; the
    // executor honours the bit at its next step (execute_guard).
    cur->flags = static_cast<std::uint32_t>(cur->flags | kOrderDone);
    return true;
}

void OrderSystem::engage(std::size_t entity_index, std::uint32_t target_index1,
                         std::uint32_t target_id) {
    Order o;
    o.kind = OrderKind::Shoot;
    o.flags = kOrderAutoIssued;
    o.target_id = target_id;
    o.target_index1 = target_index1;
    push_goal_host(entity_index, o);
}

bool OrderSystem::leg_active_of(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    return s && s->leg_active;
}
void OrderSystem::adopt_post_ride_walk(std::size_t entity_index, std::uint16_t dest_col,
                                       std::uint16_t dest_row, MovementSystem& movement,
                                       EntityStore& entities, IRng* rng) {
    Slot* s = slot_for(entity_index);
    if (!s || s->leg_active || entity_index >= entities.size()) return;
    const Order* o = s->q.current();
    if (!o || (o->flags & kOrderDone) != 0) return;   // nothing to resume (re-tasked / ended)
    // The escort executor routes the last leg from the car to the
    // station and hands out the squad copies (0x746950).
    if (o->kind == OrderKind::ArrestEscort &&
        (o->flags & (kOrderPoliceSquad | kOrderFbiDetail))) return;
    const Entity& e = entities.all()[entity_index];
    if (e.kind != EntityKind::Person || !e.on_map() || e.arrested) return;
    if (dest_col == 0xFFFF || dest_row == 0xFFFF) return;
    // 0x4C3DD0: the Extort order (kind 0x12) whose destination is >= 576 px away on x or
    // y skips the compile when its next goal is a type-6 compound. That compound is the 0x4D0B10
    // exec's own next step, which the recode keeps as executor state, not a goal stack, so the
    // type-6 half is not mapped (CHOICE, named): the far Extort leg is left to its executor as
    // before this item; every other order takes the walk.
    const bool door = o->door_col == dest_col && o->door_row == dest_row;
    const bool site = o->dest_col == dest_col && o->dest_row == dest_row;
    const int sx = door ? o->door_sx : (site ? o->dest_sub_x : 48);
    const int sy = door ? o->door_sy : (site ? o->dest_sub_y : 48);
    if (o->kind == OrderKind::ExtortBusiness) {
        const int px = e.fine_col * 96 + e.sub_x, py = e.fine_row * 96 + e.sub_y;
        const int dx = std::abs(px - (dest_col * 96 + sx)), dy = std::abs(py - (dest_row * 96 + sy));
        if (dx >= 576 || dy >= 576) return;
    }
    movement.ensure_agent(entity_index);
    if (!movement.order_goto(entity_index, dest_col, dest_row)) return;
    movement.set_dest_sub(entity_index, sx, sy);
    s->leg_active = true;
    // 0x4C3DD0: the deferred copy runs when the car goal pops.
    if (rest_gate(*s) == 4 && rng) {
        auto* saved = draw_rng_;
        auto* saved_mv = copy_movement_;
        draw_rng_ = rng;
        copy_movement_ = &movement;
        gate_copy(*s, e, *o, dest_col, dest_row);
        if (!movement.goto_done(entity_index)) (void)rng->next_u32();
        copy_movement_ = saved_mv;
        draw_rng_ = saved;
    }
}
int OrderSystem::exec_phase_of(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    return s ? s->phase : -1;
}
// A view of the current order's stack, not a second copy of its saved
// goals. Generation checks are the same as the corresponding executors.
// 0x6F65C0 reads the top after the walk pops (0x5D2740).
std::array<std::uint8_t, 2> OrderSystem::walk_parents(std::size_t i) const {
    const Slot* s = slot_for(i);
    if (!s || !s->q.has_current()) return {};
    const auto gen = s->q.generation();
    const Order& o = *s->q.current();
    // 0x4E13F0 L73 / L117, 0x4D9FB0 L462 / L479: a targeted Stop.
    if (s->stop12 && s->stop12_gen == gen) return {12, 0};
    // 0x4E2240 and 0x4C3DD0 @0x4C4EF2: Stop(1,0) under the walk.
    if ((s->gather_stop && s->gather_gen == gen) || (o.flags & kOrderMeetStop))
        return {1, 0};
    // 0x4D7B90 L37 copies the whole list, including a pursuit parent.
    if (s->copy_walk && s->copy_gen == gen)
        return s->copy_target1 ? std::array<std::uint8_t, 2>{6, 0}
                               : std::array<std::uint8_t, 2>{};
    if ((o.flags & kOrderSquadCarOverPursuit) == kOrderSquadCarOverPursuit)
        return {10, 6};
    if (o.flags & kOrderSquadPursuit) return {6, 0};   // 0x744930
    if (!s->leg_active) return {};
    // 0x5DF4C0: the bar search has Stop(80) on
    // goal 6's child list. The other pursuits put the walk straight on 6.
    if (o.kind == OrderKind::KillPerson && o.phase() == kOrderPhaseKillSearch &&
        s->wait_ticks) return {1, 6};
    if (s->chase_col != 0xFFFF && (o.kind == OrderKind::KillPerson ||
        o.kind == OrderKind::AssaultPerson || o.kind == OrderKind::TailPerson ||
        o.kind == OrderKind::Kidnap || (o.kind == OrderKind::Recruit && o.target_index1)))
        return {6, 0};   // 0x5DF4C0
    return {};
}

const OrderQueue* OrderSystem::queue(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    return s ? &s->q : nullptr;
}

// Lane squads r8: the squad tick (World::police_squad_kill_update) writes its own order's goal
// marks, phase and +0x20 count.
Order* OrderSystem::current_mutable(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    return s ? s->q.current_mutable() : nullptr;
}

Order* OrderSystem::pending_front_mutable(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    return s && !s->q.pending().empty() ? &s->q.pending_mutable().front() : nullptr;
}

std::size_t OrderSystem::active_orders() const {
    std::size_t n = 0;
    for (const Slot& s : slots_)
        if (s.q.has_current()) ++n;
    return n;
}

// resistance(g) = (hostility[g] - fear[g] + 256) >> 1 (Occupier_GetResistance
// 0x5A4400).
static int occupier_resistance(const Cell& c, int gang) {
    if (gang < 0 || gang >= kMaxGangs) return 128;
    return (static_cast<int>(c.occ_hostility[gang]) -
            static_cast<int>(c.occ_fear[gang]) + 256) >> 1;
}

// / (the user's ruling 2026-11-27): retail's
// one combat +33 is the gunfire kill, the shooter's Update 0x6F22D0 case 3 phase 3
// (@0x6F2B76-@0x6F2BF6): once the shot roll 0x6F7490 kills, a victim whose +0x24 &
// 0x38000000 is clear (`clear`: alive, not burning, not held) has the crime report run,
// then a victim of class byte 29 / 28 / 31 / 27 / 26 (@0x6F2BB5-@0x6F2BCA; not 30, and a
// runtime hire by his class like anyone) with an owning command +0x74 (@0x6F2BCF, the
// recode's gang) takes `push 21h`, the shooter's +0x84 & 0x1F, call 0x40524A (@0x6F2BE1)
// on that command: 0x6DF6E0 = the raw add 0x5A2B10 on book[shooter gang] (any slot 0..3,
// the command's own included; clamp 0..255), then the floor 106 through vt+0x68
// (0x5A2AB0 reads 0 for a slot over 3). The entry fight 0x665A90, the strike 0x4E0220
// and the blast 0x524820 post nothing.
static void kill_hostility_event(const OrderWorldContext& w, const Entity& victim,
                                 bool clear, int perp_gang) {
    if (!w.gangs || !clear || victim.gang < 0 || victim.gang >= kMaxGangs) return;
    const std::uint8_t c = victim.raw_tag;
    if (!(c == 29 || c == 28 || c == 31 || c == 27 || c == 26)) return;
    if (victim.gang != perp_gang) {
        gang_hostility_direct(*w.gangs, victim.gang, perp_gang, 33, "gunfire kill");
        return;
    }
    // An own-gang kill books on the command's own slot (gang_hostility_direct skips it).
    const auto v = static_cast<std::size_t>(victim.gang);
    if (v >= w.gangs->size()) return;
    GangDef& book = (*w.gangs)[v];
    if (!book.active) return;
    int h = static_cast<int>(book.hostility[v]) + 33;
    if (h > 255) h = 255;
    if (h < 106) h = 106;
    book.hostility[v] = static_cast<std::uint8_t>(h);
    sim_log("hostility: g%d +33 on its own slot (gunfire kill) -> %u", victim.gang,
            book.hostility[v]);
}

// The struck cell's registered occupier (cell vt+0xA8) as the asset-
// violence execs classify it: 28 = a stationed tag-28 front
// (the live runner — retail books `[occ+74h]`, the front's gang), 30 = the
// gang host itself (a runner-less gang-run cell or premises), 15 = the
// civilian keeper (Cell::occupied), 0 = no occupier. Ownership rides the
// footprint master in the recode, so callers pass the master. (Smash / bomb /
// torch book `[occ+74h]`; Collect's refusal books the occupier itself,
// 0x4CD730 @0x4CDBEC `mov ecx, edi`.)
struct CellOccupier {
    int cls = 0;
    int gang = -1;
};
static CellOccupier cell_occupier(const Cell& m, const EntityStore& entities) {
    int g = m.runner_gang;
    if (g < 0 && m.premises && m.premises->ill_type <= 14)
        g = m.premises->owner_gang;
    if (g >= 0) {
        if (m.runner_entity > 0 && m.runner_entity <= entities.size()) {
            const Entity& fr = entities.all()[m.runner_entity - 1];
            if (fr.alive && fr.gang >= 0) return {28, fr.gang};
        }
        return {30, g};
    }
    if (m.occupied) return {15, -1};
    return {};
}

// The Collect report's person list, 0x4CDDA0 (the spec's section C,
// @0x4CDEA5-@0x4CDFA7): every block of the order's area, its building cells of type 3 / 9
// (vt+0x20), each cell's occupant (vt+0xA8):
//  - a keeper (class 15): the cell's flag word (vt+0x88 = Cell::order_flags) & 0xA (refused) ->
//    listed (code 5 in retail); else & 1 (collected) -> skipped; else listed (bit 7 set);
//  - any other occupant: not a gang man (0x712D30), or another gang's -> listed; the reporter's
//    own gang -> skipped (@0x4CDF47-@0x4CDF8A).
// The list holds the shop's master cell (retail keeps the person's +62 / +63 home), once per
// shop (0x45F970 is a unique append). The code stays the log's own (owns retail's 5 / 11).
std::vector<std::pair<std::uint16_t, std::uint16_t>> OrderSystem::collect_report_cells(
    int gang, const OrderArea& area) const {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> out;
    const CityGrid* grid = world_.grid;
    if (!grid || !world_.store || area.empty()) return out;
    const int fw = static_cast<int>(grid->fine_width());
    const int fh = static_cast<int>(grid->fine_height());
    for (int by = 0; by < area.h; ++by)
        for (int bx = 0; bx < area.w; ++bx) {
            if (!area.test(bx, by)) continue;
            for (int y = by * 5; y < by * 5 + 5 && y < fh; ++y)
                for (int x = bx * 5; x < bx * 5 + 5 && x < fw; ++x) {
                    const Cell* c = grid->at(static_cast<std::uint32_t>(x),
                                             static_cast<std::uint32_t>(y));
                    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                        c = grid->at(c->master_col, c->master_row);
                    if (!c) continue;
                    const std::pair<std::uint16_t, std::uint16_t> home{c->fine_col, c->fine_row};
                    if (c->type != 3 && c->type != 9) continue;
                    const CellOccupier occ = cell_occupier(*c, *world_.store);
                    if (occ.cls == 0) continue;
                    if (occ.cls == 15) {
                        if ((c->order_flags & 0xA) == 0 && (c->order_flags & 1) != 0) continue;
                    } else if (occ.gang == gang) {
                        continue;
                    }
                    if (std::find(out.begin(), out.end(), home) == out.end())
                        out.push_back(home);
                }
        }
    return out;
}

// 0x4D2060 (thunk 0x408F3F), the Intimidate report when the order has no
// target (order +0x18 == 0, @0x4D20DB). The whole city, x outer (0..5 * blocks wide, 0x404CEB)
// and y inner (0..5 * blocks high), each fine cell set in the order's area (0x411D30 on +0x24,
// @0x4D2130), its building (0x402851) of type 1..10 (vt+0x20, @0x4D2154-@0x4D2164) whose
// occupant (vt+0xA8) is a keeper (class byte +0xA == 15, @0x4D2177). The building's flag word
// (vt+0x88 = Cell::order_flags):
//  - & 6 (2 the door refusal, 4 he resisted): listed, his +0x28 bit 7 cleared, code 11
//    (@0x4D21AB-@0x4D21CA);
//  - else & 0x10 (intimidated): skipped (@0x4D218F);
//  - else listed with bit 7 set (@0x4D2191-@0x4D21A9).
// The list is a unique append (0x4012CB = 0x45F970), one entry per keeper: the shop's master
// cell (a multi-cell shop answers 0x402851 with the one building for each of its cells). Code:
// a list -> v20 (2, or 11 once a keeper resisted), no list -> 1 (@0x4D21E5-@0x4D2207).
std::uint8_t OrderSystem::intimidate_report_cells(
    const OrderArea& area, std::vector<std::pair<std::uint16_t, std::uint16_t>>& cells,
    std::vector<std::uint8_t>& late) const {
    cells.clear();
    late.clear();
    std::uint8_t v20 = kResultOutOfTime;
    const CityGrid* grid = world_.grid;
    if (!grid || !world_.store || area.empty()) return kResultCompleted;
    const int fw = static_cast<int>(grid->fine_width());
    const int fh = static_cast<int>(grid->fine_height());
    for (int x = 0; x < fw; ++x)
        for (int y = 0; y < fh; ++y) {
            if (x >= area.w || y >= area.h || !area.test(x, y)) continue;
            const Cell* c = grid->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                c = grid->at(c->master_col, c->master_row);
            if (!c || c->type < 1 || c->type > 10) continue;
            if (cell_occupier(*c, *world_.store).cls != 15) continue;
            std::uint8_t bit7;
            if ((c->order_flags & 6) != 0) {
                v20 = kResultLaughed;
                bit7 = 0;
            } else if ((c->order_flags & 0x10) == 0) {
                bit7 = 1;
            } else {
                continue;
            }
            const std::pair<std::uint16_t, std::uint16_t> home{c->fine_col, c->fine_row};
            const auto it = std::find(cells.begin(), cells.end(), home);
            if (it == cells.end()) {
                cells.push_back(home);
                late.push_back(bit7);
            } else {
                late[static_cast<std::size_t>(it - cells.begin())] = bit7;   // same keeper's bit
            }
        }
    return cells.empty() ? std::uint8_t{kResultCompleted} : v20;
}

// Bomb and torch resolve an occupier only when the STRUCK cell is a type-3/9
// business cell (0x4D2950 / 0x4D3AB0: vt+0x20 == 3 || 9 before vt+0xA8);
// anything else (premises slots, HQ blocks, lots) yields no occupier.
// Returns the footprint master carrying the binding, or null.
static Cell* struck_business_master(CityGrid& grid, std::uint16_t col,
                                    std::uint16_t row) {
    Cell* struck = grid.at_mutable(col, row);
    if (!struck || (struck->type != 3 && struck->type != 9)) return nullptr;
    if (struck->master_col != 0xFFFF || struck->master_row != 0xFFFF) {
        Cell* m = grid.at_mutable(struck->master_col, struck->master_row);
        if (m) return m;
    }
    return struck;
}

// The occupier handed to 0x4DE430 as its victim a3. A tag-15 keeper
// lives in his shop (the master); a tag-28 front stands where he stands.
// The tag-30 GangCommand's own +4/+6 (0x4DE430: a3+4 / a3+6 divided by
// 5, @0x4DE6FB-@0x4DE716) is where the command stands, not the struck master: the recode's
// boss entity IS that object (World::ai_move_hq writes his Pos as the command's vt+4 =
// 0x5D1E50, a held command is walked to the station), so his Pos is read; with no boss
// entity the HQ (+0x2D0 / +0x2D2, GangDef::hq_col / hq_row, what every vt+4 call stores,
// 0x6CFB30 0x6DBC70 L60) stands in. An unplaced command is (-1, -1) (0x606340)
// and the cascade walks block (0, 0), as retail's truncating divide does.
static FireSystem::CascadeVictim cascade_victim_of(Cell* m,
                                                   const CellOccupier& occ,
                                                   const EntityStore& entities,
                                                   const OrderWorldContext& w) {
    FireSystem::CascadeVictim v;
    if (!m || occ.cls == 0) return v;
    v.cls = occ.cls;
    v.gang = occ.gang;
    v.fine_col = m->fine_col;
    v.fine_row = m->fine_row;
    if (occ.cls == 15) {
        v.keeper = m;
    } else if (occ.cls == 28 && m->runner_entity > 0 &&
               m->runner_entity <= entities.size()) {
        const Entity& fr = entities.all()[m->runner_entity - 1];
        v.fine_col = fr.fine_col;
        v.fine_row = fr.fine_row;
    } else if (occ.cls == 30) {
        bool placed = false;
        if (w.gang_command && occ.gang >= 0 && occ.gang < kMaxGangs) {
            const std::uint32_t b1 = (*w.gang_command)[static_cast<std::size_t>(occ.gang)];
            if (b1 > 0 && b1 <= entities.size()) {
                const Entity& boss = entities.all()[b1 - 1];
                if (boss.kind == EntityKind::Person) {
                    v.fine_col = boss.fine_col;
                    v.fine_row = boss.fine_row;
                    placed = true;
                }
            }
        }
        if (!placed) {
            v.fine_col = -1;   // unplaced command (0x606340)
            v.fine_row = -1;
            if (w.gangs && occ.gang >= 0 &&
                static_cast<std::size_t>(occ.gang) < w.gangs->size()) {
                v.fine_col = (*w.gangs)[static_cast<std::size_t>(occ.gang)].hq_col;
                v.fine_row = (*w.gangs)[static_cast<std::size_t>(occ.gang)].hq_row;
            }
        }
    }
    return v;
}

// The FireContext an executor hands the 0x4DE430 cascade: the grid (the
// walk), the gangs (the class-30 host's book) and the officials' channels
// (the mayor org + the police dept's chief, FU1).
static FireContext cascade_context(const OrderWorldContext& w) {
    FireContext fc;
    fc.grid = w.grid;
    fc.gangs = w.gangs;
    fc.mayor = w.mayor;
    fc.police_chief = w.chief;   // FU1: the police arms' vt+0x6C lands on the chief
    fc.fbi_head = w.fbi_head;    // The F.B.I. arms
    fc.newspaper_orgs = w.newspaper_orgs;
    fc.reporters = w.reporters;
    fc.politics = w.politics;    // city[169] and the elected official
    fc.justice = w.justice;
    fc.entities = w.store;   // The person arm's attitude bytes
    return fc;
}

// The FireContext of an executor's DIRECT cell strike (SmashUp's
// vt+0xD0(3, this) = 0x524820). The econ pointer is the World's own mutable
// EconState, handed to the order context as const — the strike's NP / LV
// bookkeeping writes it, as the fire tick's context does. The tick-boundary
// works-dressing queue is World-owned and not reachable from here, and needs
// none: SmashUp strikes with kind 3 (power -63), whose 0x524820 run
// sits outside the `if (power > 0)` block (L154) that holds the gawker roll
//and the occupier tests, so it records no dressing and draws no
// RNG (fire_system.cpp). A future executor strike of kind 1 / 2 would
// have to pass World's dressing queue.
static FireContext strike_context(const OrderWorldContext& w) {
    FireContext fc = cascade_context(w);
    fc.econ = const_cast<data::EconState*>(w.econ);
    fc.economy = w.economy;
    fc.telemetry = w.telemetry;
    fc.telegrams = w.telegrams;
    return fc;
}

// The cascade with a PERSON victim a3 (class byte = raw_tag, the walk
// centred on his cell): the kill exec's 200 once the target is dead (0x4D6E40
// ph2 @0x4D78C0; its class-15 arm @0x4D71D8), the assault exec's 100 at ph5
// (0x4D6060 @0x4D6DC4; its class-15 arm @0x4D63D0) and the mission debrief's
// 50 on a target still alive (0x49B700 case 0x1A -> 0x4D79E0, case 0x18 ->
// 0x4D7AD0; settled when the order completes - the kidnap-debrief
// convention). The walk radius rides the order's bit2 (@0x4DE792).
static void person_cascade(const OrderWorldContext& w, int perp_gang, int a2,
                           const Entity& victim, const Order& o) {
    FireSystem::CascadeVictim v;
    v.cls = victim.raw_tag;
    v.gang = victim.gang;
    v.fine_col = victim.fine_col;
    v.fine_row = victim.fine_row;
    if (w.store) {   // The person arm's attitude bytes
        const auto& all = w.store->all();
        if (!all.empty() && &victim >= all.data() &&
            &victim < all.data() + all.size()) {
            v.person_index1 = static_cast<std::uint32_t>(&victim - all.data()) + 1;
            // The boss is the gang's class-30 command object (a3+0x0A == 30), whose
            // first-switch arm (cases 28-31 -> vt+0x68 = 0x6DF6C0, @0x4DE6C3) books the gang
            // book's hostility, not a person's attitude bytes. His own Pos is a3+4 / a3+6.
            if (is_gang_command(victim, v.person_index1, w.gang_command)) {
                v.cls = kClassCommand;
                v.person_index1 = 0;
            }
        }
    }
    FireSystem::violence_cascade(cascade_context(w), perp_gang, a2, v,
                                 (o.flags & kOrderAreaSmall) != 0);
}

// The racket-owner setter (cell vt+0xB4 = 0x526570): the 0x4DD9C0 extort
// success write-back and the 0x4DE030 keeper arm share it - a
// teardown of the old owner (vt+0x98: its knownness bit drops, the ONLY
// clear path) and an install of the new one (vt+0x94 reveal, on this cell
// only). 0x526570 reveals nothing else; the block-centre reveal
// (@0x5260EA-0x526167) is 0x525710's case-30 arm, a class-30 command
// installed as the cell's occupier (vt+0xAC), not the racket setter. Staging
// kept unchanged from the extort lane: the 0x690E80 spiral-claim
// plant of the new owner's claim on an UNCLAIMED block (the
// setter itself steps the claim byte block+0x6A+g, -1 for the old owner
// @0x5265E4 and +1 for the new @0x52682A - CityGrid::step_block_claim; the
// plant then finds the block claimed), and the protection tier byte block+0x79+g (stock default 2
// "Normal") stamped as the cell's racket level
// (a cosmetic copy: the attitude drift and the demand read the block byte).
// The only runtime writers of block+0x68 are the raid (0x4D2250
// @0x4D2791, -16), the smash (0x4D3290, -8) and the torch (0x4D3AB0 @0x4D3ECD,
// -16), floored at 0, on the block of the order's site. Retail's Land Value
// Reductions table (city+0xA05..) has no reader. The recode's land value lives
// on the block's 25 cells.
static void block_land_value_drop(CityGrid& grid, std::uint32_t col, std::uint32_t row,
                                  int drop) {
    const std::uint32_t bc = col / 5u, br = row / 5u;
    for (std::uint32_t sc = 0; sc < 5; ++sc)
        for (std::uint32_t sr = 0; sr < 5; ++sr) {
            Cell* b = grid.at_mutable(bc * 5 + sc, br * 5 + sr);
            if (!b) continue;
            b->land_value = static_cast<std::uint8_t>(
                b->land_value >= drop ? b->land_value - drop : 0);
        }
}

// The actor's gang pointer +0x74 is the local command (city+0x210,
// the human): the gate of the +0x40 nibble writes of 0x4DD9C0 / 0x4CD730 / 0x4DE030.
static bool gang_is_local(const OrderWorldContext& w, int g) {
    return w.gangs && g >= 0 && static_cast<std::size_t>(g) < w.gangs->size() &&
           (*w.gangs)[static_cast<std::size_t>(g)].human;
}
// 0x4DD9C0, 0x4CD730: a refusal of
// the human's man marks the cell 1 when its nibble is 0 (a mark already there is kept).
static void mark_local_refusal(const OrderWorldContext& w, Cell& c, int g) {
    if (gang_is_local(w, g) && gang_nibble(c, g) == 0) set_gang_nibble(c, g, 1);
}

static void install_racket(const OrderWorldContext& w, Cell& c, int g,
                           const char* how) {
    if (!w.grid || g < 0 || g >= kMaxGangs) return;
    // 0x526570 step for step (the old owner's teardown, vt+0x9C, the new owner's
    // install): every gang's known bit goes, then the new owner's is set.
    set_racket_owner(*w.grid, c, g);
    if (w.telemetry) {
        w.telemetry->count_racket();
        sim_log("racket: g%d %s business at (%u,%u)", g, how, c.fine_col,
                c.fine_row);
    }
    {
        const std::uint32_t bc = c.fine_col / 5u, br = c.fine_row / 5u;
        if (auto* claims = w.grid->block_claims_mutable(bc, br)) {
            bool unclaimed = true;
            for (int k = 0; k < kMaxGangs; ++k)
                if ((*claims)[static_cast<std::size_t>(k)] > 0) unclaimed = false;
            if (unclaimed) (*claims)[static_cast<std::size_t>(g)] = 1;
        }
    }
    // (lane ORD7): the tier is the RAW block byte +0x79 + gang (0x4DD9C0 read it straight;
    // the keeper drift 0x6272B0 switches on it): a block set to
    // Zero (0x4C9820) stays 0. Only a missing block falls back to Normal.
    const auto* tiers = w.grid->block_prot_levels(c.fine_col / 5u, c.fine_row / 5u);
    c.racket_level = tiers ? (*tiers)[static_cast<std::size_t>(g)] : std::uint8_t{2};
}

// Stage 4: after a false execute_extort (which changes no racket state on
// a false return), whether it was one of 0x4DD9C0's refusal arms, the ones that set the cell's
// flag word |= 4 and say Msg_OrderFailed: another gang runs it (@0x4DDFC0-@0x4DE017),
// a rival's racket the contest or the roll refused, the free gate's roll.
//Not: no business cell, no live occupier, his own gang runs it, his own racket.
static bool extort_refusal_arm(const OrderWorldContext& w, const Order& o, int g,
                               const EntityStore& entities) {
    if (!w.grid || g < 0) return false;
    const Cell* c = w.grid->at(o.dest_col, o.dest_row);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = w.grid->at(c->master_col, c->master_row);
    if (!c || !c->is_business() || cell_occupier(*c, entities).cls == 0) return false;
    if (c->runner_gang >= 0) return c->runner_gang != g;
    return c->racket_gang != g;
}

bool OrderSystem::execute_extort(std::size_t perp_index, EntityStore& entities,
                                 const Order& o, IRng& rng) {
    Entity& e = entities.all_mutable()[perp_index];
    if (!world_.grid || e.gang < 0) return false;
    Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
    if (!c0) return false;
    Cell* c = c0;
    if (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF)
        c = world_.grid->at_mutable(c0->master_col, c0->master_row);
    if (!c || !c->is_business()) return false;
    // S36 (d): 0x4DD9C0's occupant tests come before every other arm. No vt+0xA8
    // occupier (@0x4DDA0F / 0x4DDA15), or one whose +0x24 & 0x38000000 is set (@0x4DDA1B /
    // 0x4DDA24), returns 0 at 0x4DE023: no flag, no attitude write. The recode's occupier is
    // cell_occupier's class. A class-15 keeper has no life state of his own (the blast that
    // kills him clears Cell::occupied); a dead tag-28 front reads as his gang's host (class
    // 30), which the gang-run test below refuses as retail's vt+0x58 arm does.
    if (cell_occupier(*c, entities).cls == 0) return false;
    const int g = e.gang;
    // (lane econ2): retail's arm order. The run test (vt+0x58(0..3)) comes
    // first: someone runs it -> return 0, with flags |= 4 and Msg_OrderFailed unless the man's
    // own gang runs it (@0x4DDFC0-@0x4DE017). Then the racket test (vt+0x60(0..3)): ours ->
    // return 0 (@0x4DDCCD); a rival's -> the contest below; none -> the free gate.
    // The caller flags the shop |= 4 on the refusal arms only (extort_refusal_arm; GAP-MOVE-
    // ENTRY-568870 stage 4).
    if (c->runner_gang >= 0) return false;   // gang-RUN business: only re-mark (§6.2)
    if (c->racket_gang == g) return false;   // already ours

    // Intimidation skill from the HOODREC skill array (+0xB2).
    const int intimidation = e.intimidation;
    if (c->racket_gang >= 0) {
        // Rival-held: territory + fear contest gate (spec §6.2):
        // res(me) + claims(them) + 20 < res(them) + claims(me).
        const int me = occupier_resistance(*c, g);
        const int them = occupier_resistance(*c, c->racket_gang);
        const int my_claims = world_.grid->claimed_blocks(g);
        const int their_claims = world_.grid->claimed_blocks(c->racket_gang);
        if (!(me + their_claims + 20 < them + my_claims)) {
            mark_local_refusal(world_, *c, g);   // Y3: 0x4DD9C0
            return false;
        }
    }
    const int resistance = occupier_resistance(*c, g);
    if (resistance >= intimidation + 108) {
        mark_local_refusal(world_, *c, g);   // Y3: 0x4DD9C0
        // Roll failed: the attempt is discovered - the extortion crime files
        // only when the occupier's channel toward this gang runs hot
        // (0x407BBC = 0x5A4380, the keeper's +0x20 channel, > 200 on the 0x4DD9C0
        // fail path, L86 / L194; Cell::occ_crime).
        // S40: a filed crime marks the keeper for the gang (0x4DD9C0 L101 / L209,
        // 0x5A4780 on the occupier after the vt+0x144 filing).
        if (c->occ_crime[g] > 200 && world_.justice &&
            world_.justice->file_tipped_crime(static_cast<int>(OrderKind::ExtortBusiness),
                                              entities, perp_index, 0, c->fine_col,
                                              c->fine_row, world_.grid, rng) != 0)
            c->occ_tip_marks |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
        return false;
    }
    // Muscling a rival's racket away books NO hostility — the
    // extort exec 0x4DD9C0 makes no 0x40524A call (audit) and the
    // retail +0x52C window has no writer (the old echo was invented).
    // The racket-owner write-back (cell vt+0xB4 @0x4DDB2B / @0x4DDDC4):
    // teardown + install, the spiral-claim plant and the tier stamp.
    // Y3: the human's win writes vt+0xA4(g, 0) first (0x4DD9C0); the
    // setter's own write (0x526570 L167) follows in install_racket for any gang.
    if (gang_is_local(world_, g)) set_gang_nibble(*c, g, 0);
    install_racket(world_, *c, g, "extorted");
    // Demand write: the weekly racket word, Protection x tier / 2 (0x4DD9C0
    // vt+0x138(10 * 5 * Protection * block byte / 100)). (lane ORD7):
    // vt+0x138 on the type-3 / 9 classes is 0x626D20, a plain SET of +0x4E (was a
    // max-update, which kept a higher rival's fee). NOTE the old build also
    // stamped the 0x627F90 "value·m·skill·roll/63000" pot here — that
    // formula is the CONSTRUCTION-WORKS repair bill (17_lot_dev headline
    // fix), an expense pool, not extortion income; it now lives with the
    // fire/bomb damage path in execute_sabotage.
    // The block byte read live (0x4DD9C0 L111 / L169: block +0x79 + the gang code).
    int protection = 20;
    if (world_.econ && c->biz_kind < world_.econ->records.size())
        protection = world_.econ->records[c->biz_kind].protection;
    const auto* tier_bytes = world_.grid->block_prot_levels(c->fine_col / 5u, c->fine_row / 5u);
    const int tier = tier_bytes ? (*tier_bytes)[static_cast<std::size_t>(g)] : c->racket_level;
    const auto demand = static_cast<std::uint32_t>(protection * tier / 2);
    c->biz_prot_demand = demand;
    // Initial shakedown (0x4DD9C0 lines 121-124): vtbl+0x114 mode 1 takes
    // the just-stamped DEMAND word, mode 2 the BACKLOG — each all-or-nothing
    // against the till (0x626EE0: a till short of the demand books the
    // demand into the backlog instead and pays nothing; the backlog lane
    // then can never cover) — NOT the whole till (the same
    // lane semantics as the collect exec, minus the original's -1 fold).
    {
        std::int64_t take = 0;
        const auto want = static_cast<std::int32_t>(c->biz_prot_demand);
        if (want > c->biz_till) {
            c->biz_backlog = static_cast<std::uint16_t>(
                std::min<int>(0xFFFF, c->biz_backlog + want));
        } else {
            c->biz_till -= want;
            take += want;
            if (c->biz_backlog > 0 &&
                c->biz_till >= static_cast<std::int32_t>(c->biz_backlog)) {
                c->biz_till -= c->biz_backlog;
                take += c->biz_backlog;
                c->biz_backlog = 0;
            }
        }
        if (take > 0) e.till += static_cast<std::int32_t>(take);
        if (world_.telemetry && take > 0) world_.telemetry->count_shakedown(take);
    }
    // Attitude write-back: hostility -16, fear +16 (clamped).
    const int h = static_cast<int>(c->occ_hostility[g]) - 16;
    const int f = static_cast<int>(c->occ_fear[g]) + 16;
    c->occ_hostility[g] = static_cast<std::uint8_t>(h < 0 ? 0 : h);
    c->occ_fear[g] = static_cast<std::uint8_t>(f > 255 ? 255 : f);
    return true;
}

// (Single-cell demand collection was superseded by collect_block_sweep — the
// §4 phase-3 drain over the block's inner 3x3.)

// Kill order (0x1A, exec 0x4D6E40): the compiler pushes Tail mode 3 at
// assign; the exec machine is ph0 arm/route -> ph1 target-lost/LOS checks ->
// ph2 approach -> ph3 strike window (crime 26 on the confirm) -> ph4 done.
// Chase + cadence-released shots resolve via the ported fire formula;
// wound class 3/4 kills the target. Indoors: the entry
// 0x665A90 with the hunter's party, then kOrderPhaseKillStrike (retail's
// phase 4) strikes on the holder's next exec.
// A gang hunter's Kill never fails because a walk did not arrive. Retail's exec
// 0x4D6E40 holds no counter and its goal 6 (0x5DF4C0 / 0x5DE990) orders a failed walk again
// (phase 2 LABEL_115, phase 4 LABEL_158, LABEL_81; the search
// re-picks a point): the order ends on the target's state, the strike, phase 2's
// outcomes or the weekly reset (0x460300, which deletes it unreported). CHOICE (kept,
// named): the recode also routes the police stand-ins (goal 3 / goal 26: police_look, the raid
// detail's hunters) and the cell-violence tough reaction (gangless) through this exec; none of
// those is goal 6 and the weekly reset does not reach reserve / authored police, so they keep
// the recode's earlier approach-fail completions.
static bool kill_never_gives_up(const Entity& e) {
    return !(e.raw_tag >= 17 && e.raw_tag <= 20) && e.gang >= 0;   // not a police tag
}

// Cases (i) to (iv) below: whom a planned Kill finds without a sighting (0x5DF4C0 phase 0).
static bool kill_place_known(const OrderWorldContext& world, const Entity& target, std::uint32_t ti1) {
    if (target.raw_tag < 26 || target.raw_tag > 31 || target.raw_tag == 30) return true;
    if (world.gang_command && target.gang >= 0 && target.gang < kMaxGangs &&
        (*world.gang_command)[static_cast<std::size_t>(target.gang)] == ti1)
        return true;
    if (target.raw_tag == 28 && world.grid) {
        const Cell* c = world.grid->at(target.fine_col, target.fine_row);
        if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF)) c = world.grid->at(c->master_col, c->master_row);
        if (c && c->runner_entity == ti1) return true;
    }
    return target.gang < 0 && target.raw_tag != 29;
}

bool OrderSystem::execute_kill(Slot& s, Entity& e, Order& o,
                               MovementSystem& movement, EntityStore& entities,
                               IRng& rng) {
    const bool hunt = kill_never_gives_up(e);
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    // Target-gone split (retail 0x4D6E40 ph1 target-lost arms +
    // the Die-goal case 4): a DEAD target completes the kill honestly
    // (the goal is met, whoever landed it); a target merely LOST to the
    // map (custody, aboard, unresolvable) is the exec's Msg_OrderFailed
    // arm — the recode reported "completed" over a live target. Runs
    // BEFORE the tables gate: the split needs no combat model.
    // (0x4D6E40): a null target sets the done bit and returns at once - no bark,
    // no Msg_OrderFailed - and the completion message (0x4C5D70, 0x568380 case 0x1A:
    // target set and phase >= 2) is not sent either (kill_null_end, read by the end watch).
    s.kill_null_end = false;
    if (!target) {
        s.kill_null_end = true;
        o.set_phase(4);
        return true;
    }
    // (capture C30): phase 4 of 0x4D6E40's person arm, set
    // before the entry 0x665A90 (by the intruder, or carried by the copy 0x4C8450 gave
    // the man who took his order): the strike on the target, with no test of where he
    // is or whether he still stands (@0x4D7947: 0x4E0220, then phase 2).
    if (o.phase() == kOrderPhaseKillStrike)
        return kill_strike(s, e, o, *target, ti1, entities, rng);
    // 0x4D6E40 phase 1, person arm: a target whose
    // state & 0x38000000 is set ends the order (the done bit); Msg_OrderFailed (0x40818E)
    // goes out unless that state is the dead 0x10000000 or the falling 0x08000000 (L316).
    // A burning target (0x20000000) is not dead: the order fails, as a held one does
    // below; it no longer completes as over a body.
    // (0x4D6E40 vs): phase 0 has NO state test; it arms the pursuit
    // (weapon codes 1 / 2 / 3 / 9 / 10, phase 1) or retypes a gunless hunter to Assault, and the
    // target's state is judged by the NEXT exec, in phase 1. So a gone target (dead, falling or
    // burning: +0x24 & 0x38000000) meets the arm first and ends the order one exec later.
    if (o.phase() == 0 && !target->alive && world_.combat) {
        if (!is_police_tag(e) && !is_gun_code(e.weapon)) {
            o.kind = OrderKind::AssaultPerson;
            s.wait_ticks = 0;
            return false;
        }
        s.wait_ticks = 0;
        o.set_phase(1);
        return false;
    }
    if (!target->alive && !target->burning) {
        o.set_phase(4);
        return true;   // dead: complete (Die-goal reaction case 4)
    }
    if (target->burning) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(4);
        return true;   // burning (state 0x20000000): failed
    }
    // S39 (fix39): a target riding a car is not lost. Boarding (goal 10 phase 1) only detaches
    // the rider from his cell chain (0x712810: no limbo append, no state change), so
    // his +0x24 keeps clear of the 0x38000000 dead / held mask that the pursuit goal 0x5DF4C0
    // tests on its target before it gives up (the head of its kind switch: the re-lookup by
    // id 0x4022FC, then the goal's end), and 0x4D6E40 itself tests only that a target is set
    // (order +0x1C). The hunter
    // keeps the order and works from the rider's last cell. The recode failed the Kill as
    // soon as its target boarded.
    if (target->custody) {   // merge 35: held fails even aboard (a car's hidden driver)
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(4);
        return true;   // alive but unreachable (custody): failed
    }
    // (lane choices): a world with no hit tables (a test fixture; the app
    // always wires them, game/session.cpp) has no strike to run, so the Kill holds where it is
    // and the weekly reset deletes it unreported (0x460300 f.72-f.77 / 0x4C3AA0 f.35-f.39), as
    // the app's search does for the AI's own-accountant Kill (task 58, 0x73ED70; S18 / C9:
    // retail never reaches 0x49B700's 0x1A arm there). It used to complete at once and settle
    // the debrief's cascade (+2 on the claimants' chief / mayor attitude a gang-week, FU1
    // triage), which no retail run does.
    if (!world_.combat) return false;   // no tables: no strike, held until the reset
    if (o.phase() == 0) {
        // 0x4D6E40 phase 0 (04D/004D6E40.txt; disasm
        // 0x4D72D0 `mov al,[edi+0C4h]`, 12-case table 0x4D72E7): weapon
        // codes 1/2/3/9/10 shoot; 0, 4-8, 11 and default retype the order
        // `order+0x10 = 0x18` (AssaultPerson, 0x4D73F2) — a Kill without a
        // gun becomes an Assault. Police executors carry their gun in the
        // stat quartet instead (shooter_kit).
        if (!is_police_tag(e) && !is_gun_code(e.weapon)) {
            o.kind = OrderKind::AssaultPerson;
            o.set_phase(0);
            s.wait_ticks = 0;
            return false;   // the assault exec runs from the next tick
        }
        // Round 12: 0x4D6E40 L241 (weapon codes 1 / 2 / 3 / 9 / 10) reads vt+0xD0 before
        // the pursuit goal 0x401B77; closed: LABEL_85 Stop(1, 0). L278: vt+0xC8 copies the goal
        // to the men, each pursuing the target.
        if (!gate_ph0(s, e, o)) return false;
        gate_copy(s, e, o, target->fine_col, target->fine_row, false, ti1, 2);
        s.wait_ticks = 0;   // fresh hunt: reset the doorstep budget
        o.set_phase(1);     // ph0: Tail re-armed, hunting
    }
    // The goal's search phase runs ahead of the street / indoor
    // split. Retail's phase 1 reacts to the gang's sighting and to standing in his cell
    // only; the man stepping out of doors does not end it.
    if (o.phase() == kOrderPhaseKillSearch)
        return kill_search(s, e, o, *target, movement, entities);
    if (hunt && goal_phase(s) == 0) {
        const int holder = person_class(e, static_cast<std::uint32_t>(s.entity_index) + 1, world_.gang_command);
        if (holder == 28 || holder == 31) switch (kill_pursuit(s, e, o, *target, ti1, movement)) {
            case KillPursuit::Chase: break;
            case KillPursuit::Wait: return false;
            case KillPursuit::Failed:   // 0x4D6E40 phases 1 (order +0x20 clear) and 2 (he lives): Msg_OrderFailed
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                o.set_phase(4);
                return true;
        }
    }
    // ph1 interior branch: a target holed up INSIDE a building resolves
    // through the enter-building ambush machine (0x665A90)
    // instead of free-completing at the door — the recode gap (7.20) that
    // made every AI Attack-GL boss kill fizzle silently.
    // Walk to the doorstep (pavement anchor), then run the intruder-vs-
    // defenders resolution. A doorstep that never comes (sealed interior)
    // falls back to the original's approach-fail completion.
    if (!movement.walkable(target->fine_col, target->fine_row)) {
        // Who may walk in. 0x4D6E40 phase 1
        // takes this branch only when the target's cell is type 1..11
        // (0x6064C0) AND is the hunter's own cell, and the pursuit goal 6
        // (0x5DE990) brings him to an indoor man's cell at once only
        // when (0x5DF4C0 the same: the twin a gang hunter runs)
        //   (i)   the hunter is police or of no gang (the `v45 == 15` arm), or
        //         the target is no gang person (0x712D30: class outside 26..31);
        //   (ii)  the target is class 30, his gang's leader;
        //   (iii) the target is class 28 with +0x150 bit 0, a building's
        //         occupier (the recode's stationed runner of his cell);
        //   (iv)  the target is gangless and not class 29;
        //   (v)   one of the hunter's gang slotted him within the last 166
        //         person ticks (person +0x5C + gang = Entity::seen_cooldown,
        //         written at the same store 0x6F66E0 -> vt+0x98).
        // Any other gang person (an accountant, a lawyer, a lieutenant, a hood
        // who keeps indoors) puts the goal in its search phase,
        // which kill_search ports: bar to bar (0x4E2130 ->
        // 0x60B950, type-3 cells whose vt+0x12C is 57 or 91), asking about him
        // there (0x4E1F00); a lead, the gang's sighting or standing in his cell
        // moves it to phase 2. The test runs here once, at entry, as phase 0
        // runs it. The walk once granted stands (phase 2), as retail's goal
        // keeps the cell it stored; a hunter who has had the man in range and
        // sight on the street (phases 2 / 3 below, retail's order +0x20 > 0)
        // follows him in. Before, any hunter walked to any indoor man's doorstep
        // and fought the house: task 58's weekly Kill on the accountant cost an
        // idle human's HQ four to twenty men where retail's three runs lose
        // one in eleven gang-weeks, and a gang's Kill on its own accountant or
        // lawyer (retail plants both: 0x73ED70, 0x73F0F0 have no self test)
        // landed, where retail's accountants stand to week 12.
        if (o.phase() == 1) {
            // (2) (S35.1): 0x5DF4C0 (0x5DE990 the
            // same) runs ahead of the phase switch on every call: a hunter whose cell is the
            // man's cell (+4 / +6 against the man's +4 / +6) in a building (0x4080C6 =
            // 0x6064C0) sets the goal's phase 4 at once, whatever the walk-in cases say. C15
            // saw it: g2's hunter 19296 started in his accountant's own HQ cell, the goal went
            // to phase 4 on its first call and the executor ran 1 -> 3 -> 4 -> 2 -> 3, done.
            // The recode's phase 2 meets him there (chase_target's range 0) and resolves the
            // entry.
            const bool same_cell = e.fine_col == target->fine_col &&
                                   e.fine_row == target->fine_row;
            bool straight = is_police_tag(e) || e.gang < 0 || kill_place_known(world_, *target, ti1);
            if (e.gang >= 0 && e.gang < kMaxGangs &&
                target->seen_cooldown[static_cast<std::size_t>(e.gang)] != 0)
                straight = true;
            if (same_cell && !straight)
                sim_log("kill: g%d #%zu walks in from #%u's own cell (%u,%u) (0x5DF4C0 L123-L135)",
                        e.gang, s.entity_index, ti1, static_cast<unsigned>(e.fine_col),
                        static_cast<unsigned>(e.fine_row));
            straight = straight || same_cell;
            if (!straight) {
                sim_log("kill: g%d #%zu searches for tag-%u #%u (0x5DF4C0 phase 1)", e.gang,
                        s.entity_index, static_cast<unsigned>(target->raw_tag), ti1);
                // Phase 1, the search (L215). It never ends by itself: the
                // weekly reset 0x460300 deletes the order unreported (S18 /
                // C9: World::run_weekly_crew_morale clears the queue), so the debrief
                // 0x49B700 never reaches its 0x1A arm. No feedback here.
                o.set_phase(kOrderPhaseKillSearch);
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                s.wait_ticks = 0;   // B: the search's Stop(80) counter starts clean
                s.chase_col = s.chase_row = 0xFFFF;   // no walk point yet
                return false;
            }
            o.set_phase(2);
        }
        // A street target can duck indoors while the hunter is still on
        // approach. Let chase_target use the distance to the nearest
        // pavement, including block centres where it is two cells out.
        const int approach = e.week_order_mode == kModeStreetOrder ? 0 : 2;
        if (!chase_target(s, e, *target, movement, approach, hunt)) {
            // A gang hunter keeps trying (the goal orders the walk again, 0x5DF4C0);
            // the stall counter is the police stand-ins' recode completion.
            // A live walk leg never times out; only STALLED ticks count
            // (no path to any doorstep = sealed interior).
            const bool stalled =
                !s.leg_active || movement.goto_done(s.entity_index);
            if (!hunt && stalled && ++s.wait_ticks > 600) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                o.set_phase(4);
                return true;
            }
            return false;   // still walking in
        }
        // Round 12: the walk-in arm of phase 1 reads vt+0xD0 (L330) before 0x609F40 /
        // 0x4DD1B0 and the entry; closed: LABEL_85, the order kept in its phase.
        if (!gate_ph1(s, e, o)) return false;
        // 0x4D6E40 phase 3 (@0x4D7930) sets phase 4, then enters.
        o.set_phase(kOrderPhaseKillStrike);
        return resolve_enter_building(s, e, o, *target, entities, rng);
    }

    // Weapon kit (police stat weapon / armory pick). SHOOT-ANIM: the shoot
    // goal's phases (shoot_goal, 0x6F22D0 case 3): in the hit table's reach with line of
    // sight (vt+0xC0) he stops, draws, aims and fires; the roll runs once per fire cycle.
    // After a shot out of the weapon's reach he runs at the man (phase 4) for the +13
    // count before he stops again. The approach keeps pursuing on a failed line (Shoot
    // ph0 drops the target on it @0x6F22D0 ln 732-737; the recode closes until the ray
    // clears).
    const ShooterKit kit = shooter_kit(e);
    const int chase_range = kit.chase;
    const int range = range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                  target->fine_col, target->fine_row,
                                  target->sub_x, target->sub_y);
    const bool los = los_between(e, *target);
    // Lane gapsquad: the Kill's pursuit is the tail goal pushed with a == 3 (0x4D6E40 L249 /
    // L251), and it pops for the shoot only when his vt+0xC4 holds (0x5DF4C0): for a
    // gangster leader 0x4E1D30, he can shoot and his armed men outvote the ones who cannot
    // (squad_strong_c4). While the test fails the tail stays on and walks him on at the man
    // (the LABEL_81 walk) with no shoot goal under it (its +13 count is a fresh
    // goal's 0). A man alone takes the shoot goal's own gate as before (0x4E1D30 with an empty
    // +0x114 list is his vt+0xC0 at the point). 0x5DF4C0
    // tests the tail. Phase 4 already has goal 3 on top and steps itself.
    const int kcls = person_class(e, static_cast<std::uint32_t>(s.entity_index) + 1,
                                  world_.gang_command);
    const int kph = goal_phase(s);
    const bool tail_holds = !e.squad.empty() && (kcls == 28 || kcls == 31) &&
                            kph == 0 &&
                            !squad_strong_c4(e, *target, entities.all());
    ShootStep step = ShootStep::Run;
    if (tail_holds) {
        shoot_pin(s, movement, false);
        s.fire_cooldown = 0;
    } else {
        // 0x4D6E40 temporarily changes the host kind to
        // 3. 0x568870 pushes 0x5658B0, copying the target
        // into +8. Restore kind 26 and keep its +28 unchanged.
        if (hunt && world_.shoot_pick && world_.shoot_sight &&
            (kcls == 28 || kcls == 29 || kcls == 31) &&
            (kph != 0 || shoot_reach(s, e, *target))) {
            s.kill_shot1 = ti1;
            s.leg_active = false;
            movement.cancel_goto(s.entity_index);
            if (s.goal_fresh) shoot_refresh(s, e, target, movement, rng);
            s.goal_fresh = false;
            o.set_phase(3);
            return false;
        }
        s.goal_fresh = false;
        step = shoot_goal(s, e, *target, ti1, movement, entities, rng, true);
        if (step == ShootStep::Popped) {
            // 4d: a blocked step with no other pick ends the goal (0x516A70 case 4 the 0x404EB2 arm);
            // the Kill's tail pursues him again.
            s.goal_phase = 0;
            s.fire_cooldown = 0;
            shoot_pin(s, movement, false);
            step = ShootStep::Run;
        }
    }
    if (step == ShootStep::Killed) {
        // The strike killed him — ph2's dead check runs the
        // cascade at 200 (@0x4D78C0).
        person_cascade(world_, e.gang, 200, *target, o);
        o.set_phase(4);   // kill confirmed — complete (the put-away plays first)
        return true;
    }
    if (step == ShootStep::Busy) {
        o.set_phase(3);   // strike window
        s.leg_active = false;
        return false;
    }
    if (range > chase_range || !los || tail_holds) {
        if (o.phase() == 3) o.set_phase(2);   // target broke off: re-approach
        // Pursue: (re)path toward the target's cell (or its pavement anchor
        // when the target is inside a building). Re-plan when the target has
        // drifted >= 2 cells from the leg's goal (tail_goal periodic re-eval).
        const int drift =
            std::max(std::abs(static_cast<int>(target->fine_col) - s.chase_col),
                     std::abs(static_cast<int>(target->fine_row) - s.chase_row));
        // The walk to him gave up (eight failed plans, MovementSystem::
        // pick_directed_step: no route to where he stands): the approach fails
        // and the order ends, as the interior branch above does (0x4D6E40's
        // approach-fail completion). Without this the leg was ordered again
        // every time it gave up: the Kill never ended on a man who could not
        // be reached, and each such hunter spent a walker's plan every tick,
        // so the men behind him in agent order never moved.
        // A gang hunter orders the walk again (0x5DF4C0 LABEL_158).
        if (!hunt && s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
            !movement.goto_arrived(s.entity_index)) {
            s.leg_active = false;
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            o.set_phase(4);
            return true;
        }
        if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
            int tc = target->fine_col, tr = target->fine_row;
            if (!movement.walkable(tc, tr)) {
                bool found = false;
                for (int radius = 1; radius <= 2 && !found; ++radius) {
                    for (int dy = -radius; dy <= radius && !found; ++dy) {
                        for (int dx = -radius; dx <= radius && !found; ++dx) {
                            const int mm = std::max(dx < 0 ? -dx : dx,
                                                    dy < 0 ? -dy : dy);
                            if (mm != radius) continue;
                            if (movement.walkable(target->fine_col + dx,
                                                  target->fine_row + dy)) {
                                tc = target->fine_col + dx;
                                tr = target->fine_row + dy;
                                found = true;
                            }
                        }
                    }
                }
                if (!found) return false;   // sealed; keep waiting
                // S39: Kill's goal 6 routes to him through 0x407068 = 0x564060
                // (0x5DF4C0): a built cell's door point (walk_to_door).
                walk_to_door(movement, target->fine_col, target->fine_row, tc, tr);
            }
            movement.ensure_agent(s.entity_index);
            if (!movement.order_goto(s.entity_index, tc, tr))
                return !hunt;   // shooter cannot move (indoors, sealed); a gang hunter tries again
            // S32: the pursuit runs. Kill's goal 6 walks to the target with
            // speed byte 1 (Run): 0x5DF4C0 L215 / L241 / L257 / L274 / L298 / L310 / L326 / L333
            // L479 pass 1 to 0x407068 = 0x564060, which hands it to 0x565120 as the Walk
            // goals' +0x10 speed byte (L135, L194, L256, L315); its twin 0x5DE990 calls
            // 0x5E03A0(pos, 1) -> 0x407068(..., 1, 0). Only 0x5DF4C0 L155 (back from mode 4)
            // walks.
            if (tc == target->fine_col && tr == target->fine_row)
                movement.set_dest_sub(s.entity_index, target->sub_x, target->sub_y);
            movement.set_run(s.entity_index, true);
            s.leg_active = true;
            s.chase_col = target->fine_col;
            s.chase_row = target->fine_row;
            reset_pursuit_walk(s, e, movement);
        }
    } else {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
    }
    return false;
}

// Enter-building ambush resolver — 0x665A90, re-read
// against the disassembly for review (2026-11):
//  * Entry power E (v100): the object at the order position (vt+0x20)
//    is a kind-2 illegal premises -> 125 when its +0x54 type is 10, else
//    115; ANY other cell (businesses included) -> 105. Then
//    E -= max(+0xB0 over the attacking side) - 32 (the max starts at 0).
//    +0xB0 is the recode's `stealth`.
//  * (capture C30): the attacking
//    side is the intruder (0x40385F on him, since his +0x54 order is set)
//    and then each live man of his +0x114 list in list order (state &
//    0x38000000 == 0, the walk ahead of LABEL_40) - his party fights too.
//  * Defenders = occupants of the order position (plus, for a kind-2
//    premises, of its +0x56 front tile — v108.rem = 2 positions). Police
//    17-20 join only on a VIOLENT intruder order (v105: current kind in
//    0x14/0x15/0x18-0x1C). Rival gangsters 28/29/31 (another gang; the
//    recode's 0xFF hires ride with them — tags 26/27/30 never defend)
//    join when the order is violent OR their 0x5A4400 resistance toward
//    the intruder's gang (ecx = the DEFENDER, @0x66615C) clears the
//    stance table {Alliance 240, Peace 200, Cease-fire 200 / 50 when the
//    intruder's block is the defender gang's turf (0x411D30 on gang
//    +0x54C), Aggression 50, War 0}; a gangless 28/31 joins on
//    resistance > 200, a gangless 29 never (@0x666173).
//  * The fight (LABEL_142 on): the head attacker against the head
//    defender until a list empties; atk = the head ATTACKER's +0xB3
//    (firearms), def = police +0x71 / gangster +0xB3;
//    `atk > rand(0) % max(1, def*E/100 + atk)` (@0x666429..0x66644F) ->
//    the DEFENDER falls (vt+0x30), else the ATTACKER does. After a fall
//    the list is walked: dead men leave it, and a man re-made (state 3,
//    a hood promoted by a head's vt+0x30) is looked up by id (0x4022FC)
//    and appended at its end. A head who falls (class 31 0x496FF0, class
//    28 0x4C7700) hands his order and team to his first live man
//    (hand_over_team). The intruder's phase 3 set phase 4 before the call
//    (@0x4D7930), so whoever holds the order when the fight ends strikes on
//    his next exec (0x4D6E40 phase 4, @0x4D794F); this resolver no longer
//    strikes (execute_kill's kOrderPhaseKillStrike arm, kill_strike).
// (lane w51carry-b): the own-gang gate (0x61FBE0), the defender's own
// resistance (0x5A4400 on him) and a 28 / 31 defender's +0x114 men are ported.
// Cell chain (carry r4, 0x665A90 read): retail scans the object at the order
// cell (the 5 x 5 block table; every cell of a building shares its one object, 0x664D50) and,
// for a kind-2 object, the one at the premises' front tile (+0x56 / +0x58), each through the
// object's occupant chain: the recode's master-cell footprint plus the front tile is that same
// set, in the chain order. REDUCTION: the fight-smoke emitter
// draws on its own stream and is not cleared at the weekly cleanup.
bool OrderSystem::resolve_enter_building(Slot& s, Entity& e, Order& o,
                                         Entity& target,
                                         EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    const auto master_of = [&](std::uint16_t c, std::uint16_t r,
                               std::uint16_t& mc, std::uint16_t& mr) {
        mc = c;
        mr = r;
        if (!world_.grid) return;
        const Cell* cell = world_.grid->at(c, r);
        if (cell && cell->master_col != 0xFFFF) {
            mc = cell->master_col;
            mr = cell->master_row;
        }
    };
    // 1a: 0x665A90. The object at the order position a3: an intruder of a real
    // gang (+0x84 & 0x1F != 15) for whom its vt+0x58(gang) holds goes to LABEL_15, no fight and
    // no emitter. vt+0x58 = 0x4088B9 -> 0x61FBE0 (+0x07 in 1..10, the occupier vt+0xA8 a class
    // 28..31 person of the gang: Cell::runner_gang); a part cell (class 0x781260) forwards it to
    // its master (0x6B7AB0). He enters his own gang's building unopposed.
    if (world_.grid && e.gang >= 0 && e.gang < kMaxGangs) {
        const Cell* at = world_.grid->at(target.fine_col, target.fine_row);
        if (at && at->cls == CellClass::BusinessB &&
            (at->master_col != 0xFFFF || at->master_row != 0xFFFF))
            at = world_.grid->at(at->master_col, at->master_row);
        if (at && at->kind_code >= 1 && at->kind_code <= 10 && at->runner_gang == e.gang)
            return false;
    }
    // Building anchor: the target cell's master resolution.
    std::uint16_t mcol, mrow;
    master_of(target.fine_col, target.fine_row, mcol, mrow);
    const Cell* master = world_.grid ? world_.grid->at(mcol, mrow) : nullptr;
    // Kind-2 premises object at the order position. Baked type-2 cells are
    // exactly retail's kind-2 slot objects; a runtime SetUpBusiness
    // install rides on its front business cell in the recode (retail
    // allocates a separate kind-2 slot), so a
    // premises-carrying master counts too. Type 4 (the 0x7C derived slot
    // class) is not kind 2.
    const bool kind2 =
        master && (master->type == 2 ||
                   (master->premises.has_value() && master->type != 4));
    int entry = 105;
    if (kind2)
        entry = (master->premises && master->premises->ill_type == 10) ? 125
                                                                      : 115;
    // The attacking list (0x40385F): the intruder, then
    // his live +0x114 men in list order.
    std::vector<std::size_t> attackers;
    attackers.push_back(s.entity_index);
    int stealth_max = e.stealth;
    for (const std::uint32_t m1 : e.squad) {
        if (m1 == 0 || m1 > all.size() || m1 - 1 == s.entity_index) continue;
        const Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.alive) continue;   // Life state only
        if (std::find(attackers.begin(), attackers.end(), m1 - 1) != attackers.end())
            continue;
        attackers.push_back(m1 - 1);
        stealth_max = std::max(stealth_max, static_cast<int>(m.stealth));
    }
    // Notoriety: E -= max(stealth over the attacking side) - 32.
    entry -= stealth_max - 32;
    // Second defender position: the premises' front tile (+0x56).
    bool has_front = false;
    std::uint16_t fcol = 0, frow = 0;
    if (kind2 && master->premises && master->premises->tile_col != 0xFFFF) {
        master_of(master->premises->tile_col, master->premises->tile_row,
                  fcol, frow);
        has_front = fcol != mcol || frow != mrow;
    }
    // v105: the intruder's current order is violent.
    const auto k = static_cast<std::uint8_t>(o.kind);
    const bool violent = k == 0x14 || k == 0x15 || (k >= 0x18 && k <= 0x1C);
    const int atk_gang = e.gang;

    // The defending list (the collector between LABEL_40 and LABEL_142).
    const auto defends = [&](std::size_t i) {
        const Entity& d = all[i];
        if (d.kind != EntityKind::Person) return false;
        if (std::find(attackers.begin(), attackers.end(), i) != attackers.end())
            return false;
        // Stage 3: 0x665A90 tests the defenders' life state
        // (+0x24 & 0x38000000) alone; a command held standing defends.
        if (!d.alive || !d.on_map() || d.custody || (d.arrested && !d.held_standing))
            return false;
        std::uint16_t ac, ar;
        master_of(d.fine_col, d.fine_row, ac, ar);
        const bool inside = (ac == mcol && ar == mrow) ||
                            (has_front && ac == fcol && ar == frow);
        if (!inside) return false;   // not at either defended position
        if (is_police_tag(d)) {
            // 0x665A90: a class 17 / 19 joins when violent, alive and
            // +0x88 == 0 (a squad member joins through his head, below): a class-18
            // head joins when violent and brings his members.
            if (!violent) return false;
            // 0x665A90: agents listed under their detail have
            // +0x88 set. Their placement does not yield a second entry.
            if (d.raw_tag == 19 && world_.justice)
                for (const auto& detail : world_.justice->fbi().details)
                    if (detail.bodies.size() > 1 &&
                        std::find(detail.bodies.begin() + 1, detail.bodies.end(), i + 1) !=
                            detail.bodies.end()) return false;
            return !((d.raw_tag == 17 || d.raw_tag == 19) && d.squad_index1 != 0);
        }
        if (d.raw_tag != 28 && d.raw_tag != 29 && d.raw_tag != 31 &&
            d.source_section != 0xFF)
            return false;   // civilians/specialists never defend (0x665A90)
        // Own side: the literal gang-code compare (@0x6660BA).
        if (d.gang == atk_gang) return false;
        // The collector takes classes 0x1C / 0x1D / 0x1F only: a gang's leader
        // is its class-30 command object and never defends. The recode spawns
        // him with tag 31 (the s6-9 stream's kind-30 record), so he is named
        // here.
        if (world_.gang_command && d.gang >= 0 && d.gang < kMaxGangs &&
            (*world_.gang_command)[static_cast<std::size_t>(d.gang)] == i + 1)
            return false;
        if (violent) return true;
        // The DEFENDER's own resistance toward the intruder's gang, 0x5A4400 with ecx =
        // the defender (@0x66615C-@0x666161): (h[g] - f[g] + 256) >> 1, 128 for g >= 4.
        const int resistance = person_resistance(d, atk_gang);
        if (d.gang < 0 || !world_.gangs ||
            static_cast<std::size_t>(d.gang) >= world_.gangs->size())
            return d.raw_tag != 29 && resistance > 200;
        if (atk_gang < 0 || atk_gang >= kMaxGangs) return false;
        const GangDef& dg = (*world_.gangs)[static_cast<std::size_t>(d.gang)];
        const std::uint8_t st = dg.stance[static_cast<std::size_t>(atk_gang)];
        // Cease-fire: 50 when the INTRUDER stands on the
        // defender gang's turf (0x411D30 on its +0x54C
        // own-territory block bitmap = block claim > 0).
        bool on_turf = false;
        if (world_.grid && d.gang < kMaxGangs)
            if (const auto* bc = world_.grid->block_claims(e.fine_col / 5u, e.fine_row / 5u))
                on_turf = (*bc)[static_cast<std::size_t>(d.gang)] > 0;
        const int threshold = st == kStanceAlliance     ? 240
                              : st == kStancePeace      ? 200
                              : st == kStanceCeaseFire  ? (on_turf ? 50 : 200)
                              : st == kStanceAggression ? 50
                                                        : 0;   // War
        return resistance > threshold;
    };
    std::vector<std::size_t> chain;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (defends(i)) chain.push_back(i);
    // 0x665A90 collects the defenders walking the building's occupant chain (f.299
    // @0x665E89 first, f.499 @0x666348 next): newest placement first, so the head defender
    // fights first.
    entities.chain_sort(chain);
    // 0x665A90 /282-306: finish the order object's chain
    // before advancing one Pos6 to the front. Keep each chain's order.
    if (has_front)
        std::stable_partition(chain.begin(), chain.end(), [&](std::size_t i) {
            std::uint16_t col, row;
            master_of(all[i].fine_col, all[i].fine_row, col, row);
            return col == mcol && row == mrow;
        });
    // The appends are 0x408DC8 = 0x434660 (add-if-absent): each chain man in turn, and right
    // after him the men he brings, wherever they stand.
    std::vector<std::size_t> defenders;
    const auto add_def = [&](std::size_t m) {
        if (std::find(attackers.begin(), attackers.end(), m) != attackers.end()) return;
        if (std::find(defenders.begin(), defenders.end(), m) != defenders.end()) return;
        defenders.push_back(m);
    };
    for (const std::size_t d : chain) {
        add_def(d);
        const auto d1 = static_cast<std::uint32_t>(d) + 1;
        if (all[d].raw_tag == 18) {
            // 0x665A90: follow +0x98 in list order.
            if (world_.police_squad_members) {
                for (const auto id : world_.police_squad_members(d))
                    if (id && id <= all.size() && all[id - 1].alive) add_def(id - 1);
            } else {
                for (std::size_t m = 0; m < all.size(); ++m)
                    if (all[m].squad_index1 == d1 && all[m].alive) add_def(m);
            }
            continue;
        }
        if (all[d].raw_tag == 20 && world_.justice) {
            // 0x665A90: the +0x94 list follows a violent entry's
            // detail. bodies[0] is the head, then one body per agent.
            for (const auto& detail : world_.justice->fbi().details) {
                if (detail.bodies.empty() || detail.bodies.front() != d1) continue;
                for (const auto id : detail.bodies)
                    if (id && id <= all.size() && all[id - 1].alive) add_def(id - 1);
                break;
            }
            continue;
        }
        // 0x665A90, a class-28 / 31 defender brings every man of HIS +0x114
        // list (guard +0x130, iterator +0x11C) whose state +0x24 & 0x38000000 is 0, wherever he
        // stands. Class 29 brings nobody.
        const int dcls = person_class(all[d], d1, world_.gang_command);
        if (dcls != 28 && dcls != 31) continue;
        for (const std::uint32_t m1 : all[d].squad) {
            if (m1 == 0 || m1 > all.size()) continue;
            const Entity& me = all[m1 - 1];
            if (me.kind != EntityKind::Person || !me.alive || !me.on_map() || me.custody ||
                (me.arrested && !me.held_standing) || me.burning)
                continue;
            add_def(m1 - 1);
        }
    }
    // A man re-made by a head's vt+0x30 (a hood promoted: state 3 on the old
    // record) is found again by id and goes to the end of his list.
    const auto requeue = [](std::vector<std::size_t>& list, std::size_t i) {
        const auto it = std::find(list.begin(), list.end(), i);
        if (it == list.end()) return;
        list.erase(it);
        list.push_back(i);
    };

    std::size_t holder = s.entity_index;   // who holds the order now
    int rounds = 0;   // v103 (++ per head-vs-head round)
    while (!attackers.empty() && !defenders.empty()) {
        const std::size_t ai = attackers.front();
        const std::size_t di = defenders.front();
        Entity& a = all[ai];
        Entity& d = all[di];
        const int atk_skill = a.firearms;   // the head attacker's +0xB3
        const int def_skill = is_police_tag(d) ? static_cast<int>(d.police_stats[1])   // +0x71
                                               : static_cast<int>(d.firearms);         // +0xB3
        // The fight roll: the head attacker's firearms against the pooled
        // denominator — a win drops the defender, a loss the attacker.
        int denom = def_skill * entry / 100 + atk_skill;
        if (denom <= 0) denom = 1;
        ++rounds;
        const int roll = static_cast<int>(
            rng.next_u32() % static_cast<std::uint32_t>(denom));
        if (!(atk_skill > roll)) {
            attackers.erase(attackers.begin());
            if (world_.telemetry) {
                sim_log("kill: g%d tag-%u (%u) ambushed entering (%u,%u) — "
                        "defender g%d tag-%u (%u); atk %d def %d E %d, src %u",
                        atk_gang, a.raw_tag, static_cast<unsigned>(ai) + 1u, mcol, mrow,
                        d.gang, d.raw_tag, static_cast<unsigned>(di) + 1u, atk_skill,
                        def_skill, entry, static_cast<unsigned>(a.source_section));
            }
            // No credit and no +33 here - 0x665A90 makes no
            // 0x40524A / 0x6DF6E0 call.
            // The attacker's Die (0x665A90 L917): the counter, the team arm, the gun and
            // the fall are inside it; Msg_Dead and the record come at the fall's end.
            std::size_t heir = SIZE_MAX;
            bool promoted = false;
            die(ai, entities, rng, 0, 0, &heir, &promoted);
            if (heir != SIZE_MAX) {
                if (ai == holder) holder = heir;
                if (promoted) requeue(attackers, heir);
            }
        } else {
            defenders.erase(defenders.begin());
            if (world_.telemetry) {
                sim_log("kill: g%d tag-%u (%u) cut down defender g%d tag-%u (%u) at "
                        "(%u,%u); atk %d def %d E %d, src %u",
                        atk_gang, a.raw_tag, static_cast<unsigned>(ai) + 1u, d.gang,
                        d.raw_tag, static_cast<unsigned>(di) + 1u, mcol, mrow, atk_skill,
                        def_skill, entry, static_cast<unsigned>(a.source_section));
            }
            // The defender's Die (0x665A90 L698).
            std::size_t heir = SIZE_MAX;
            bool promoted = false;
            die(di, entities, rng, 0, 0, &heir, &promoted);
            if (heir != SIZE_MAX && promoted) requeue(defenders, heir);
        }
    }
    // A fight with any round spawns the 0x672540 emitter (count =
    // rounds) into city+0x184 at the order position (@LABEL_271); the
    // 0x6725A0 stepper voices it (step_fight_emitters).
    if (rounds > 0) add_fight_emitter(rounds, target.fine_col, target.fine_row,
                                      target.sub_x, target.sub_y);
    if (!e.alive) {
        // The intruder fell: his order ends with him. A man of his who took it
        // over (0x4C8450's copy, at the strike phase) strikes on his own exec.
        if (holder != s.entity_index)
            sim_log("kill: g%d (%u) holds the order of fallen (%u) at the strike phase "
                    "(0x665A90 -> 0x496FF0 / 0x4C7700 -> 0x4C8450)",
                    atk_gang, static_cast<unsigned>(holder) + 1u,
                    static_cast<unsigned>(s.entity_index) + 1u);
        o.set_phase(4);
        return true;
    }
    // The intruder outlived every defender (or none joined): he strikes on
    // his next exec (0x4D6E40 phase 4).
    return false;
}

// (capture C30): a head's fall hands
// his order and his team on - the team arm of the class-31 vt+0x30 0x496FF0
// and of the class-28 0x4C7700. The first man of his +0x114 list with state &
// 0x38000000 == 0 is the heir (life state alone, a held man qualifies, @0x49720D); a hood (class 29) is re-made a class-28 head
// (0x4D9C20 / 0x6F8A70: class 28, +0xBC := 0; the recode keeps the entity, the
// meetings' re-class convention) and loses his own order. 0x4C8450 (@0x49749B,
// ecx = the heir) then copies the fallen head's current order over the heir's
// (0x567220: every field and the flag bits, the phase among them; a new order
// through 0x568CF0 when the heir has none; nothing when the head had none) and
// his pending list over the heir's (0x569660 on +0x88). Every other man of the
// list joins the heir's +0x114 with +0xBC := the heir (@0x497652 / @0x497661).
// The heir's own +0xBC is not written for a class-28 heir. Returns the heir's
// entity index, SIZE_MAX when there is none (the head had no live man; the dead
// men then go to his +0x1A0 team list, @0x49778C: A, crew link := the fallen man).
// The fallen man stays on his gang's lists with his team (the Die writes no gang
// list) until his weekly releases them (World::release_dead_heads).
// Not ported: the head's +0x154 group and his +0x68 seat object moving to the
// heir (the recode's riders are DrivingSystem's). The callers: the 0x665A90 port,
// the strike, the released shot, the burning run's end and the fire tick's Dies
// (head_fell).
std::size_t OrderSystem::hand_over_team(std::size_t dead_index, EntityStore& entities,
                                        bool* promoted) {
    auto& all = entities.all_mutable();
    if (promoted) *promoted = false;
    if (dead_index >= all.size()) return SIZE_MAX;
    Entity& head = all[dead_index];
    const auto head1 = static_cast<std::uint32_t>(dead_index) + 1;
    const int cls = person_class(head, head1, world_.gang_command);
    // (A): the class-28 Die 0x4C7700 (@0x4C7756-@0x4C77AF), ahead of its team
    // arm: a posted man (+0x150 bit 0) whose cell (his +0x3E / +0x3F, type 1..11) has him as
    // occupier hands it to his command, `vt+0xAC(+0x74)`, and clears the bit - the gang keeps the
    // business, hosted (0x525710's class-30 arm), and the rollover's 0x626DC0 books its cost to
    // the command. The class-31 Die 0x496FF0 has no such arm. (lane DSP1): a rank-29 man a
    // cell names as its runner stands for class 28, as in release_gang_member. The guard (his own
    // gang's cell or premises) is the release's; a second call finds no cell naming him.
    if (world_.grid && head.gang >= 0 && (cls == 28 || head.raw_tag == 29))
        for (Cell& c : world_.grid->cells_mutable()) {
            if (c.runner_entity != head1) continue;
            c.runner_entity = 0;
            const bool ours = c.runner_gang == head.gang ||
                              (c.premises && c.premises->owner_gang == head.gang);
            if (c.type >= 1 && c.type <= 11 && ours)
                set_gang_host(*world_.grid, c, head.gang);
        }
    if (cls != 28 && cls != 31) return SIZE_MAX;
    std::size_t heir = SIZE_MAX;
    for (const std::uint32_t m1 : head.squad) {
        if (m1 == 0 || m1 > all.size() || m1 == head1) continue;
        const Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.alive) continue;   // Life state only
        heir = m1 - 1;
        break;
    }
    if (heir == SIZE_MAX) {
        // (A), the no-heir arm of 0x496FF0 (@0x497785-@0x49778C) and 0x4C7700
        // (@0x4C7CA9-@0x4C7D2A): each man leaves +0x114 (0x4A1740) for the fallen man's +0x1A0
        // (class 31) or his team's +0x1A0 (class 28, only when his +0xC0 is set; else the walk is
        // skipped and the men stay on his +0x114), +0xBC untouched. A faction-15 man of a class-28
        // head goes to city +0x1C4, which the recode does not keep (he is a body the rollover
        // destroys): crew link 0. Every man here has a nonzero life state (the heir test took
        // the first state-0 man).
        std::uint32_t to = 0;
        bool move = false;
        if (cls == 31) {
            to = head1;
            move = true;
        } else if (head.crew_leader_index1 != 0) {
            to = head.crew_leader_index1;
            move = true;
        }
        if (move) {
            for (const std::uint32_t m1 : head.squad) {
                if (m1 == 0 || m1 > all.size() || m1 == head1) continue;
                Entity& m = all[m1 - 1];
                m.squad_leader1 = 0;
                m.crew_leader_index1 = (cls == 28 && m.gang < 0) ? 0 : to;
            }
            head.squad.clear();
            head.squad_released = false;
        }
        return SIZE_MAX;
    }
    Entity& h = all[heir];
    const auto heir1 = static_cast<std::uint32_t>(heir) + 1;
    Slot* hs = slot_for(heir);
    const Slot* ds = slot_for(dead_index);
    const bool new_head = h.raw_tag == 29;
    if (new_head) {   // 0x4D9C20: a hood becomes a class-28 head
        h.raw_tag = 28;
        h.type_index = 28;
        h.head_index1 = 0;
        if (promoted) *promoted = true;
        if (hs) reset_slot(*hs);   // the re-made record's +0x54 is deleted
    }
    if (hs) {
        std::optional<Order> cur;
        if (ds && ds->q.has_current()) cur = *ds->q.current();
        else if (hs->q.has_current()) cur = *hs->q.current();
        std::vector<Order> pend;
        if (ds)
            for (const Order& p : ds->q.pending()) pend.push_back(p);
        reset_slot(*hs);
        if (cur) hs->q.assign(*cur);
        for (const Order& p : pend) hs->q.assign(p);
    }
    // The heir takes the dead head's +0x154 when he had one (class 28: 0x4C7700
    // class 31: 0x496FF0), then the head's := 0 (0x496FF0 L583).
    if (head.car_slot1 != 0) h.car_slot1 = head.car_slot1;
    head.car_slot1 = 0;
    // The team moves to the heir.
    std::vector<std::uint32_t> men = std::move(head.squad);
    {
        // 0x4C7700 @0x4C7B13-@0x4C7BF3: each man of the fallen head's +0x114, in that list's order, goes on the
        // tail of the heir's (gaps1to1 r15).
        const std::vector<std::uint32_t> lst = crew_by_link(all, head1);
        std::stable_sort(men.begin(), men.end(), [&](std::uint32_t a, std::uint32_t b) {
            const auto ra = std::find(lst.begin(), lst.end(), a) - lst.begin();
            const auto rb = std::find(lst.begin(), lst.end(), b) - lst.begin();
            return ra < rb;
        });
    }
    head.squad.clear();
    head.squad_released = false;
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size() || m1 == heir1 || m1 == head1) continue;
        Entity& m = all[m1 - 1];
        m.squad_leader1 = heir1;
        link_head(all, m1 - 1, heir1);
        if (std::find(h.squad.begin(), h.squad.end(), m1) == h.squad.end())
            h.squad.push_back(m1);
    }
    // The heir joins a +0x1C0 head list with 0x45C970 (the
    // unique append, thunk 0x408BA7): a class-31 Die puts him on the fallen man's own
    // +0x1C0 (0x496FF0 @0x497714-@0x49771E, ecx = esi + 0x1C0), a class-28 Die on his
    // team's (0x4C7700 @0x4C7C76-@0x4C7C86, ecx = [esi+0xC0] + 0x1C0). The recode's
    // +0x1C0 heads are the rank-28 class-28 men whose crew link names the lieutenant, so
    // the heir's crew link is that list's owner; the men keep theirs (the Die writes only
    // their +0xBC). The fallen lieutenant's weekly then releases the heir with the rest of
    // his team (World::release_dead_heads). CHOICES: only a class-28 heir is re-linked (a
    // class-31 man in the squad keeps his own +0xFC place); a class-28 head with no team
    // (crew link 0, where retail's null +0xC0 would fault) leaves the heir's link alone.
    if (person_class(h, heir1, world_.gang_command) == 28) {
        const auto old_team = h.crew_leader_index1;
        if (cls == 31)
            h.crew_leader_index1 = head1;
        else if (head.crew_leader_index1 != 0 && head.crew_leader_index1 != heir1)
            h.crew_leader_index1 = head.crew_leader_index1;
        // The unique append leaves an existing head on the same list in place.
        if (new_head || h.crew_leader_index1 != old_team) append_team_head(all, h);
    }
    // The heir runs the order himself now (no longer a member); retail's gather
    // gate sits in the execs' phases 0 / 1 only, so a copy past them is not held
    // for the team (hold_for_squad's release).
    h.squad_leader1 = 0;
    h.squad_released = true;
    if (hs) hs->squad_gen = hs->q.generation();
    if (world_.telemetry)
        sim_log("kill: g%d tag-%u (%u) takes the order and team of fallen (%u) (%zu men; "
                "0x496FF0 / 0x4C7700 -> 0x4C8450)",
                h.gang, static_cast<unsigned>(h.raw_tag), static_cast<unsigned>(heir1),
                static_cast<unsigned>(head1), h.squad.size());
    return heir;
}

// 0x4D6E40 phase 4 (person arm, @0x4D7947): the strike
// 0x4E0220 (thunk 0x408C2E) on the target wherever he is - the NoPlease bark
// rand % 3 + 45 at the striker, the target's vt+0x30, the crime report vt+0x144
// (0x4DB700), the ricochet - then phase 2 (@0x4D78C0): the target's state is
// set (dead, or already held), so the order is done and the cascade runs at 200
// (0x4DE430). The recode runs phase 2 in the same call, as the street arm does.
bool OrderSystem::kill_strike(Slot& s, Entity& e, Order& o, Entity& target,
                              std::uint32_t target_index1, EntityStore& entities,
                              IRng& rng) {
    const int atk_gang = e.gang;
    // Sound_PlayCombatOneShot cat 6 (ricochet 45) at the striker,
    // after the local-gang NoPlease bark rand%3+45.
    push_combat_cue(6, e, s.entity_index, /*bark=*/true);
    // 0x4E0220 calls the target's vt+0x30 with no test of its
    // own (@0x4E0288), and every person Die takes a live or a burning man: the gate
    // `state & 0x38000000` is 0 or 0x20000000 (class 31 0x496FF0, class 28
    // 0x4C7700, the hood 0x4C0150, the base 0x5DB940). A held man
    // (custody) or one already falling / dead is refused by the gate.
    // The strike books nothing itself - the Die is OrderSystem::die (the kill counted,
    // the class dispatch, the team arm, the gun, the fall); Msg_Dead and the death-book record
    // come at the fall's end (fall_ended) or, for the command / a lieutenant, inside the Die.
    // Retail runs the Die (@0x4E0288) before the crime report vt+0x144, as here.
    if ((target.alive || target.burning) && !target.custody) {
        if (world_.telemetry) {
            std::uint16_t mc = target.fine_col, mr = target.fine_row;
            if (world_.grid)
                if (const Cell* c = world_.grid->at(mc, mr); c && c->master_col != 0xFFFF) {
                    mc = c->master_col;
                    mr = c->master_row;
                }
            sim_log("kill: g%d tag-%u (%u) struck%s g%d tag-%u (%u) inside (%u,%u)", atk_gang,
                    e.raw_tag, static_cast<unsigned>(s.entity_index) + 1u,
                    target.burning ? " burning" : "", target.gang, target.raw_tag,
                    target_index1, mc, mr);
        }
        // No credit and no +33 - the strike 0x4E0220 runs the Die,
        // the crime report and the effect only.
        die(target_index1 - 1, entities, rng);
    }    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::KillPerson), entities,
                                   s.entity_index, target_index1, target.fine_col,
                                   target.fine_row, world_.grid, rng);
    // The target is dead — the cascade at 200 (0x4D6E40 ph2).
    person_cascade(world_, atk_gang, 200, target, o);
    o.set_phase(4);
    return true;   // kill confirmed — complete
}

// 0x438480 (skip a man with no gang; node {id, type 1, person, cell}) and
// 0x438580 (always; the cell kept unless it is a building of type 1..10 that 0x5256A0 says
// the local gang does not know). The node cell is the person's +4 / +6 at the log.
void OrderSystem::log_dead(const Entity& e, std::uint32_t index1, bool masked) {
    if (index1 == 0) return;
    if (!masked && e.gang < 0) return;
    DeadLogNode n;
    n.index1 = index1;
    n.col = static_cast<std::int16_t>(e.fine_col);
    n.row = static_cast<std::int16_t>(e.fine_row);
    if (masked && world_.grid) {
        const Cell* c = world_.grid->at(e.fine_col, e.fine_row);
        std::uint8_t humans = 0, hidden = 0;
        if (world_.gangs)
            for (std::size_t g = 0; g < world_.gangs->size() && g < kMaxGangs; ++g)
                if ((*world_.gangs)[g].human) {
                    humans |= static_cast<std::uint8_t>(1u << g);
                    if (c && !c->known_to(static_cast<int>(g))) hidden |= static_cast<std::uint8_t>(1u << g);
                }
        if (c && c->type >= 1 && c->type <= 10) {
            if ((humans & (humans - 1)) != 0) {
                n.hidden = hidden;
            } else if (hidden != 0 || humans == 0) {
                n.col = -1;
                n.row = -1;
            }
        }
    }
    dead_log_.push_back(n);
}

bool OrderSystem::death_booked(std::uint32_t index1) const {
    if (!world_.telemetry || index1 == 0) return false;
    for (const DeathNote& n : world_.telemetry->wk_death_book)
        if (n.index1 == index1) return true;
    return false;
}

// Msg_Dead's producer gates. Retail posts it into the DEAD MAN'S OWN gang's inbox
// (ecx = city+0x24D4[gang]) and never for gang 15; 0x5D2740's two sites also need 0x712D30
// (class byte 26..31). The recode models only the human inbox (World::run_telegram_builders
// drops other gangs' reports: no AI-inbox reader exists in retail), so the gang test
// here is the producer's, and the builder's human filter stands for "the inbox exists".
void OrderSystem::send_msg_dead(const Entity& e, std::uint32_t index1, bool class_gate) {
    if (index1 == 0) return;
    if (e.gang < 0) return;   // gang 15
    if (class_gate) {
        const int cls = person_class(e, index1, world_.gang_command);
        if (cls < 26 || cls > 31) return;   // 0x712D30
    }
    telegram_event(TelegramKind::Dead, index1);
}

// See the header. The Die of 0x5DB940 and its class overrides.
bool OrderSystem::die(std::size_t dead_index, EntityStore& entities, IRng& rng, int walk_dx,
                      int walk_dy, std::size_t* heir_out, bool* promoted_out, bool has_walk) {
    auto& all = entities.all_mutable();
    if (dead_index >= all.size()) return false;
    Entity& e = all[dead_index];
    if (e.kind != EntityKind::Person) return false;
    if ((!e.alive && !e.burning) || e.custody) {
        // 0x75EF50: only the lawyer's plans precede the life gate.
        if (e.raw_tag == 27 && world_.staff_die) world_.staff_die(dead_index);
        return false;
    }
    const auto index1 = static_cast<std::uint32_t>(dead_index) + 1;
    const bool was_burning = e.burning;
    // The type-1 node at the head of the Die (0x6D9C20; the class-31 fall logs
    // the same way at 0x496FF0): gate life bits 0 / 0x20000000, once per death.
    log_dead(e, index1, false);
    // The lieutenant's corpse walker (source_section 0xFD) is the same death: not counted twice.
    if (world_.telemetry && e.source_section != 0xFD) world_.telemetry->count_kill_stat();
    const int cls = person_class(e, index1, world_.gang_command);
    if (cls == kClassCommand) {
        // 0x6D9C20: type-1 log, the record unless burning, Msg_Dead, dead at once.
        if (world_.telemetry && !was_burning) world_.telemetry->file_death(index1, 2, e.fine_col, e.fine_row);
        send_msg_dead(e, index1, false);
        e.alive = false;
        e.burning = false;
        e.falling = false;
        e.action = 13;
        e.corpse_swept = true;   // off both cell chains (0x405FD3 -> 0x712810): no body drawn
        return true;
    }
    if (cls == 31) {
        // 0x496FF0: the team arm, then a class-16 corpse walker takes his place and falls (its
        // own fall end files the record under its own id), the man leaves his cell dead with
        // no fall, then type-1, Msg_Dead and the gun.
        {   const std::size_t h = hand_over_team(dead_index, entities, promoted_out);
            if (heir_out) *heir_out = h;   }
        if (world_.spawn_corpse) world_.spawn_corpse(dead_index);
        e.alive = false;
        e.burning = false;
        e.falling = false;
        e.action = 13;
        e.corpse_swept = true;   // off both cell chains (0x405FD3 -> 0x712810): the walker falls
        send_msg_dead(e, index1, false);
        if (world_.die_weapon) world_.die_weapon(dead_index);
        return true;
    }
    if (cls == 28 || cls == 29) {
        // 0x4C7700 (class 28: the heir arm, then 0x6F84B0) / 0x6F84B0 (class 29): the gun goes
        // before the fall (precede L334 -> 0x4633F0 -> 0x5DB940).
        if (cls == 28) {
            const std::size_t h = hand_over_team(dead_index, entities, promoted_out);
            if (heir_out) *heir_out = h;
        }
        if (world_.die_weapon) world_.die_weapon(dead_index);
    }
    // Lane GAPMISC: 0x4C0150 (class 26) / 0x75EF50 (class 27) run their own part, then
    // HoodBase_die 0x404881 (the drift below).
    if ((cls == 26 || cls == 27) && world_.staff_die) world_.staff_die(dead_index);
    if (!person_die_drift(e, world_.grid, walk_dx, walk_dy, rng, has_walk, die_actions_))
        return true;
    // 0x5DB940 L350, between the drift and the state write: the dying man's
    // vt+0x88(5, 2, 21, 0), the street cells' persons within 5 hear (code 21), latched (now 0).
    if (world_.die_stimulus) world_.die_stimulus(dead_index);
    return true;
}

// The fall's end. 0x6F22D0 case 4 (classes 28 / 29): animSet 12 -> type-1 + Msg_Dead,
// no record; otherwise (second pass) Msg_Dead, type-1, record (this, 2). 0x5D2740 case 4 (the
// base persons, 26 / 27, the corpse walker): class 26..31 -> type-1 + Msg_Dead, then the record
// unless animSet 12. The police and F.B.I. classes (0x516A70 case 4 / 0x425A90) file nothing.
void OrderSystem::fall_ended(const EntityStore& entities, std::size_t dead_index, bool arm12) {
    if (dead_index >= entities.size()) return;
    const Entity& d = entities.all()[dead_index];
    const auto index1 = static_cast<std::uint32_t>(dead_index) + 1u;
    if (d.raw_tag >= 17 && d.raw_tag <= 20) return;
    const int cls = person_class(d, index1, world_.gang_command);
    const bool hood = cls == 28 || cls == 29;
    send_msg_dead(d, index1, !hood);
    if (arm12 || !world_.telemetry) return;
    world_.telemetry->file_death(index1, 2, d.fine_col, d.fine_row);
    sim_log("kill: g%d tag-%u (%u) died at (%u,%u), no killer (0x5D2740 case 4 -> 0x43AB60(this, 2))",
            d.gang, d.raw_tag, index1, d.fine_col, d.fine_row);
}
// The executors' target test, +0x24 & 0x38000000 (0x4D6060 L207 / L329, 0x4D45B0 L252 / L880,
// 0x4D0060 L452, 0x4D1200 L649, the pursuit 0x5DF4C0 L62): dead, held or out of the city. A car is
// not read, so a rider at his boarding Pos (M1.2) is still the target. The recode's rider is off
// the map, so the men wait with the contact until he gets out.
static bool target_gone(const Entity* t) {
    return !t || !t->alive || t->custody || t->detached;
}

Entity* OrderSystem::find_target(const Order& o, EntityStore& entities,
                                 std::uint32_t* index1) {
    auto& all = entities.all_mutable();
    if (o.target_index1 > 0 && o.target_index1 <= all.size()) {
        if (index1) *index1 = o.target_index1;
        return &all[o.target_index1 - 1];
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].id == o.target_id && all[i].kind == EntityKind::Person) {
            if (index1) *index1 = static_cast<std::uint32_t>(i) + 1;
            return &all[i];
        }
    }
    if (index1) *index1 = 0;
    return nullptr;
}

// ---- fire-path shared pieces (reactive combat / LOS / weapons wave) --------

OrderSystem::ShooterKit OrderSystem::shooter_kit(const Entity& e) const {
    ShooterKit k;
    if (is_police_tag(e)) {
        // Police fire with the stat-quartet weapon (+0x73 @0x5168DE) and
        // firearm skill (+0x71 @0x516894). Pre-quartet cohorts (old saves)
        // default to the constable sidearm.
        const int w = e.police_stats[3];
        k.weapon = (w == 1 || w == 2 || w == 3 || w == 9 || w == 10) ? w : 9;
        k.atk_class = skill_class(e.police_stats[1]);
    } else {
        // The carried weapon +0xC4 the codes are the combat-table ids
        // (1 rifle / 2 shotgun / 3 tommy / 9 pistol / 10 twin pistols), written by the
        // dispatch arming (0x6DBFE0).
        // 4B: whatever it holds, 0 included. The hood roll 0x6F7490 L42 reads +0xC4
        // straight into 0x5A80A0 (code 0 or any code outside {1..5, 9, 10, 11}: chance 0, the
        // shot always misses with its draws made); the reach test 0x6F22D0 has no arm
        // for such a code (default v39 = 0, phase 4, weapon_chase_range); SetPhase 0x6F63F0
        // takes the anim set from it. The armory's-best-gun stand-in is gone.
        k.weapon = e.weapon;
        k.atk_class = skill_class(e.firearms);
    }
    k.chase = weapon_chase_range(k.weapon);
    k.cadence = fire_cadence_ticks(k.weapon);
    return k;
}

int OrderSystem::fire_defender_class(const Entity& target, IRng& rng, bool command) {
    // Defender switch @0x5168B3: constables (17) and FBI juniors (19)
    // defend with the ranged-dodge stat (+0x72); the field ranks 28/29/31
    // (cases 0x1C/0x1D/0x1F) with Stealth (+0xB0); everyone else —
    // civilians, sergeants (18), FBI seniors (20), accountants (26),
    // lawyers (27), the gang host (30), specialists — rolls rng()&3 + 1
    // (one RNG draw, order exact). The old port gave 26/27/30 the
    // Stealth dodge. Runtime hires carry their real class tag (29 hood /
    // 26 accountant / 27 lawyer), so no source-0xFF special case applies.
    // The jumptable @0x5168B3 lists class 30 under its default
    // case (0x5168BA); the recode's boss is raw_tag 31, so `command` names him.
    if (command) return civilian_class(rng);
    if (target.raw_tag == 17 || target.raw_tag == 19)
        return skill_class(target.police_stats[2]);
    if (target.raw_tag == 28 || target.raw_tag == 29 || target.raw_tag == 31)
        return skill_class(target.stealth);
    return civilian_class(rng);
}

int OrderSystem::cc_defender_class(const Entity& target, IRng& rng, bool command) {
    // Close-combat defender switch (0x465150 @0x4651EF): 17/19 the melee
    // byte (+0x70 >> 5) + 1, 28/29/31 (Stealth >> 3) + 1, everyone else
    // rng()&3 + 1. The old port gave the police arm to sergeants /
    // FBI seniors (18/20) and the Stealth arm to 26/27/30. The
    // jumptable @0x4651D4 sends class 30 (the boss, raw_tag 31 here) to 0x4651DB.
    if (command) return civilian_class(rng);
    if (target.raw_tag == 17 || target.raw_tag == 19)
        return (target.police_stats[0] >> 5) + 1;
    if (target.raw_tag == 28 || target.raw_tag == 29 || target.raw_tag == 31)
        return skill_class(target.stealth);
    return civilian_class(rng);
}

bool OrderSystem::los_between(const Entity& a, const Entity& b) const {
    if (!world_.grid) return true;   // gridless tests: no occlusion model
    return los_clear(*world_.grid, a.fine_col, a.fine_row, a.sub_x, a.sub_y,
                     b.fine_col, b.fine_row, b.sub_x, b.sub_y);
}

// 0x5D6B70 case 0 / 4 / 10 (05D/005D6B70.txt): the victim not the sender, not dying
// (+0x24 & 0x38000000), not running (+0x64 & 0x20000: `flee_from1`, start_flee's own gate) and
// not in goal 13 (vt+0xB0 = 0x5DE500: in_close_combat) -> vt+0xF8 = 0x5DBF30. Codes 13 / 17 / 18 /
// 19 (the close-combat notifies) are order_bout.cpp's; the others fall to the default arm.
void OrderSystem::base_person_message(const EntityStore& entities, std::size_t victim,
                                      std::size_t sender, std::uint8_t code) {
    if (code != 0 && code != 4 && code != 10) return;
    if (victim == sender) return;
    const auto& all = entities.all();
    if (victim >= all.size() || sender >= all.size()) return;
    const Entity& v = all[victim];
    if (v.kind != EntityKind::Person || !v.alive || v.burning) return;
    if (in_close_combat(victim)) return;
    flee_requests_.emplace_back(victim, sender);
}

bool OrderSystem::release_shot(Slot& s, Entity& e, const ShooterKit& kit,
                               Entity& target, std::uint32_t target_index1,
                               EntityStore& entities, IRng& rng) {
    // The under-fire notify precedes the roll (T->vt+0x5C(A, 4) @0x516877 is the FIRST
    // line of FireRoll; the hood's 0x6F7490 L22 @0x6F74A7 and the F.B.I.'s 0x425880 L22 are the
    // same call), so it runs inside the shooter's update, before the shot lands or not. The
    // victim's class answers (World::person_message: the hood arm 0x6F1DD0, the head's 0x4C9A60
    // case 4, the police arms 0x516450 / 0x745E70 / 0x4255A0 / 0x583400, the base 0x5D6B70 case 4
    // for everyone else); Msg_UnderAttack (0x401F3C) is filed inside the hood / head arms.
    // Without a World (an order-system fixture) only the base arm answers.
    if (target_index1 > 0) {
        if (world_.person_message)
            world_.person_message(target_index1 - 1, s.entity_index, 4);
        else
            base_person_message(entities, target_index1 - 1, s.entity_index, 4);
    }
    // A gang man firing on another gang's: who, and on what order (soak reads).
    if (sim_log_enabled() && e.gang >= 0 && target.gang >= 0 && e.gang != target.gang) {
        const OrderQueue* fq = queue(s.entity_index);
        const Order* fo = fq && fq->has_current() ? fq->current() : nullptr;
        sim_log("shot: g%d tag-%u (%u) at g%d tag-%u (%u) at (%u,%u), order %d phase %d "
                "flags 0x%x",
                e.gang, e.raw_tag, static_cast<unsigned>(s.entity_index) + 1u, target.gang,
                target.raw_tag, target_index1, target.fine_col, target.fine_row,
                fo ? static_cast<int>(fo->kind) : -1, fo ? fo->phase() : -1,
                fo ? static_cast<unsigned>(fo->flags) : 0u);
    }
    // SHOOT-ANIM: the roll 0x6F7490 turns nobody; the aim phase faced him (0x5D7BE0).
    if (released_shots_.size() < 256)   // The shot's audio row
        released_shots_.push_back({s.entity_index, target_index1,
                                   static_cast<std::uint8_t>(kit.weapon),
                                   e.fine_col, e.fine_row, e.sub_x, e.sub_y});
    const int range = range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                  target.fine_col, target.fine_row,
                                  target.sub_x, target.sub_y);
    const int def = fire_defender_class(
        target, rng, is_gang_command(target, target_index1, world_.gang_command));
    // 0x6F22D0 @0x6F2B8C: the victim's +0x24 & 0x38000000 read at the kill (the +33's gate).
    const bool clear = target.alive && !target.burning && !target.custody;
    if (fire_shot(*world_.combat, kit.atk_class, def, kit.weapon, range, rng) !=
        ShotResult::Killed) {
        // (0x516860 LABEL_10): a miss or a 0..2
        // wound puffs at the target's cell (0x6201F0; the draws are spent
        // even when the bounded feed is full).
        const ImpactPuff puff = spawn_impact_puff(target, rng);
        if (impact_puffs_.size() < 256) impact_puffs_.push_back(puff);
        return false;
    }
    // A shot released between two 8th-update checks still takes
    // the roll (0x6F22D0). A dying victim cannot be killed
    // or reported twice. A successful roll still takes the new pick.
    if (!clear && (!target.alive || target.burning)) return true;
    if (world_.telemetry) {
        const OrderQueue* sq = queue(s.entity_index);
        const Order* so = sq && sq->has_current() ? sq->current() : nullptr;
        sim_log("kill: g%d tag-%u shot g%d tag-%u at (%u,%u); shooter %u order %d "
                "phase %d flags 0x%x target %u, victim %u",
                e.gang, e.raw_tag, target.gang, target.raw_tag, target.fine_col,
                target.fine_row, static_cast<unsigned>(s.entity_index) + 1u,
                so ? static_cast<int>(so->kind) : -1, so ? so->phase() : -1,
                so ? static_cast<unsigned>(so->flags) : 0u, so ? so->target_index1 : 0u,
                target_index1);
    }
    // The gunfire kill's +33 (0x6F22D0 @0x6F2BE1). A police shooter (gang -1; retail's
    // 0x516A70 / FBI 0x425A90 Updates never reach 0x6F22D0) books nothing. No kill credit:
    // .
    kill_hostility_event(world_, target, clear, e.gang);
    // The shooter's Die call (0x6F22D0 @0x6F2BF6 after the +33, 0x516A70 @0x517328)
    // books nothing itself: the kill counter, a head's team arm and the gun are inside the Die,
    // Msg_Dead and the record at the fall's end (0x4C7700 / 0x496FF0 / 0x5DB940).
    if (target_index1 > 0) die(target_index1 - 1, entities, rng);
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::KillPerson),
                                   entities, s.entity_index, target_index1,
                                   target.fine_col, target.fine_row,
                                   world_.grid, rng);
    return true;
}

// ---- SHOOT-ANIM: the shoot goal's anim phases ----------------------------
// Retail's three shoot goals, all case 3 of a person Update: the hood / lieutenant / boss
// 0x6F22D0 (SetPhase 0x6F63F0), the constable 0x516A70 (SetPhase
// 0x5192D0) and the F.B.I. 0x425A90 (SetPhase 0x427810). Per update (the recode's person
// update, every other base tick; frames step by the speed byte city+0x16D8):
//   phase 0 / 4  the approach: in the hit table's reach with the line (vt+0xC0) and the
//                goal's +13 count spent -> phase 1 if the gun is not out (animSet 0 or 7),
//                else phase 2. Out of reach, +13 := 0.
//   phase 1      draw (action 6): frame += speed; at the row's end -> phase 2.
//   phase 2      aim (action 8): one facing step at the man a call (0x5D7BE0); facing
//                him -> phase 3.
//   phase 3      fire (action 7): frame += speed, wrapping at the row's end; the gate
//                0x6AC6D0 bumps the event count +0xC5 (the gunshot sound's cue); on the
//                wrapped frame 0 the roll 0x6F7490: a kill ends the target,
//                else dist / 96 within the weapon's reach {1:4, 2:2, 3:4, 9:1, 10:3}
//                -> phase 2, else phase 4 (+13 := 10, action 1).
//   phase 5      put away (action 10) when the goal ends from 1..3: the row plays, then
//                stand (action 2) with animSet 0 (+0x64 bit 18's set 7 not modelled)
//                and the goal pops (the F.B.I. the same). The constable
//                stands at once with animSet := +0x73 (0x516A70).
// SetPhase zeroes the frame and +0xC5; it doubles the facing into the 16-facing rows
// (1 -> 2, 4 -> 2: 0x5D7A30) and halves it out (2 -> 5, 3 -> 4 / 5: 0x5D7A10), then halves
// a facing past the new row's count. The hood's SetPhase writes animSet := +0xC4 in
// phases 1, 2, 3, 5 (0 or 7 in phase 0); the F.B.I.'s the same from +0x73, and both turn
// a phase-1 request into phase 2 when animSet already holds the weapon. The constable's
// SetPhase leaves animSet alone; his vt+0x80 0x519470 (the F.B.I.'s 0x4279C0) writes
// animSet := +0x73 whenever it runs with goal 3 on top, so he aims without a draw.
// 0x519470 / 0x4279C0 set the officer's weapon before
// 0x5D7110. 0x6F63F0 writes action 6 on the hood's phase 1,
// including a repeat draw. Phase 4 steps in shoot_goal. The every-8th-update target test and the
// next-target pick 0x404EB2 are a gang man's Shoot goal's (execute_hood_shoot) and the
// policeman's (lane squads r2); the Kill's own shoot phase
// ends on a dead or lost man (its goal +8 is the order's target).
namespace {

enum class ShooterFamily { Hood, Police, Fbi };

ShooterFamily shooter_family(const Entity& e) {
    if (e.raw_tag == 17 || e.raw_tag == 18) return ShooterFamily::Police;
    if (e.raw_tag == 19 || e.raw_tag == 20) return ShooterFamily::Fbi;
    return ShooterFamily::Hood;
}

// The anim row's facing count and its frame count at his facing (anim table +4 / the
// facing record +4), the bank when loaded, else the SHOOT-ANIM stand-in table.
void shoot_row_shape(const MovementSystem& movement, const Entity& e, int& facings,
                     int& frames) {
    const AnimBankShape& bank = movement.anim_shapes();
    if (e.anim_id < bank.size() && !bank[e.anim_id].empty()) {
        const auto& row = bank[e.anim_id];
        facings = static_cast<int>(row.size());
        const std::size_t f = e.facing < row.size() ? e.facing : 0;
        frames = row[f].n_frames > 0 ? row[f].n_frames : 1;
        return;
    }
    if (shoot_anim_shape(e.anim_id, facings, frames)) return;
    facings = 8;
    frames = 8;
}

}  // namespace

int OrderSystem::shoot_phase_from_action(const Entity& e) {
    switch (e.action) {
        case 6: return 1;
        case 8: return 2;
        case 7: return 3;
        case 10: return 5;
        default: return 0;
    }
}

// 4f: the goal's phase byte (goal +12). A new current order (the queue's generation moved)
// starts a fresh goal at phase 0, as 0x6F7360 / 0x516770 / 0x425790 push one (the constructor's byte).
int OrderSystem::goal_phase(Slot& s) {
    if (s.goal_gen != s.q.generation()) {
        s.goal_gen = s.q.generation();
        s.goal_phase = 0;
        s.kill_shot1 = ~std::uint32_t{0};
        s.goal_fresh = true;
    }
    return s.goal_phase;
}

void OrderSystem::shoot_pin(Slot& s, MovementSystem& movement, bool on) {
    if (on) {
        if (!s.shoot_pinned || !movement.pinned(s.entity_index))
            movement.set_pinned(s.entity_index, true);
        s.shoot_pinned = true;
    } else if (s.shoot_pinned) {
        movement.set_pinned(s.entity_index, false);
        s.shoot_pinned = false;
    }
}

void OrderSystem::shoot_set_phase(Slot& s, Entity& e, int from, int to, int weapon,
                                  const MovementSystem& movement) {
    const ShooterFamily fam = shooter_family(e);
    e.frame = 0;   // +0x0F := 0 (and +0xC5 := 0)
    // 0x5192D0 0x427810: a policeman whose set already holds his weapon (+0x73)
    // asks for the aim, not the draw (the hood's request stays 1: 0x6F63F0 has no such test).
    if (to == 1 && fam != ShooterFamily::Hood && e.anim_set == weapon) to = 2;
    // 4a (carry r5): the x2 is keyed on the OLD phase. Hood 0x6F63F0 (jump table @0x6F6432:
    // "default, cases 0, 5"): old 1 and old 4 double; the constable 0x5192D0 / F.B.I. 0x427810
    // (switch on the goal's +12: case 1 only, `default: break` for 0 / 4 / 5): old 1 alone doubles,
    // so a policeman coming from the approach (4) keeps his facing byte as it is.
    const bool doubles = fam == ShooterFamily::Hood ? (from == 1 || from == 4)
                                                    : from == 1;
    if (to == 2 && doubles)
        e.facing = static_cast<std::uint8_t>((e.facing * 2) & 15);   // 0x5D7A30
    else if ((from == 2 && to == 5) || (from == 3 && (to == 4 || to == 5)))
        e.facing = static_cast<std::uint8_t>((e.facing >> 1) & 7);   // 0x5D7A10
    s.goal_gen = s.q.generation();
    s.goal_phase = static_cast<std::uint8_t>(to);   // goal +12
    const auto armed_set = [&] {
        if (fam != ShooterFamily::Police) e.anim_set = static_cast<std::uint8_t>(weapon);
    };
    switch (to) {
        case 1: e.action = 6; armed_set(); break;
        case 2: e.action = 8; armed_set(); break;
        case 3: e.action = 7; armed_set(); break;
        case 4:
            // 0x5192D0: the constable runs pointing (action 50) unless his set is 0 or 7;
            // the first step that passes writes action 1 (0x516A70).
            e.action = (fam == ShooterFamily::Police && e.anim_set != 0 && e.anim_set != 7) ? 50 : 1;
            s.fire_cooldown = 10;   // goal +13
            break;
        case 5: e.action = 10; armed_set(); break;
        default: break;
    }
    if (const data::ActionsTable* t = movement.actions())
        e.anim_id = t->anim_for(e.anim_set, e.action);
    else if (const int row = shoot_anim_row(e.anim_set, e.action); row >= 0)
        e.anim_id = static_cast<std::uint8_t>(row);   // tables-less worlds (the same cells)
    int facings = 8, frames = 8;
    shoot_row_shape(movement, e, facings, frames);
    if (e.facing >= facings) e.facing = static_cast<std::uint8_t>((e.facing >> 1) & 7);
}

namespace {

// 0x60ACF0 (= 0x40923C): the pixel distance between two persons.
int shoot_px_between(const Entity& a, const Entity& b) {
    const double dx = 96.0 * (static_cast<int>(b.fine_col) - a.fine_col) + (b.sub_x - a.sub_x);
    const double dy = 96.0 * (static_cast<int>(b.fine_row) - a.fine_row) + (b.sub_y - a.sub_y);
    return static_cast<int>(std::sqrt(dx * dx + dy * dy));
}

// The point `e` reaches by adding (vx, vy) px, with 0x609A00's carry onto the cell and sub bytes.
struct ShootPoint {
    int col = 0, row = 0, sx = 0, sy = 0;
};
ShootPoint shoot_point_after(const Entity& e, int vx, int vy) {
    int x = 96 * static_cast<int>(e.fine_col) + e.sub_x + vx;
    int y = 96 * static_cast<int>(e.fine_row) + e.sub_y + vy;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    return {x / 96, y / 96, x % 96, y % 96};
}

// 0x5D7FA0 (face a point; vt+0x407356): an 8-facing row damps an axis under half the other,
// then takes the octant; the 16-facing rows take the 16-way heading.
void shoot_face_delta(Entity& e, int dx, int dy, int facings) {
    if (facings == 8) {
        const int ay = std::abs(dy);
        if (ay / 2 > std::abs(dx)) dx = 0;
        if (std::abs(dx) / 2 > ay) dy = 0;
        e.facing = MovementSystem::facing_from_delta(dx, dy);
        return;
    }
    std::uint8_t want = 0, flip = 0;
    MovementSystem::face_toward(dx, dy, 16, want, flip);
    e.facing = want;
}

}  // namespace

// 4b: vt+0xC0. Hood 0x6F97A0 reads the goal's host order (+0x54 -> +0x10 == 24, Assault):
// the line 0x407C1B(point, 0) and 0x40923C < 48; every other host: the line and
// 0x40416F = 0x5A80A0(+0xC4, distance / 96) > 0 (the stock Hit Table: pistols bands 0-4, rifles /
// tommies 0-6, shotguns 0-4). The constable 0x51B220 / F.B.I. 0x429930 read +0x73 and have no 48 arm.
// The goal's host in the recode: the order a reactive Shoot was pushed over (OrderQueue::preempt).
bool OrderSystem::shoot_reach(Slot& s, const Entity& e, const Entity& target) {
    if (!los_between(e, target)) return false;
    const int px = shoot_px_between(e, target);
    const Order* cur = s.q.current();
    if (cur && cur->kind == OrderKind::Shoot && (cur->flags & kOrderAutoIssued) != 0 &&
        shooter_family(e) == ShooterFamily::Hood) {
        const Order* host = s.q.below_current();
        if (host && host->kind == OrderKind::AssaultPerson) return px < 48;
    }
    if (!world_.combat) return false;
    return world_.combat->hit(fire_weapon_row(shooter_kit(e).weapon), px / 96) > 0;
}

namespace {

// 0x5D7BE0 (vt+0x4011E5): one facing step toward the target; true when he already faces it.
bool shoot_aim_step(Entity& e, const Entity& tp, int facings) {
    const int dx = 96 * (static_cast<int>(tp.fine_col) - e.fine_col) + tp.sub_x - e.sub_x;
    const int dy = 96 * (static_cast<int>(tp.fine_row) - e.fine_row) + tp.sub_y - e.sub_y;
    std::uint8_t want = 0, flip = 0;
    const int n = facings == 8 ? 8 : 16;
    MovementSystem::face_toward(dx, dy, n, want, flip);
    const int cur = e.facing;
    if (cur == want) return true;
    const int d = cur - want;
    const int half = n / 2;
    const int ad = d < 0 ? -d : d;
    const int next = d >= 0 ? (ad > half ? cur + 1 : cur - 1) : (ad > half ? cur - 1 : cur + 1);
    e.facing = static_cast<std::uint8_t>(next & (n - 1));
    return false;
}

}  // namespace

// 0x6F7360 and 0x516770 / 0x425790 dispatch vt+80
// in the same call as the push. Mark this generation refreshed so the
// first exec cannot consume the same 0x296 draw a second time.
void OrderSystem::refresh_installed_shoot(std::size_t i, MovementSystem& movement,
                                          EntityStore& entities, IRng& rng) {
    Slot* s = slot_for(i);
    const Order* o = s ? s->q.current() : nullptr;
    auto& all = entities.all_mutable();
    if (!o || i >= all.size() ||
        !(o->kind == OrderKind::Shoot ||
          (o->kind == OrderKind::KillPerson && (o->flags & kOrderPoliceShoot)))) return;
    goal_phase(*s);
    if (!s->goal_fresh) return;
    const auto t = o->target_index1;
    const DrawScope scope(i, DrawSys::Exec);
    shoot_refresh(*s, all[i], t && t <= all.size() ? &all[t - 1] : nullptr, movement, rng);
    s->goal_fresh = false;
}

// 4g: 0x5D7110 for a goal 3 on top, after the holder's own step:
// the policeman's set := +0x73 (0x519470 @0x519499; 0x4279C0 @0x4279E9), then the rng(0x296) draw
// (L86), the action by the goal's phase {0: 1, 1: 6, 2: 7, 3: 7, 4: 1, 5: 10}, the row, frame 0 and,
// with a target, one aim step at him; then the facing / frame clamps.
void OrderSystem::shoot_refresh(Slot& s, Entity& e, const Entity* target, MovementSystem& movement,
                                IRng& rng) {
    if (shooter_family(e) != ShooterFamily::Hood)
        e.anim_set = static_cast<std::uint8_t>(shooter_kit(e).weapon);
    (void)rng.next_u32();   // 0x408D96(0x296)
    static constexpr int kAct[6] = {1, 6, 7, 7, 1, 10};
    const int ph = goal_phase(s);
    e.action = static_cast<std::uint8_t>(ph >= 0 && ph <= 5 ? kAct[ph] : 0);
    if (const data::ActionsTable* t = movement.actions())
        e.anim_id = t->anim_for(e.anim_set, e.action);
    else if (const int row = shoot_anim_row(e.anim_set, e.action); row >= 0)
        e.anim_id = static_cast<std::uint8_t>(row);
    e.frame = 0;
    int facings = 8, frames = 8;
    shoot_row_shape(movement, e, facings, frames);
    if (target) shoot_aim_step(e, *target, facings);
    if (e.facing >= facings) e.facing = static_cast<std::uint8_t>((e.facing >> 1) & 7);
}

void OrderSystem::shoot_goal_end(Slot& s, Entity& e, IRng& rng) {
    const Order* cur = s.q.current();
    if (!cur || (cur->flags & kOrderAutoIssued) == 0 || !s.q.below_current()) return;
    if (shooter_family(e) == ShooterFamily::Hood && e.weapon == e.anim_set) e.anim_set = 0;   // 0x6F65C0
    (void)rng.next_u32();   // 0x5D7110 L86 on the host's remaining goal
}

OrderSystem::ShootStep OrderSystem::shoot_goal(Slot& s, Entity& e, Entity& target_in,
                                               std::uint32_t target_index1,
                                               MovementSystem& movement,
                                               EntityStore& entities, IRng& rng, bool kill_host) {
    const ShooterKit kit = shooter_kit(e);
    const ShooterFamily fam = shooter_family(e);
    Entity* tp = &target_in;
    const int range = range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y, tp->fine_col,
                                  tp->fine_row, tp->sub_x, tp->sub_y);
    const int speed = tick_scale_;
    const int ph = goal_phase(s);
    int facings = 8, frames = 8;
    switch (ph) {
        case 1:   // draw
            shoot_pin(s, movement, true);
            e.frame = static_cast<std::uint8_t>(std::min(255, e.frame + speed));
            shoot_row_shape(movement, e, facings, frames);
            if (e.frame >= frames) shoot_set_phase(s, e, 1, 2, kit.weapon, movement);
            return ShootStep::Busy;
        case 2: {   // aim: one facing step a call (0x5D7BE0)
            shoot_pin(s, movement, true);
            shoot_row_shape(movement, e, facings, frames);
            if (shoot_aim_step(e, *tp, facings))
                shoot_set_phase(s, e, 2, 3, kit.weapon, movement);
            return ShootStep::Busy;
        }
        case 3: {   // fire: the roll on the cycle's wrap
            shoot_pin(s, movement, true);
            shoot_row_shape(movement, e, facings, frames);
            const int f = e.frame + speed;
            e.frame = static_cast<std::uint8_t>(f >= frames ? 0 : f);
            if (e.frame != 0) return ShootStep::Busy;
            if (release_shot(s, e, kit, *tp, target_index1, entities, rng))
                return ShootStep::Killed;
            if (range <= kit.chase) {
                shoot_set_phase(s, e, 3, 2, kit.weapon, movement);
                return ShootStep::Busy;
            }
            shoot_set_phase(s, e, 3, 4, kit.weapon, movement);
            return ShootStep::Busy;   // phase 4 runs him next update
        }
        case 5:   // a put-away left under a live goal: the approach takes him again
        default:
            break;
    }
    // Phases 0 / 4: the approach.
    // The shoot goal under a Kill order (4d): retail's tail goal pushes it only once vt+0xC4 / vt+0xC0
    // hold (0x5DF4C0), so a Kill man out of reach has no goal yet and the tail walks him (the Run
    // step: the caller pursues). Once it is on, phase 4 runs him itself like any shoot goal.
    if (kill_host && ph != 4 && !shoot_reach(s, e, *tp)) {
        shoot_pin(s, movement, false);
        s.fire_cooldown = 0;
        return ShootStep::Run;
    }
    // The goal steps the man itself (0x6F22D0 case 0 / 4, 0x516A70 / 0x425A90),
    // pinned for its whole life; the movement system does not see him.
    movement.cancel_goto(s.entity_index);
    s.leg_active = false;
    shoot_pin(s, movement, true);
    if (fam != ShooterFamily::Hood && e.anim_set != kit.weapon)
        e.anim_set = static_cast<std::uint8_t>(kit.weapon);   // vt+0x80 0x519470 / 0x4279C0 at the push
    const auto row_of = [&] {
        if (const data::ActionsTable* t = movement.actions())
            e.anim_id = t->anim_for(e.anim_set, e.action);
        else if (const int row = shoot_anim_row(e.anim_set, e.action); row >= 0)
            e.anim_id = static_cast<std::uint8_t>(row);
        shoot_row_shape(movement, e, facings, frames);
    };
    // The step's frame advance: +0x0F += speed, 0 at the row's end (0x6F22D0).
    const auto advance_frame = [&] {
        row_of();
        const int f = e.frame + speed;
        e.frame = static_cast<std::uint8_t>(f >= frames ? 0 : f);
    };
    const auto commit = [&](const ShootPoint& p, int dx, int dy) {
        e.action = 1;
        row_of();
        shoot_face_delta(e, dx, dy, facings);
        advance_frame();
        e.fine_col = static_cast<std::uint16_t>(p.col);
        e.fine_row = static_cast<std::uint16_t>(p.row);
        e.sub_x = static_cast<std::int8_t>(p.sx);
        e.sub_y = static_cast<std::int8_t>(p.sy);
    };
    const auto set_phase_for_reach = [&] {
        // Phase 0: vt+0xC0 ? SetPhase(1) : SetPhase(4) (the hood always asks 1: 0x6F22D0).
        shoot_set_phase(s, e, ph == 4 ? 4 : 0, 1, kit.weapon, movement);
    };

    if (ph != 4) {
        // Phase 0. The follower's separation: a class 29 hood with a head (+0xBC), a
        // class 17 / 19 policeman with his squad head (+0x88), within 16 px: 4 x speed px away from
        // him (heading head -> me), taken when 0x606450 passes the new point; stay in phase 0.
        const int kcls = person_class(e, static_cast<std::uint32_t>(s.entity_index) + 1,
                                      world_.gang_command);
        std::uint32_t head1 = 0;
        if (kcls == 29) head1 = e.head_index1;
        else if (kcls == 17 || kcls == 19) head1 = e.squad_index1;
        const auto& all = entities.all();
        if (head1 != 0 && head1 <= all.size()) {
            const Entity& head = all[head1 - 1];
            if (shoot_px_between(e, head) < 16) {
                const int hx = 96 * (static_cast<int>(e.fine_col) - head.fine_col) +
                               e.sub_x - head.sub_x;
                const int hy = 96 * (static_cast<int>(e.fine_row) - head.fine_row) +
                               e.sub_y - head.sub_y;
                const std::uint8_t h = FireSystem::heading_to(hx, hy);
                const int vx = FireSystem::mul_sin(h, 4 * speed);
                const int vy = FireSystem::mul_cos(h, 4 * speed);
                const ShootPoint p = shoot_point_after(e, vx, vy);
                if (movement.quad_walkable(p.col, p.row, p.sx, p.sy)) {
                    commit(p, vx, vy);
                    return ShootStep::Busy;
                }
                // The step fails: vt+0xC0 ? SetPhase(1) : SetPhase(4).
                if (shoot_reach(s, e, *tp)) set_phase_for_reach();
                else shoot_set_phase(s, e, ph, 4, kit.weapon, movement);
                return ShootStep::Busy;
            }
        }
        if (shoot_reach(s, e, *tp)) set_phase_for_reach();
        else shoot_set_phase(s, e, ph, 4, kit.weapon, movement);
        return ShootStep::Busy;
    }

    // Phase 4: 4 x speed px at him (heading me -> him), the pavement test 0x606700(1).
    {
        const int dx = 96 * (static_cast<int>(tp->fine_col) - e.fine_col) + tp->sub_x - e.sub_x;
        const int dy = 96 * (static_cast<int>(tp->fine_row) - e.fine_row) + tp->sub_y - e.sub_y;
        const std::uint8_t h = FireSystem::heading_to(dx, dy);
        const int vx = FireSystem::mul_sin(h, 4 * speed);
        const int vy = FireSystem::mul_cos(h, 4 * speed);
        const ShootPoint p = shoot_point_after(e, vx, vy);
        if (movement.crossable(p.col, p.row, 1)) {
            commit(p, vx, vy);
            s.fire_cooldown = static_cast<std::uint8_t>(
                s.fire_cooldown > speed ? s.fire_cooldown - speed : 0);   // +0x0D -= speed, floor 0
        } else {
            // the blocked step takes the next pick (0x404EB2): the same man -> the goal
            // pops with no put-away; none -> return (the null-target arm); a new man -> on to the
            // reach test.
            std::uint32_t nt = target_index1;
            if (Order* o = s.q.current_mutable(); o && world_.shoot_pick &&
                (hood_shoot_goal(s, e, *o) || (o->flags & kOrderPoliceShoot) != 0)) {
                nt = world_.shoot_pick(s.entity_index, target_index1);
                if (nt == target_index1) return ShootStep::Popped;
                shoot_goal_target(s, *o, nt, entities);
                if (nt == 0) return ShootStep::Busy;
                tp = &entities.all_mutable()[nt - 1];
            } else {
                return ShootStep::Popped;   // no pick for this shooter (reduction): the goal ends
            }
        }
    }
    if (shoot_reach(s, e, *tp)) {
        if (s.fire_cooldown == 0)
            shoot_set_phase(s, e, 4, (e.anim_set == 0 || e.anim_set == 7) ? 1 : 2, kit.weapon,
                            movement);
    } else {
        s.fire_cooldown = 0;
    }
    return ShootStep::Busy;
}

bool OrderSystem::shoot_holster_begin(Slot& s, Entity& e, MovementSystem& movement) {
    const int ph = goal_phase(s);
    if (ph < 1 || ph > 3 || !e.alive) return false;
    shoot_set_phase(s, e, ph, 5, shooter_kit(e).weapon, movement);
    shoot_pin(s, movement, true);
    s.holster_complete = true;
    return true;
}

bool OrderSystem::shoot_holster_step(Slot& s, Entity& e, MovementSystem& movement) {
    shoot_pin(s, movement, true);
    const ShooterFamily fam = shooter_family(e);
    if (fam != ShooterFamily::Police) {
        int facings = 8, frames = 8;
        shoot_row_shape(movement, e, facings, frames);
        e.frame = static_cast<std::uint8_t>(std::min(255, e.frame + tick_scale_));
        if (e.frame < frames) return false;
        e.anim_set = 0;
    } else {
        e.anim_set = static_cast<std::uint8_t>(shooter_kit(e).weapon);
    }
    e.action = 2;
    e.frame = 0;
    if (const data::ActionsTable* t = movement.actions())
        e.anim_id = t->anim_for(e.anim_set, e.action);
    shoot_pin(s, movement, false);
    return true;
}

namespace {

// How near a walk to (col, row) gets. 0 on a walkable cell; else the
// distance (1 or 2) of the nearest walkable cell of its radius 1..2 ring, the
// door cell every approach leg walks to, handed back in (door_col, door_row);
// -1 when there is none.
int door_distance(const MovementSystem& movement, int col, int row, int* door_col = nullptr,
                  int* door_row = nullptr) {
    if (door_col) *door_col = col;
    if (door_row) *door_row = row;
    if (movement.walkable(col, row)) return 0;
    for (int radius = 1; radius <= 2; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!movement.walkable(col + dx, row + dy)) continue;
                if (door_col) *door_col = col + dx;
                if (door_row) *door_row = row + dy;
                return radius;
            }
    return -1;
}

}  // namespace

// 0x4CF0A0 L426,478. Both walks push the complete route before the
// vt+0x80 draw. A solo recruiter has no squad copy to do this for him.
// In particular 0x564060 can push a same-cell connector to the newly
// rolled door point on the way inside.
void OrderSystem::push_door_walk(const Slot& s, MovementSystem& movement, IRng& rng) {
    const auto* store = live_store();
    if (!store || !world_.civilians || s.entity_index >= store->size()) return;
    const auto& head = store->all()[s.entity_index];
    CivilianRouteArms arms(*world_.civilians, movement);
    std::vector<MovementSystem::WorldGoal> goals;
    if (movement.pushed_goals(s.entity_index, head, rng, &arms, goals))
        movement.set_goals(s.entity_index, head, goals, false);
}

// . The raid 0x4D2250, the smash 0x4D3290
//The torch 0x4D3AB0, the bomb 0x4D2950 and the
// intimidate exec's site arm 0x4D1200 share one approach:
// - phase 0: when 0x6064C0 reads the dest inside a building, they convert it in place with
//   0x607530 (gang = +0x84 & 0x1F), call 0x4C5810 (the car decision, else the walk to it,
//   0x568870) and restore +0x14;
// - phase 1 runs once the goal stack is empty (vt+0xD0). It tests 0x4046A6 = 0x609F40
//   (the same door scan on the dest, its rand(0x13) draws) and 0x40764E = 0x4DD1B0 (the
//   danger check at the dest, squad_proceeds). Pass: the exec's own arms follow (the
//   outside / interior split on 0x4C6A10). Fail: the 4 / 5 bark, Msg_OrderFailed for a
//   gang order with flags & 0xA0 (0x40818E), and the done bit.
// Retail tests no distance: the walk having ended is the arrival. The converted point is
// kept on the order (Order::door_col, GOCS v83) through the car's fetch and the ride.
// (lane gaps1to1 r4): 0x4C56E0 (the Walk-In, thunk 0x40573B; 04C/004C56E0.txt)
// the head: 0x407068 = 0x564060 from his Pos6 to the order's +0x14
// (0x4C56E0 L27 and L44), then vt+0x80 (0x5D7110 L86). 0x564060's
// destination arm routes to the building's door point and walks the last leg onto the cell
// (MovementSystem). The +0x114 men's walks (a2 > 0: 0x5D7E30 faces; else their own 0x564060 and
// vt+0x80) are the crew copies (REDUCTION, named). The order's run bit (+0xC & 0x10) is not
// carried (the recode's door legs walk).
void OrderSystem::walk_in_4C56E0(Slot& s, const Order& o, MovementSystem& movement, IRng& rng) {
    movement.ensure_agent(s.entity_index);
    if (movement.order_goto(s.entity_index, o.dest_col, o.dest_row)) {
        movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
        if (o.kind == OrderKind::Recruit) push_door_walk(s, movement, rng);
    }
    (void)rng.next_u32();   // vt+0x80 0x5D7110 L86: rand(0x296)
}

// vt+0x8C(dest x, y, 11, 3, 0) = 0x4061E5 -> 0x5DD420: code 11 into the keeper's one pending
// slot of the building at the order's dest (0x5A40C0), replacing a pending code 9.
void OrderSystem::stimulus_11_at_dest(const Slot& s, const Order& o) {
    if (!world_.witness || !world_.grid) return;
    const Cell* dc = world_.grid->at(o.dest_col, o.dest_row);
    if (dc && dc->master_col != 0xFFFF) {
        const Cell* mm = world_.grid->at(dc->master_col, dc->master_row);
        if (mm) dc = mm;
    }
    if (dc && dc->type >= 1 && dc->type <= 11 && dc->occupied)
        WitnessSystem::set_pending(
            world_.witness->keeper(static_cast<std::size_t>(dc - world_.grid->cells().data())),
            static_cast<std::uint32_t>(s.entity_index) + 1, 11);
}

// TEAMSCHED round 18, 0x4C56E0's +0x114 loop (@0x4C5727-@0x4C57EF) after the head's own walk
// (04C/004C56E0.txt): for each man of the head's +0x114 list in order, while a2 (the arg) > 0
// (@0x4C574D jle): a2--, 0x402D2E = 0x5D7E30(man, the head's order +0x14) turns him (facing
// +0x0E / +0x10 from the signs of man - dest, nothing else) and the HEAD's vt+0x80 runs again
// (@0x4C5760 -> @0x4C579D: ecx = edi = the head), one rand(0x296) draw (0x5D7110 L86); once a2
// is spent: 0x407FD1 drops the man's goals, 0x407068 re-aims his walk at the head's dest and his
// own vt+0x80 runs (a man with no order +0x54 returns from 0x6F65C0 with no draw). The cursor
// flag +0x130 is 1 before the loop and nothing in 0x6F65C0 / 0x5D7110 clears it, so each man is
// visited once. Donate (0x4CE040 case 1) passes a2 = 10.
void OrderSystem::walk_in_crew_4C56E0(Slot& s, const Order& o, MovementSystem& movement,
                                      EntityStore& entities, IRng& rng, int a2) {
    walk_in_4C56E0(s, o, movement, rng);
    const auto& all = entities.all();
    const std::uint32_t head1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    for (const std::uint32_t m1 : crew_list(all, head1)) {
        if (m1 == 0 || m1 > all.size()) continue;
        Entity& m = entities.all_mutable()[m1 - 1];
        if (a2 > 0) {
            --a2;
            if (m.alive && !m.aboard) {
                const int sx = (m.fine_col > o.dest_col) - (m.fine_col < o.dest_col);
                const int sy = (m.fine_row > o.dest_row) - (m.fine_row < o.dest_row);
                std::uint8_t flip = 0;
                MovementSystem::face_toward(sx, sy, movement.row_facings(m), m.facing, flip);
            }
            (void)rng.next_u32();   // the head's vt+0x80 again: rand(0x296)
        } else {
            const Slot* ms = slot_for(m1 - 1);
            movement.ensure_agent(m1 - 1);
            if (movement.order_goto(m1 - 1, o.dest_col, o.dest_row))
                movement.set_dest_sub(m1 - 1, o.dest_sub_x, o.dest_sub_y);
            if (ms && ms->q.has_current()) (void)rng.next_u32();   // his own vt+0x80
        }
    }
}

int OrderSystem::business_door_leg(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                   EntityStore& entities, IRng& rng, int arm, bool depart_only) {
    if (!world_.grid || !world_.civilians || o.dest_col == 0xFFFF) return -2;
    const int gang = (e.gang >= 0 && e.gang < kMaxGangs) ? e.gang : 15;
    const bool riding_now = world_.driving && world_.driving->riding(s.entity_index);
    if (arm == kLegThrow && waiting(s.wait_ticks)) return 0;   // Stop(0, 166): watched
    // Round 12: the phase-0 gate before the conversion and 0x4C5810 (0x4D2250 L79, the
    // walk L86; 0x4D3290 L78 / L283; 0x4D3AB0 L83 / L357; 0x4D2950 L79 / L315; the place arms of
    // 0x4D6060 L120 and 0x4D6E40 L84; Recruit's area arm 0x4CF0A0 has none), the copy after the
    // walk or the ride, the phase-1 gate once the walk is spent (L94; L87 / L330; L92 / L403;
    // L88 / L354; L139; L103; 0x4CF0A0 L440).
    const bool gate = exec_gate_applies(e, o);
    if (gate && o.kind != OrderKind::Recruit && !s.leg_active && !riding_now &&
        rest_gate(s) == 0 && !gate_ph0(s, e, o))
        return 0;   // LABEL: Stop(1, 0), the order kept in its phase
    if (o.door_col == 0xFFFF) {
        if (riding_now) return 0;
        const Cell* bc = world_.grid->at(o.dest_col, o.dest_row);
        const bool built = bc && bc->type >= 1 && bc->type <= 11;   // 0x4080C6 / 0x4065F0
        if (arm == kLegThrow) {
            // 0x402333 = 0x60B5C0 (060/0060B5C0.txt) on the dest copy (sub 48, 48): at a
            // block edge the street cell across it (x % 5 == 0 / 4: a column out, else y % 5
            // == 0 / 4: a row out), its sub byte on that axis mirrored (96 - sub) when the
            // cell's walk quadrant under it is open (else kept); the result kept only when
            // that cell is a street cell whose quadrant is open (LABEL_24), else the dest.
            int c = o.dest_col, r = o.dest_row, sx = o.dest_sub_x, sy = o.dest_sub_y;
            // (lane gaps1to1 r4): 0x60B5C0 opens with the door scan
            // 0x4065F0 = 0x6071E0 on the copy (none: return 0, the copy unmoved); the edge arms
            // below read the ORIGINAL Pos6 (v12 / v13, taken before the scan); an interior cell
            // returns a second 0x6071E0, which leaves the copy at its door point.
            CivilianDirector::DoorPoint scan;
            const bool scanned =
                built && world_.civilians->door_exit(o.dest_col, o.dest_row, movement, rng, scan);
            bool interior_door = false;
            if (built && scanned) {
                const int px = c % 5, py = r % 5;
                int nc = c, nr = r, nsx = sx, nsy = sy;
                bool edge = true;
                if (px == 0 || px == 4) {
                    nc = px == 0 ? c - 1 : c + 1;
                    nsx = 96 - sx;
                    if (!movement.street_quadrant(nc, nr, nsx, nsy)) nsx = sx;
                } else if (py == 0 || py == 4) {
                    nr = py == 0 ? r - 1 : r + 1;
                    nsy = 96 - sy;
                    if (!movement.street_quadrant(nc, nr, nsx, nsy)) nsy = sy;
                } else {
                    edge = false;
                    // The second 0x6071E0: the copy ends on the door point (its draws again).
                    CivilianDirector::DoorPoint d2;
                    if (world_.civilians->door_exit(o.dest_col, o.dest_row, movement, rng, d2)) {
                        c = d2.col;
                        r = d2.row;
                        sx = d2.sub_x;
                        sy = d2.sub_y;
                        interior_door = true;
                    }
                }
                if (edge && movement.street_quadrant(nc, nr, nsx, nsy)) {
                    c = nc;
                    r = nr;
                    sx = nsx;
                    sy = nsy;
                }
            }
            if (c == o.dest_col && r == o.dest_row && !interior_door) {
                // Unconverted (no door the scan finds, or an edge whose street point fails):
                // 0x4C5810 walks to the building itself (0x564060's arm takes him in through
                // its door); no door there: the recode's stand-off.
                if (built && movement.door_start(o.dest_col, o.dest_row)) {
                    o.door_col = o.dest_col;
                    o.door_row = o.dest_row;
                    o.door_sx = o.dest_sub_x;
                    o.door_sy = o.dest_sub_y;
                } else {
                    o.door_col = 0xFFFE;
                }
            } else {
                o.door_col = static_cast<std::uint16_t>(c);
                o.door_row = static_cast<std::uint16_t>(r);
                o.door_sx = static_cast<std::int8_t>(sx);
                o.door_sy = static_cast<std::int8_t>(sy);
            }
        } else {
            CivilianDirector::DoorPoint d;
            if (built &&
                world_.civilians->gang_door(o.dest_col, o.dest_row, gang, movement, rng, d)) {
                o.door_col = static_cast<std::uint16_t>(d.col);
                o.door_row = static_cast<std::uint16_t>(d.row);
                o.door_sx = static_cast<std::int8_t>(d.sub_x);
                o.door_sy = static_cast<std::int8_t>(d.sub_y);
            } else {
                o.door_col = 0xFFFE;
            }
        }
    }
    if (o.door_col == 0xFFFE) return -2;
    const std::uint16_t dc = o.door_col, dr = o.door_row;
    if (s.leg_active) {
        if (!movement.goto_done(s.entity_index)) return 0;
        if (gate && !gate_ph1(s, e, o)) return 0;   // the walk stays spent
        s.leg_active = false;
    } else {
        // 0x4C5810: the car decision against the converted point, else the walk to it.
        if (world_.driving) {
            if (riding_now &&
                !world_.driving->cancel_stale_fetch(s.entity_index, dc, dr, entities, movement))
                return 0;   // the fetch or the ride in hand
            if (world_.driving->maybe_start_journey(entities, s.entity_index, dc, dr, movement)) {
                if (gate) gate_copy(s, e, o, dc, dr, true);
                return 0;
            }
        }
        if (e.fine_col != dc || e.fine_row != dr || e.sub_x != o.door_sx || e.sub_y != o.door_sy) {
            movement.ensure_agent(s.entity_index);
            if (movement.order_goto(s.entity_index, dc, dr)) {
                movement.set_dest_sub(s.entity_index, o.door_sx, o.door_sy);
                // (lane gaps1to1 r4): the walk arm of 0x4C5810 (
                // 0x401B5E, vt+0xC8, vt+0x80) and of the accountant's 0x4BFE00 (
                // 0x401B5E, vt+0x80) runs vt+0x80 after the push: he holds the order, so
                // 0x5D7110 (0x6F65C0 for 28 / 29 / 31, the walk on top) draws rand(0x296).
                s.leg_active = true;
                if (gate) gate_copy(s, e, o, dc, dr);
                else if (o.kind == OrderKind::Recruit) push_door_walk(s, movement, rng);
                if (!movement.goto_done(s.entity_index) || walk_parents(s.entity_index)[0])
                    (void)rng.next_u32();   // 0x4C5810: head last
                return 0;
            }
            // No route: the goal stack is empty at once and phase 1 tests below.
        }
        if (depart_only) {
            s.leg_active = true;
            return 0;
        }
        if (gate && !gate_ph1(s, e, o)) return 0;
    }
    movement.cancel_goto(s.entity_index);
    // The phase-1 Wait arm of every one of these execs (the order's +0x0C bit 8, the
    // card's Wait): clear it and 0x404525 = 0x4DC130 holds him over the order (the kind-0x1E
    // order, wait_hold's shape); the order resumes in phase 1 once released.
    const auto wait_arm = [&]() {
        if (!(o.flags & kOrderNoDistract)) return false;
        o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderNoDistract);
        Order hold;
        hold.kind = OrderKind::GuardPosition;
        hold.flags = kOrderAutoIssued;
        hold.dest_col = e.fine_col;
        hold.dest_row = e.fine_row;
        if (telegram_order_reportable(o))
            telegram_event(TelegramKind::OrderWaiting,
                           static_cast<std::uint32_t>(s.entity_index) + 1,
                           static_cast<std::uint8_t>(o.kind));
        s.q.preempt(hold);
        s.leg_active = false;
        return true;
    };
    if (o.kind == OrderKind::Recruit && wait_arm()) return 0;   // 0x4CF0A0 L444
    if (arm == kLegThrow) {
        // The throw arm's phase 1 (0x4D3AB0, 0x4D3290 / 0x4D2950 the same): the
        // Wait test comes FIRST (0x4D2950 L320 before L326, 0x4D3AB0 L362 before L367,
        // 0x4D3290 L288 before L293); then an officer watching his own position
        // (0x403F44(this + 1)) holds him on Stop(0, 166), with the local gang's bark
        // (rand() & 1) + 2, and the test runs again; else the face, the throw
        // and phase 2.
        if (wait_arm()) return 0;
        if (world_.police_watch_at &&
            world_.police_watch_at(s.entity_index, e.fine_col, e.fine_row, e.sub_x, e.sub_y)) {
            push_throw_hold_bark(s.entity_index, e);
            s.wait_ticks = 166;
            return 0;
        }
        return 1;
    }
    // The Audit's phase 1 (0x4C0780) is 0x4046A6 = 0x609F40 on the
    // dest with the gang alone (buy_site_gate, read whole); no danger check, no Wait arm.
    if (arm == kLegSite)
        return world_.civilians->buy_site_gate(o.dest_col, o.dest_row, gang, movement, rng) ? 1
                                                                                            : -1;
    // Phase 1: 0x609F40 (the door scan again) && 0x4DD1B0 at the dest, and for the walk-in
    // arms !0x4C6A10 at the dest (police at the site).
    CivilianDirector::DoorPoint again;
    const bool door = world_.civilians->gang_door(o.dest_col, o.dest_row, gang, movement, rng,
                                                  again);
    if (!door || !squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) return -1;
    if (arm == kLegWalkIn && world_.police_watch_at &&
        world_.police_watch_at(s.entity_index, o.dest_col, o.dest_row, o.dest_sub_x,
                               o.dest_sub_y))
        return -1;
    reveal_arrival(e, o.dest_col, o.dest_row);   // 0x4DD1B0's reveal rider
    // The walk-in arms' Wait test sits after the whole success gate (0x4D2950,
    // 0x4D3AB0, 0x4D3290, 0x4D2250, 0x4D1200 site).
    if (wait_arm()) return 0;
    return 1;
}

// 0x5DF4C0: goal 6 on a group head pushes a child
// walk before vt+0xCC. 0x4C5550 and 0x582060 re-root the
// members first, cut the head's own child list once, then return for vt+0x80.
// The police squad version (0x744930) is World::police_squad_copy_walks.
void OrderSystem::reset_pursuit_walk(Slot& s, const Entity& me, MovementSystem& movement) {
    if (!draw_rng_ || !s.q.has_current()) return;
    const int cls = person_class(me, static_cast<std::uint32_t>(s.entity_index) + 1, world_.gang_command);
    const bool detail = (s.q.current()->flags & kOrderFbiDetail) != 0;
    if (cls != 28 && cls != 31 && cls != 20 && !detail) return;
    std::optional<CivilianRouteArms> arms;
    if (world_.civilians) arms.emplace(*world_.civilians, movement);
    const auto* scan = arms ? &*arms : nullptr;
    std::vector<MovementSystem::WorldGoal> goals;
    if (!movement.pushed_goals(s.entity_index, me, *draw_rng_, scan, goals)) return;
    // A class-20 detail has +94 in draft order, separate from a
    // gangster's +114. It can already have left the travel registry.
    if (detail && world_.justice && me.raw_tag == 20) {
        if (auto* store = live_store()) {
            for (const auto& record : world_.justice->fbi().details) {
                if (record.bodies.empty() || record.bodies.front() != s.entity_index + 1) continue;
                copy_detail_pursuit(record.bodies, *s.q.current(), goals, *store,
                                    *this, movement, scan, *draw_rng_);
                break;
            }
        }
    } else if (EntityStore* store = live_store()) {
        const auto& all = store->all();
        for (const auto m1 : me.squad) {
            if (m1 == 0 || m1 > all.size()) continue;
            const auto& man = all[m1 - 1];
            if (!man.alive || man.burning || man.falling || man.custody) continue;
            Slot* ms = slot_for(m1 - 1);
            if (!ms || !ms->copy_walk || ms->copy_gen != ms->q.generation() ||
                !ms->copy_target1) continue;
            ms->leg_active = movement.copy_goals(m1 - 1, man, *draw_rng_, scan, goals,
                                                  movement.running(s.entity_index));
            ms->chase_col = s.chase_col;
            ms->chase_row = s.chase_row;
            (void)draw_rng_->next_u32();   // 0x4C5550 L58, goal 6 remains
        }
    }
    movement.set_goals(s.entity_index, me, goals, true);
    (void)draw_rng_->next_u32();   // 0x5DF4C0 L481, parent 6 remains
}

// Shared pursuit leg (the tail_goal re-path model shared by kill/arrest/
// assault/tail): repath when the target drifts >= 2 cells off the leg goal.
// Returns true when within stop_range (chebyshev cells), or on the target's
// door cell when that is farther.
bool OrderSystem::assault_in_range(const Entity& me, const Entity& target) const {
    const bool line = !world_.grid || los_clear(*world_.grid, me.fine_col, me.fine_row, me.sub_x,
                                                me.sub_y, target.fine_col, target.fine_row,
                                                target.sub_x, target.sub_y);
    if (!line) return false;
    const double dx = 96.0 * (target.fine_col - me.fine_col) + (target.sub_x - me.sub_x);
    const double dy = 96.0 * (target.fine_row - me.fine_row) + (target.sub_y - me.sub_y);
    return static_cast<int>(std::sqrt(dx * dx + dy * dy)) < 48;
}

// d.4: with `assault_px` (the Assault's pursuit, 0x4D6060 pushes goal 6 with a == 3) a
// target on a walkable cell is reached when 0x6F97A0 reads the line and < 48 px (assault_in_range),
// the pop of 0x5DF4C0 case 4 (0x4E1D30 -> vt+0xC0): the walk is ordered to the target's POINT,
// cell and sub bytes (0x407068 re-walks to Pos6), not to his cell, and it is ordered again while
// he is out of range (the goal never gives up). A target in a building (a door
// distance) keeps the door-cell arrival below.
bool OrderSystem::chase_target(Slot& s, const Entity& me, const Entity& target,
                               MovementSystem& movement, int stop_range, bool pursuit,
                               bool assault_px) {
    const int range =
        std::max(std::abs(static_cast<int>(target.fine_col) - me.fine_col),
                 std::abs(static_cast<int>(target.fine_row) - me.fine_row));
    // The door cell is as near as the walk gets, so standing
    // within its distance is the arrival, whatever stop_range asks. With the
    // pavement two cells out (a target on a block-centre cell, all eight
    // neighbours built) a caller's range of 1 was never met: the leg
    // arrived, the test failed and the same arrived leg was ordered again
    // on every tick, for ever. Retail's executors take the route goal's end
    // through one arrival test (0x609F40, thunk 0x4046A6: a building's door
    // cells, or a block-centre office's front tile, count as the
    // destination) and go on or fail on it; none orders the walk again. The
    // recode's walkers do not enter built cells, so its door cell is that
    // test passing.
    int tc = target.fine_col, tr = target.fine_row;
    const int door = door_distance(movement, target.fine_col, target.fine_row, &tc, &tr);
    const bool point = assault_px && door == 0;
    if (point ? assault_in_range(me, target) : range <= std::max(stop_range, door)) {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        // Reaching the pursuit goal is a goal-arrival — reveal the
        // goal cell to my gang (0x4DD1B0 rides ALL 17 goal handlers, person
        // chases included: the goal position IS a cell).
        reveal_arrival(me, target.fine_col, target.fine_row);
        return true;
    }
    const int drift =
        std::max(std::abs(static_cast<int>(target.fine_col) - s.chase_col),
                 std::abs(static_cast<int>(target.fine_row) - s.chase_row));
    // The leg gave up (MovementSystem::pick_directed_step: no route to where he
    // stands) and he has not moved: the approach has failed. Retail's executors
    // share one shape for that (Assault 0x4D6060, Kidnap 0x4D45B0, Kill 0x4D6E40,
    // Guard 0x4CBD00, Torch 0x4D3AB0, each at phase 1): when the route goal has
    // ended and the arrival test fails (0x609F40 / 0x40764E / 0x403F44) the man
    // barks, Msg_OrderFailed goes out (0x40818E) and the order's done bit is
    // set. Ordering the leg again instead kept the order alive for ever and
    // spent a walker's plan every tick. The pump ends the order on its next
    // visit (run(): chase_gave_up).
    // That shape is NOT the person pursuit's. Tail / Kidnap / Assault /
    // Recruit approach through the goal-6 pursuit (0x401B77 -> 0x565B00), whose
    // update 0x5DE910 -> 0x5DF4C0 (0x5DE990 with a car) pops only on target-gone /
    // in-range; a walk that ends short with the goal's
    // child list empty is pushed again (0x407068 -> 0x564060, LABEL_115 / _158 /
    // _81) and the exec's next phase never sees a failed walk. So a pursuit never
    // gives up: the leg is ordered again below.
    if (!pursuit && s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
        !movement.goto_arrived(s.entity_index)) {
        s.leg_active = false;
        s.chase_gave_up = true;
        s.chase_gave_up_gen = s.q.generation();
        return false;
    }
    if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
        if (door < 0) return false;   // sealed target; wait
        movement.ensure_agent(s.entity_index);
        if (movement.order_goto(s.entity_index, tc, tr)) {
            if (pursuit && tc == target.fine_col && tr == target.fine_row)
                movement.set_dest_sub(s.entity_index, target.sub_x, target.sub_y);
            if (point) {
                movement.set_point_walk(s.entity_index, true);
                // 0x5DF4C0 case 4 LABEL_158 (066 gapsquad): the pursuit's walk is
                // 0x407068(this + 4, point, 1, 0), speed byte 1 = a run. A walker pursuing a
                // walking man would trail him for ever.
                movement.set_run(s.entity_index, true);
            }
            s.leg_active = true;
            s.chase_col = target.fine_col;
            s.chase_row = target.fine_row;
            if (pursuit || (s.q.has_current() && (s.q.current()->flags & kOrderFbiDetail)))
                reset_pursuit_walk(s, me, movement);
        }
    }
    return false;
}

// ---- Kill's search phase -------------------------------------
//
// The pursuit goal (the goal's phase byte +0x1C, its stored cell +0x10) puts a gang hunter
// whose man is none of the walk-in cases (execute_kill) in phase 1, the search.
// (1) (S35.1): 0x5DE910 (thunk 0x406E2E) sends kinds 0x0F / 0x14 / 0x18 /
// 0x1A / 0x1D to 0x5DE990 when vt+0xE4 (0x4E23F0, man +0x154 on the gangster vtables) is
// non-zero and to its twin 0x5DF4C0 (thunk 0x40788D) when it is zero. Every gang hunter
// C15 caught read +0x154 == 0 and ran 0x5DF4C0 (622 phase lines, none for 0x5DE990), so
// the port follows 0x5DF4C0 (search, the same phase 0 / 1 / 2 / 4 logic and the
// same 0x4E2130 / 0x4E1F00 / 0x60B950 calls as 0x5DE990) and takes its walk
// where the twins differ: 0x407068(this + 4, point, 1, 0) = 0x564060 at speed byte 1
// (L232 / L248 after 0x40124E(0, 80), L265), where 0x5DE990 calls 0x408F7B = 0x5E03A0 (the
// run bit is S33's commit, carried on lane/s34; this file's walks here are its base). The line
// numbers below are 0x5DE990's, as S31 wrote them. Retail runs the goal on a class 18 / 20
// / 28 / 31 person (the switch, default arm L171: a team's order runs on its head,);
//  A: kill_search guards the same class set, the executor is the head
// that holds the order (makes every gang holder one).

namespace {

// The cell's object: 0x664D50 hands every cell of a building its one object, which the
// recode keeps on the building's master cell.
const Cell* search_object(const CityGrid* grid, int c, int r) {
    if (!grid || c < 0 || r < 0) return nullptr;
    const Cell* x = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
        x = grid->at(x->master_col, x->master_row);
    return x;
}

// 0x60B900 / 0x60BA00: a bar is a type-3 object whose vt+0x12C kind is 57 or 91
// (Economics rows 57 Gym and 91 Pool hall).
bool search_bar(const CityGrid* grid, int c, int r) {
    const Cell* m = search_object(grid, c, r);
    return m && m->type == 3 && (m->biz_kind == 57 || m->biz_kind == 91);
}

// 0x4E2130 0x4E1F00: a type-2 object whose +0x54 is 10 (an HQ). The
// recode's runtime premises ride on their front cell (resolve_enter_building's kind-2 rule).
bool search_hq(const CityGrid* grid, int c, int r) {
    const Cell* m = search_object(grid, c, r);
    return m && m->premises && m->type != 4 && m->premises->ill_type == 10;
}

// 0x6064C0: the cell's object is of type 1..11 (a building).
bool search_building(const CityGrid* grid, int c, int r) {
    const Cell* m = search_object(grid, c, r);
    return m && m->type >= 1 && m->type <= 11;
}

// 0x60B950 + its callback 0x60BA00: the 0x60AD60 spiral from (c, r) over the city's
// 5W x 5H cells for the first bar cell whose bit in the order's bitmap (order +0x28,
// resized to 200 x 160 when its width is not 200) is clear; the bit is set on the pick.
// None, and the bitmap had bits (0x4125C0, counted ahead of the spiral): cleared
// (0x411F40) and the spiral runs again. False (point unchanged) when there is no bar.
bool search_next_bar(const CityGrid* grid, OrderArea& a, int& c, int& r) {
    if (!grid) return false;
    const int W = static_cast<int>(grid->fine_width());
    const int H = static_cast<int>(grid->fine_height());
    for (;;) {
        const int had = a.count();
        int fc = c, fr = r;
        const bool found = ring_walk(c, r, W, H, [&](int x, int y) {
            if (a.w != grid->search_w())
                a.resize(static_cast<std::uint16_t>(grid->search_w()), static_cast<std::uint16_t>(grid->search_h()));
            if (a.test(x, y) || !search_bar(grid, x, y)) return false;
            a.set(x, y);
            fc = x;
            fr = y;
            return true;
        });
        if (found) {
            c = fc;
            r = fr;
            return true;
        }
        if (had <= 0) return false;
        a.clear_all();
    }
}

}  // namespace

// 0x608B00: the nearest cell passing 0x609060 (type 0, +0x28 bit 0, shape != 54, a
// walkable quadrant row), as World::group_time_env builds it.
static OrderTimeEnv street_cell_env(const CityGrid* grid, const MovementSystem& movement) {
    OrderTimeEnv env;
    env.walkable = [grid, &movement](int c, int r) {
        if (!grid || c < 0 || r < 0) return false;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0 || !(cl->attr & 1u) || cl->shape == 54) return false;
        const auto& quads = movement.walk_quad_rows();
        return cl->shape < quads.size() && quads[cl->shape] != 0;
    };
    return env;
}

void OrderSystem::step_toward_60B2D0(const Entity& man, int sub_x, int sub_y, int px, const MovementSystem& movement,
                                     int& pc, int& pr) const {
    const int dxp = 96 * (static_cast<int>(man.fine_col) - pc) - sub_x + man.sub_x;
    const int dyp = 96 * (static_cast<int>(man.fine_row) - pr) - sub_y + man.sub_y;
    const int rad = std::min(static_cast<int>(std::sqrt(static_cast<double>(dxp * dxp + dyp * dyp))), px);
    const std::uint8_t h = FireSystem::heading_to(dxp, dyp);
    const int ox = FireSystem::mul_sin(h, rad);
    const int oy = FireSystem::mul_cos(h, rad);
    if (static_cast<std::uint16_t>(ox) >= 0x60) pc = (96 * (pc + 200) + static_cast<std::int16_t>(ox)) / 96 - 200;
    if (static_cast<std::uint16_t>(oy) >= 0x60) pr = (96 * (pr + 200) + static_cast<std::int16_t>(oy)) / 96 - 200;
    const OrderTimeEnv env = street_cell_env(world_.grid, movement);
    (void)snap_walkable(pc, pr, env);
}

void OrderSystem::kill_search_point(const Entity& e, int col, int row, int sub_x, int sub_y,
                                    const Entity* man, Order& o,
                                    const MovementSystem& movement, int& pc, int& pr) const {
    const CityGrid* grid = world_.grid;
    const OrderTimeEnv env = street_cell_env(grid, movement);
    pc = col;
    pr = row;
    if (man) {
        // L24: d = 0x60ACF0 (the Pos6 distance in px) / 96.
        const int dxp = 96 * (static_cast<int>(man->fine_col) - col) - sub_x + man->sub_x;
        const int dyp = 96 * (static_cast<int>(man->fine_row) - row) - sub_y + man->sub_y;
        const int dist = static_cast<int>(std::sqrt(static_cast<double>(dxp * dxp + dyp * dyp)));
        const int d = dist / 96;
        // the exact cell is not offered for a class-30 man or one in an HQ.
        const bool exact = man->raw_tag != 30 && !search_hq(grid, man->fine_col, man->fine_row);
        if (d < 15 && exact) {
            // his own cell, snapped when it is not a building.
            pc = man->fine_col;
            pr = man->fine_row;
            if (!search_building(grid, pc, pr)) (void)snap_walkable(pc, pr, env);
            return;
        }
        // L33 0x60B2D0: from the point toward him by min(dist, 96 * d * intelligence / 256)
        // px on the 0x60A970 heading (0x60AC10 / 0x60AC50 on the 16.16 ring); the new
        // sub byte is the offset alone (a carry past 96 moves the cell), then 0x608B00.
        step_toward_60B2D0(*man, sub_x, sub_y, 96 * (d * static_cast<int>(e.intelligence) / 256), movement, pc, pr);
    }
    // L35 / L12: 0x60B950 on the order's bitmap from the point.
    (void)search_next_bar(grid, o.area, pc, pr);
}

// 0x60B2D0 L56 / 0x60B470 L47 -> 0x608B00. The decompiler's
// 0x3030 is the temporary's initial value. 0x608DEF-0x608E09 actually
// copies the two bytes returned by 0x607E80 after selecting a quadrant.
static void snap_order_point(const MovementSystem& movement, IRng& rng, int& pc, int& pr,
                             std::int8_t& sx, std::int8_t& sy) {
    MovementSystem::SpotRing point;
    point.col = pc;
    point.row = pr;
    movement.spot_ring_snap(point, rng);
    pc = point.col;
    pr = point.row;
    sx = point.sx;
    sy = point.sy;
}

// 0x4E0AB0, 0x60B2D0(his Pos6, the HQ, 15) then 0x40681B =
// 0x608B00 (060/0060B2D0.txt: d = min(distance, 96 * 15) px on the 0x4056BE heading from his
// Pos toward the HQ; a coordinate whose offset reads >= 0x60 as a word moves the cell, the sub
// byte becomes the offset alone).
void OrderSystem::rtb_trip_point_60B2D0(const Entity& e, const GangDef& hq,
                                        const MovementSystem& movement, IRng& rng, int& pc, int& pr,
                                        std::int8_t& sx, std::int8_t& sy) const {
    pc = e.fine_col;
    pr = e.fine_row;
    const int dxp = 96 * (hq.hq_col - static_cast<int>(e.fine_col)) + hq.hq_sub_x - e.sub_x;
    const int dyp = 96 * (hq.hq_row - static_cast<int>(e.fine_row)) + hq.hq_sub_y - e.sub_y;
    const int dist = static_cast<int>(std::sqrt(static_cast<double>(dxp) * dxp +
                                                static_cast<double>(dyp) * dyp));
    const int rad = std::min(dist, 96 * 15);
    const std::uint8_t h = FireSystem::heading_to(dxp, dyp);
    const int ox = FireSystem::mul_sin(h, rad);
    const int oy = FireSystem::mul_cos(h, rad);
    if (static_cast<std::uint16_t>(ox) >= 0x60)
        pc = (96 * (pc + 200) + static_cast<std::int16_t>(ox)) / 96 - 200;
    if (static_cast<std::uint16_t>(oy) >= 0x60)
        pr = (96 * (pr + 200) + static_cast<std::int16_t>(oy)) / 96 - 200;
    snap_order_point(movement, rng, pc, pr, sx, sy);
}

// 3.E: 0x4CB870 (@0x4CB8B8-@0x4CB9F6). P = 0x4C67A0(this) is always his own Pos6
// (its only rewrite is guarded by an impossible cell-type test, 04C/004C67A0.txt), so 0x609130(P, me)
// is false and the dest is his Pos6; with his employer's +0x2D0 1440+ units away (0x60ACF0 >= 0x5A0)
// 0x60B2D0(dest, HQ, 15), else 0x60B470(dest, 15): 96 * 15 along the angle byte rand(0x279) on the
// sine table (the offset becomes the new sub byte, a carry past 96 moves the cell); then 0x40681B =
// 0x608B00. A gang with no HQ takes the random arm.
void OrderSystem::flee_host_point_4CB870(const Entity& e, const EntityStore& entities, const MovementSystem& movement, IRng& rng,
                                         int& pc, int& pr, std::int8_t& sx, std::int8_t& sy) const {
    pc = e.fine_col;
    pr = e.fine_row;
    // Outside buildings, back away from the average visible
    // threat in the seven-cell square. Keep the HQ fallback for no vector.
    if (fix_original_bugs_ && world_.grid) {
        const auto* here = world_.grid->at(e.fine_col, e.fine_row);
        if (here && (here->type == 0 || here->type > 10)) {
            int dx = 0, dy = 0;
            for (const auto& other : entities.all()) {
                if (other.kind != EntityKind::Person || !other.on_map() || !other.alive ||
                    other.custody || std::abs(int(other.fine_col) - pc) > 3 ||
                    std::abs(int(other.fine_row) - pr) > 3) continue;
                const int tag = other.raw_tag;
                if (!(tag >= 17 && tag <= 20) && !((tag == 28 || tag == 29 || tag == 31) &&
                    other.gang >= 0 && other.gang < kMaxGangs && other.gang != e.gang)) continue;
                if (!los_clear(*world_.grid, pc, pr, e.sub_x, e.sub_y,
                               other.fine_col, other.fine_row, other.sub_x, other.sub_y)) continue;
                dx += (pc - other.fine_col) * 96 + e.sub_x - other.sub_x;
                dy += (pr - other.fine_row) * 96 + e.sub_y - other.sub_y;
            }
            if (dx || dy) {
                // sqrt, not hypot: every system's sqrt rounds the same way, their hypots do not.
                const auto scale = 15.0 / std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dy) * dy);
                pc += static_cast<int>(std::round(dx * scale));
                pr += static_cast<int>(std::round(dy * scale));
                snap_order_point(movement, rng, pc, pr, sx, sy);
                return;
            }
        }
    }
    if (world_.gangs && e.gang >= 0 && static_cast<std::size_t>(e.gang) < world_.gangs->size()) {
        const GangDef& g = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
        if (g.hq_col >= 0 && g.hq_row >= 0) {
            const int dxp = 96 * (g.hq_col - static_cast<int>(e.fine_col)) + g.hq_sub_x - e.sub_x;
            const int dyp = 96 * (g.hq_row - static_cast<int>(e.fine_row)) + g.hq_sub_y - e.sub_y;
            const int dist = static_cast<int>(std::sqrt(static_cast<double>(dxp) * dxp +
                                                        static_cast<double>(dyp) * dyp));
            if (dist >= 0x5A0) {
                rtb_trip_point_60B2D0(e, g, movement, rng, pc, pr, sx, sy);
                return;
            }
        }
    }
    const std::uint8_t a = static_cast<std::uint8_t>(rng.next_u32());   // sub_408D96(0x279)
    const int rad = 96 * 15;
    const int ox = FireSystem::mul_sin(a, rad);
    const int oy = FireSystem::mul_cos(a, rad);
    if (static_cast<std::uint16_t>(ox) >= 0x60)
        pc = (96 * (pc + 200) + static_cast<std::int16_t>(ox)) / 96 - 200;
    if (static_cast<std::uint16_t>(oy) >= 0x60)
        pr = (96 * (pr + 200) + static_cast<std::int16_t>(oy)) / 96 - 200;
    snap_order_point(movement, rng, pc, pr, sx, sy);
}

int OrderSystem::kill_search_ask(const Entity& e, int col, int row, const Entity& man,
                                 const EntityStore& entities) const {
    const CityGrid* grid = world_.grid;
    if (!search_bar(grid, col, row)) return 0;
    // 0x4E1F00 L21 v19 = +0xB2, then walks the +0x114 list taking
    // max(member +0xB2), no life test. The mirror read is Entity::squad (the
    // list squad_intimidation / 0x4DE030 also walks); the head_index1 backrefs
    // differ only for a dissolved squad, whose +0x114 retail keeps.
    int skill = e.intimidation;
    {
        const auto& all = entities.all();
        for (const std::uint32_t m1 : e.squad)
            if (m1 > 0 && m1 <= all.size()) skill = std::max<int>(skill, all[m1 - 1].intimidation);
    }
    // a gang person (0x712D30, class 26..31) brings his faction; class 28 / 29 /
    // 31 hide by Stealth (+0xB0) >> 2. Anyone else is faction 15.
    // 0x4E1F00 compares 1Dh / 1Ch / 1Fh (@0x4E2023-@0x4E202B), so the
    // boss (class 30; raw_tag 31 here) hides 0, and @0x4E205A (cmp al, 1Eh) withholds
    // his exact cell.
    const int cls = person_class(man, index1_in(man, entities.all()), world_.gang_command);
    int g = 15, hide = 0;
    if (man.raw_tag >= 26 && man.raw_tag <= 31) {
        if (man.gang >= 0 && man.gang < kMaxGangs) g = man.gang;
        if (field_class(cls)) hide = man.stealth >> 2;
    }
    // the exact cell is not given for a class-30 man or one in an HQ.
    const bool exact = cls != 30 && !search_hq(grid, man.fine_col, man.fine_row);
    const int hg = (e.gang >= 0 && e.gang < kMaxGangs) ? e.gang : 15;
    // the occupants of HIS cell's object (0x61EF40 / 0x61EF60 on the object
    // 0x664D50 returns for +4 / +6 of the man, ecx = edi @0x4E207A) who are class 29 of
    // faction 15: v = skill + (res(his faction) - res(the asker's)) / 8 - hide, res the
    // occupant's 0x5A4400 ((hostility - fear + 256) >> 1; 128 for faction 15).
    const Cell* mc = search_object(grid, man.fine_col, man.fine_row);
    if (!mc) return 0;
    int found = 0;
    for (const Entity& p : entities.all()) {
        if (p.kind != EntityKind::Person || !p.on_map() || p.raw_tag != 29 || p.gang >= 0)
            continue;
        if (search_object(grid, p.fine_col, p.fine_row) != mc) continue;
        const int rg = g < kMaxGangs ? person_resistance(p, g) : 128;
        const int rh = hg < kMaxGangs ? person_resistance(p, hg) : 128;
        const int v = skill + (rg - rh) / 8 - hide;   // the signed / 8 rounds toward 0
        if (v > 16) {
            if (v >= 48 && exact) return 2;
            found = 1;
        }
    }
    return found;
}

namespace {
constexpr std::uint16_t kKillSearchStop = 80;   // 0x40124E(0, 80): the Stop under each search walk
}  // namespace

// 0x5DF4C0 (and its twin with a car, 0x5DE990) outside its search. The man's place is known while one of the hunter's
// gang sees him or did within the last 166 person ticks (L77, case 2), or the hunter does himself
// (order +0x20, vt+0xBC = 0x51A550: ten cells, both in the street, a clear line). A man seen going in is followed in: his
// building is then the place, and there the hunter stands in his cell. After that case 2 walks to
// the place where he was last seen, case 3 up to 20 cells toward him (0x60B2D0), and then a planned Kill goes to the
// search. One given on the street has the goal's mode 3 (0x4D6E40 @0x4D7320, person +0x150 & 0xC): the goal ends there,
// and the order fails (phase 1 L294 -> phase 2).
OrderSystem::KillPursuit OrderSystem::kill_pursuit(Slot& s, Entity& e, Order& o, const Entity& target, std::uint32_t ti1,
                                                   MovementSystem& movement) {
    const CityGrid* grid = world_.grid;
    const std::size_t idx = s.entity_index;
    if (!grid || e.gang < 0 || e.gang >= kMaxGangs) return KillPursuit::Chase;   // gridless tests: no sight, no streets
    const auto at_point = [&](int c, int r) {   // on the cell, or on the door cell where a walk to a building ends
        const int door = door_distance(movement, c, r);
        return door >= 0 && std::max(std::abs(c - static_cast<int>(e.fine_col)),
                                     std::abs(r - static_cast<int>(e.fine_row))) <= door;
    };
    const std::uint8_t phase = o.phase();
    const bool lost = phase == kOrderPhaseKillTrail || phase == kOrderPhaseKillNear;
    const bool walking = s.leg_active && movement.goto_active(idx);
    const bool indoors = search_building(grid, target.fine_col, target.fine_row);
    const bool in_his_cell =
        indoors && ((e.fine_col == target.fine_col && e.fine_row == target.fine_row) ||
                    (phase != 1 && !walking && s.chase_col != 0xFFFF &&
                     search_object(grid, s.chase_col, s.chase_row) == search_object(grid, target.fine_col, target.fine_row) &&
                     at_point(target.fine_col, target.fine_row)));
    const auto street = [&](const Entity& p) {
        const Cell* c = grid->at(p.fine_col, p.fine_row);
        return c && c->type == 0;
    };
    const bool sees = !target.aboard && street(e) && street(target) &&
                      std::abs(static_cast<int>(target.fine_col) - e.fine_col) < 10 &&
                      std::abs(static_cast<int>(target.fine_row) - e.fine_row) < 10 && los_between(e, target);
    if (in_his_cell || sees || target.seen_cooldown[static_cast<std::size_t>(e.gang)] != 0) {
        if (lost || phase == 1) {
            if (lost) {
                movement.cancel_goto(idx);
                s.leg_active = false;
            }
            s.wait_ticks = 0;
            o.set_phase(2);
        }
        return KillPursuit::Chase;
    }
    const auto walk = [&](int c, int r) {
        s.chase_col = static_cast<std::uint16_t>(c);
        s.chase_row = static_cast<std::uint16_t>(r);
        s.leg_active = false;
        int dc = c, dr = r;
        if (door_distance(movement, c, r, &dc, &dr) < 0) return;
        movement.ensure_agent(idx);
        if (!movement.order_goto(idx, dc, dr)) return;
        movement.set_run(idx, true);   // speed byte 1 on each of these walks
        s.leg_active = true;
        reset_pursuit_walk(s, e, movement);
    };
    const bool given_in_street = e.week_order_mode != 0;
    if (!lost) {
        s.wait_ticks = 0;
        if (phase == 1 && !given_in_street && !kill_place_known(world_, target, ti1)) {   // case 0 L175
            o.set_phase(kOrderPhaseKillSearch);
            movement.cancel_goto(idx);
            s.leg_active = false;
            s.chase_col = s.chase_row = 0xFFFF;
            return KillPursuit::Wait;
        }
        o.set_phase(kOrderPhaseKillTrail);
        if (!walking || s.chase_col != target.fine_col || s.chase_row != target.fine_row)
            walk(target.fine_col, target.fine_row);
        return KillPursuit::Wait;
    }
    if (walking) return KillPursuit::Wait;
    if (phase == kOrderPhaseKillTrail) {
        // CHOICE (named): a walk that found no way counts as arrived; the original orders it again for ever.
        o.set_phase(kOrderPhaseKillNear);
        int pc = e.fine_col, pr = e.fine_row;
        step_toward_60B2D0(target, e.sub_x, e.sub_y, 20 * 96, movement, pc, pr);
        walk(pc, pr);
        return KillPursuit::Wait;
    }
    s.leg_active = false;
    s.chase_col = s.chase_row = 0xFFFF;
    if (given_in_street) return KillPursuit::Failed;
    o.set_phase(kOrderPhaseKillSearch);   // case 3 L310
    return KillPursuit::Wait;
}

bool OrderSystem::kill_search(Slot& s, Entity& e, Order& o, const Entity& target,
                              MovementSystem& movement, const EntityStore& entities) {
    const CityGrid* grid = world_.grid;
    const std::size_t idx = s.entity_index;
    // A: the pursuit goal runs only on a team head (class 28 / 31) or a police
    // sergeant / F.B.I. senior (18 / 20): 0x5DF4C0 switches on the holder's class byte
    // (this[10]) and its default arm returns (L171) with nothing done. A hood (29) or the
    // command (30) holds the order and never searches (0x6F22D0 / 0x6D7C80 do not call 0x406E2E).
    {
        const int hc = person_class(e, index1_in(e, entities.all()), world_.gang_command);
        if (hc != 18 && hc != 20 && hc != 28 && hc != 31) {
            sim_log("kill: holder class %d runs no goal 6 (0x5DF4C0 L171)", hc);
            return false;
        }
    }
    const auto to_phase2 = [&] {
        o.set_phase(2);
        movement.cancel_goto(idx);
        s.leg_active = false;
        s.wait_ticks = 0;
        return false;
    };
    // the hunter's gang has slotted him (person +0x5C + gang, the
    // 166-tick sighting): phase 2 at his cell. The recode's phase 2 walks to where he is.
    if (e.gang >= 0 && e.gang < kMaxGangs && target.seen_cooldown[static_cast<std::size_t>(e.gang)] != 0)
        return to_phase2();
    // A walk is live (a leg an interloper cancelled is neither done nor live).
    const bool walking = s.leg_active && movement.goto_active(idx);
    const bool have_point = s.chase_col != 0xFFFF;
    // On the point's cell, or on its door cell: the recode's walkers stop on a building's
    // door cell (chase_target's arrival).
    const auto at_point = [&](int c, int r) {
        const int door = door_distance(movement, c, r);
        if (door < 0) return false;
        return std::max(std::abs(c - static_cast<int>(e.fine_col)),
                        std::abs(r - static_cast<int>(e.fine_row))) <= door;
    };
    // (0x5DF4C0): he stands in the man's cell and it is a building
    // (0x6064C0): phase 4, the way in (the recode's phase 2 indoor branch resolves the entry
    // on his door cell). Retail tests it on every call, before the phase switch: the exact
    // cell ((2)), and the recode's walkers, which stop on a building's door cell,
    // on that door cell after a walk to his cell.
    if (search_building(grid, target.fine_col, target.fine_row) &&
        ((e.fine_col == target.fine_col && e.fine_row == target.fine_row) ||
         (!walking && have_point &&
          search_object(grid, s.chase_col, s.chase_row) ==
              search_object(grid, target.fine_col, target.fine_row) &&
          at_point(target.fine_col, target.fine_row))))
        return to_phase2();
    if (walking) return false;   // the walk goal runs
    if (s.leg_active && have_point) {
        if (!kill_never_gives_up(e) && movement.goto_done(idx) && !movement.goto_arrived(idx) &&
            !search_bar(grid, s.chase_col, s.chase_row)) {
            // A gang hunter's search picks the next point (0x5DF4C0).
            // The walk to his cell gave up (no route to it): the approach fails and the
            // order ends, the recode's shape for every person chase (chase_target,)
            // so a hunter does not plan the same walk for ever.
            s.leg_active = false;
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            o.set_phase(4);
            return true;
        }
        // The walk goal's arrival reveals its cell (0x4DD1B0).
        if (movement.goto_arrived(idx)) reveal_arrival(e, s.chase_col, s.chase_row);
    }
    s.leg_active = false;
    // B (0x5DF4C0): the search walk is pushed over a Stop goal,
    // 0x40124E = 0x565C30(0, 80) (kind 1, +8 := 80; @0x5DF950-@0x5DF955 ecx = the goal's own
    // list), and the goal returns while that list is non-empty (L232). The walk runs first, the
    // Stop after it: every point reached is held 80 units of tickScale (0x5D2740 case 1 mode
    // 0,)
    // before the next pick. Slot::wait_ticks stands for that Stop (set when the
    // point is chosen, counted down only here, once the walk is over).
    if (waiting(s.wait_ticks)) return false;
    // L220 0x60B900: is his point a bar? (He stands in the bar he walked to.)
    const bool at_bar =
        have_point && search_bar(grid, s.chase_col, s.chase_row) && at_point(s.chase_col, s.chase_row);
    int hc = e.fine_col, hr = e.fine_row, hsx = e.sub_x, hsy = e.sub_y;
    if (at_bar) {
        hc = s.chase_col;
        hr = s.chase_row;
        hsx = hsy = 48;
    }
    int pc = hc, pr = hr;
    if (!at_bar) {
        kill_search_point(e, hc, hr, hsx, hsy, &target, o, movement, pc, pr);
        s.wait_ticks = kKillSearchStop;
    } else {
        switch (kill_search_ask(e, hc, hr, target, entities)) {
            case 0:   // the next bar from here
                kill_search_point(e, hc, hr, hsx, hsy, nullptr, o, movement, pc, pr);
                s.wait_ticks = kKillSearchStop;
                break;
            case 1:   // a closer point; not a bar (his own cell) -> phase 2
                kill_search_point(e, hc, hr, hsx, hsy, &target, o, movement, pc, pr);
                if (!search_bar(grid, pc, pr)) return to_phase2();   // no Stop
                s.wait_ticks = kKillSearchStop;   // a bar point is held too
                break;
            default:   // 2: his cell, phase 2
                return to_phase2();
        }
    }
    // L226 / L241 / L254: walk there (0x5E03A0). A point with no walkable cell within two
    // is not walked to; the next tick picks again.
    s.chase_col = static_cast<std::uint16_t>(pc);
    s.chase_row = static_cast<std::uint16_t>(pr);
    int dc = pc, dr = pr;
    if (door_distance(movement, pc, pr, &dc, &dr) < 0) return false;
    movement.ensure_agent(idx);
    if (movement.order_goto(idx, dc, dr)) {
        s.leg_active = true;
        // S33 ((3)): the search's walks run. 0x5DF4C0 phase 1 passes speed byte 1
        // to 0x407068 = 0x564060 on each of them (export L232 / L248 / L265: to
        // 0x4E2130(man), to the next bar, to the closer point), as the pursuit (S32.4).
        movement.set_run(idx, true);
        reset_pursuit_walk(s, e, movement);
    }
    return false;
}

namespace {

// The cell a walk home can end on. Home (a station, a hideout) is a
// cell inside a building, which the recode's walkers do not enter: the walk
// goes to the nearest walkable cell of its radius 1..2 ring (the door cell
// every approach leg uses), one the walker can reach when there is one.
// false = no walkable cell within two cells of home.
bool home_door_cell(const MovementSystem& movement, int from_col, int from_row, int col,
                    int row, int& out_col, int& out_row) {
    if (movement.walkable(col, row)) {
        out_col = col;
        out_row = row;
        return true;
    }
    bool any = false;
    for (int radius = 1; radius <= 2; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!movement.walkable(col + dx, row + dy)) continue;
                if (!any) {
                    out_col = col + dx;
                    out_row = row + dy;
                    any = true;
                }
                if (movement.reachable(from_col, from_row, col + dx, row + dy)) {
                    out_col = col + dx;
                    out_row = row + dy;
                    return true;
                }
            }
    return any;
}

// The F.B.I. detail's captive whose crew is held with him, a class
// 28 / 31 (0x4D9FB0 / 0x49A530 LABEL_102 and the two deliveries' `class byte == 28 || 31`
// tests, 0x583DC0 @0x584334 / 0x580360 L202). The recode's class 30 (the gang command) is
// never the escorted captive (raid_hold_command), so the raw tag says it.
bool detail_crew_head(const Entity& t) {
    return t.kind == EntityKind::Person && (t.raw_tag == 28 || t.raw_tag == 31);
}

// His +0x114 men as the deliveries walk them (index + 1): the live persons of his crew list
// (crew_list: the same list the crime filer and the challenge forward read;
// it was Entity::squad, the order system's following set, emptied when a record ends while
// retail's 0x4C5D70 keeps the +0x114 men) on the map or already in custody. Reduction
// (named): a man aboard a car is left out (the submit holds him only on foot,
// World::raid_hold_crew).
std::vector<std::uint32_t> detail_crew(const std::vector<Entity>& all, const Entity& head) {
    std::vector<std::uint32_t> out;
    if (all.empty() || &head < all.data() || &head >= all.data() + all.size()) return out;
    const auto head1 = static_cast<std::uint32_t>(&head - all.data()) + 1;
    for (const std::uint32_t m1 : crew_list(all, head1)) {
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.alive || m.aboard) continue;
        out.push_back(m1);
    }
    return out;
}

// 0x4C5F70, the captive's vt+0xD0 (class 28 vtable 0x77EF60 + 0xD0 and class 31 0x77E848 +
// 0xD0 both = 0x404DA4): every man of his +0x114 list whose order (+0x54) is not of kind 4
// has as top goal a wait-forever Stop, a Tail over one, a goal 0xC or a goal 0xD with +8 == 0
// at phase 7 (a man with no top goal fails). The submit gave each held man a walk
// (0x564060) over a goal 12 (0x565790(0, 12000, detail)), so he is gathered once that walk is
// over, arrived or not; the recode's walk is his directed goto. A man the submit did not hold
// under this escort has no recode goal to read and passes (reduction, named).
bool detail_crew_gathered(const std::vector<Entity>& all, const Entity& head,
                          std::uint32_t officer1, const MovementSystem& movement) {
    for (const std::uint32_t m1 : detail_crew(all, head)) {
        const Entity& m = all[m1 - 1];
        if (m.custody || m.escort_officer != officer1) continue;
        if (movement.goto_active(m1 - 1)) return false;
    }
    return true;
}

}  // namespace

// Arrest escort (spec §5.4): chase like a kill order but cuff on contact
// (Person_Arrest 0x4616D0: flags |= Arrested, goals flushed, follow order),
// then walk the captive to the station and insert into custody (0x580360).
bool OrderSystem::execute_arrest(Slot& s, Entity& e, const Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    Entity* target = nullptr;
    if (o.target_index1 > 0 && o.target_index1 <= all.size())
        target = &all[o.target_index1 - 1];
    if (!target || !target->alive || target->custody) {
        s.phase = 0;
        return true;   // gone / already banked: complete
    }
    // Lane squads r4 (5): the squad's goal 32 on a gang command, whom the
    // challenge held standing (0x4616D0's class-30 arm: +0x84 |= 0x80, nothing else; case 0x1E
    // then a Stop(0, 10000) on him). 0x746950: phase 0 (LABEL_42) walks the squad to his
    // position; phase 1 with no group (+0xB8; the 0x68 group record is not modelled) sends it to
    // the station (+0x8C + 3816) and phase 3 banks only once he stands on the station cell too
    // (0x403F80 = pos6_Equal); else Stop(1, 0) and the think, every update. Nothing walks him
    // there (he is not cuffed or led: the follow 0x402DB0(0, 12000, holder) is 0x4616D0's non-30
    // arm), so the squad waits at the station until the weekly 0x7425E0 takes the goal.
    // Lane squads r15 (the escort car): 0x746950 phase 0 sends the squad's
    // car to the captive's point (the squad's +0xB8, else 0x5737D0's new one at the station,
    // @0x7469C7-@0x746C14) and case 1 with it (+0xB8 != 0) is Stop(0, 12000, captive) + vt+0x80
    // on every update (@0x746DBB-@0x746DD9): the squad waits where it stands. The car's arrival
    // is code 6 on the squad (0x745E70: the goal-32 phase := 2), and case 2 (@0x746E2E-@0x746EB4)
    // sends the squad to the station (0x744A70 / 0x40131B) and seats the captive's car word on
    // the car; phase 3 is the bank. Phase 2 of the recode's slot is that wait. No car or send
    // failed: case 1's else arm, the walk to the station (@0x746DE4).
    // Lane squads r17: the F.B.I. detail's goal 32 (0x583DC0) is the same machine: case 0 @0x583E37-@0x583E4F
    // sends the detail's car (+0xB4) to the captive (0x617010), case 1 with it is Stop(0, 12000,
    // captive) (@0x5841EF), the car's arrival is code 6 (0x583400 case 6 (a3 == 6): kind 32 -> phase := 2) and
    // case 2 (@0x58424D) seats the captive's car word := the car (@0x58428B-@0x5842AD). Same Slot
    // phase 2; the callbacks differ.
    const bool fbi_detail = (o.flags & kOrderFbiDetail) != 0;
    const bool escort_car_goal = (o.flags & (kOrderPoliceSquad | kOrderFbiDetail)) != 0;
    if (escort_car_goal && world_.driving && world_.driving->riding(s.entity_index))
        return false;
    // 0x746950 0x583DC0: the force's station
    // is independent of the officer's home. After a ride take the
    // final walk, even if the car resolved an offset stop.
    const auto station_leg = [&](int& c, int& r) {
        int sc = -1, sr = -1;
        if (!escort_car_goal || !world_.escort_station ||
            !world_.escort_station(fbi_detail, sc, sr)) return false;
        c = sc;
        r = sr;
        if (s.phase != 1 || !world_.escort_ride ||
            !world_.escort_ride(s.entity_index, o.target_index1 - 1, fbi_detail, c, r))
            return false;
        s.phase = 3;
        return true;
    };
    if (s.phase == 2 && escort_car_goal) {
        const bool arrived = fbi_detail
                                 ? (world_.fbi_escort_car_arrived &&
                                    world_.fbi_escort_car_arrived(s.entity_index))
                                 : (world_.police_escort_car_arrived &&
                                    world_.police_escort_car_arrived(s.entity_index));
        if (arrived) {
            s.stop12 = false;
            s.stop12_hold = false;
            s.stop12_crew = false;
            s.stop12_count = 0;
            s.stop12_target1 = 0;
            if (fbi_detail) {
                if (world_.fbi_escort_car_seat)
                    world_.fbi_escort_car_seat(s.entity_index, o.target_index1 - 1);
            } else if (world_.police_escort_car_seat) {
                world_.police_escort_car_seat(s.entity_index, o.target_index1 - 1);
            }
            s.phase = 1;
            s.leg_active = false;
            s.scan_count = 0;
            return false;
        }
        if (!s.stop12) stop12_push(s, week_time(), o.target_index1);
        movement.cancel_goto(s.entity_index);
        (void)stop12_update(s, e, movement, rng);
        return false;
    }
    const auto send_escort_car = [&]() {
        if (!escort_car_goal) return false;
        const bool sent =
            fbi_detail ? (world_.fbi_escort_car_send &&
                          world_.fbi_escort_car_send(s.entity_index, target->fine_col,
                                                     target->fine_row))
                       : (world_.police_escort_car_send &&
                          world_.police_escort_car_send(s.entity_index, target->fine_col,
                                                        target->fine_row));
        if (!sent) return false;
        s.phase = 2;
        s.leg_active = false;
        s.scan_count = 0;
        movement.cancel_goto(s.entity_index);
        stop12_push(s, week_time(), o.target_index1);
        return true;
    };
    if (target->held_standing && (o.flags & kOrderPoliceSquad) != 0) {
        if (s.phase == 0) {
            const int range = std::max(
                std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                std::abs(static_cast<int>(target->fine_row) - e.fine_row));
            if (range <= 1) {
                if (send_escort_car()) return false;
                s.phase = 1;
                s.leg_active = false;
                s.scan_count = 0;
                movement.cancel_goto(s.entity_index);
                return false;
            }
            if (!s.leg_active || movement.goto_done(s.entity_index)) {
                movement.ensure_agent(s.entity_index);
                if (!movement.order_goto(s.entity_index, target->fine_col, target->fine_row)) {
                    s.phase = 1;   // no walk to him: on to the station
                    return false;
                }
                s.leg_active = true;
                // Lane squads r12: 0x746950 phase 0 routes each man after the head (0x401B5E).
                if (world_.police_squad_route_men)
                    world_.police_squad_route_men(s.entity_index, target->fine_col,
                                                  target->fine_row, false);
            }
            return false;
        }
        if (!s.leg_active) {
            movement.ensure_agent(s.entity_index);
            int dc = s.anchor_col, dr = s.anchor_row;
            if (station_leg(dc, dr)) return false;
            const int sc = dc, sr = dr;
            const bool home = home_door_cell(movement, e.fine_col, e.fine_row, sc, sr, dc, dr);
            if (home) walk_to_door(movement, sc, sr, dc, dr);
            if (home && movement.order_goto(s.entity_index, dc, dr)) {
                s.leg_active = true;
                // Phase 1: 0x40131B then vt+0xC8 (the men copy the head's walk).
                if (world_.police_squad_route_men) world_.police_squad_route_men(s.entity_index, dc, dr, true);
            } else {
                s.scan_count = 8;   // no walk home: he stands where he is (Stop(1, 0))
            }
        }
        return false;   // case 3: the captive never comes; the weekly ends the goal
    }

    if (s.phase == 0) {
        // Chase phase: close to contact (adjacent cell).
        const int range = std::max(
            std::abs(static_cast<int>(target->fine_col) - e.fine_col),
            std::abs(static_cast<int>(target->fine_row) - e.fine_row));
        if (range <= 1) {
            target->arrested = true;
            target->escort_officer = static_cast<std::uint32_t>(s.entity_index) + 1;
            movement.cancel_goto(o.target_index1 - 1);
            // 0x4616D0 empties the suspect's goal stack
            // (0x407FD1) before it pushes the follow, and the step is the walk goal's
            // (0x5D2740): he stops where he stands, not at his leg's end.
            movement.halt_walk(*target, o.target_index1 - 1, rng);
            // A hold, so the release gives him back the state he
            // had (MovementSystem::hold); a plain set_controlled(true) left
            // every released man uncontrolled, a civilian among them.
            movement.hold(o.target_index1 - 1);
            // Round 10: 0x4616D0 (not a class 30; also 0x4D9FB0 / 0x49A530
            // LABEL_102's head arm, L462 / L446, a raid detail's captive): Stop(0, 12000, holder)
            // as his emptied order's goal (hold_stop12). A civilian has no vt+0x104 (0x7803C0
            // ends at +0xF8).
            if (target->raw_tag != 16 && (fix_original_bugs_ ||
                person_class(*target, o.target_index1, world_.gang_command) != kClassCommand))
                hold_stop12(o.target_index1 - 1, static_cast<std::uint32_t>(s.entity_index) + 1);
            // The F.B.I. detail books nothing at the cuff and
            // solves nothing anywhere: its goal 32 books the F.B.I. docket's press record at
            // the station (0x583DC0 case 3 @0x5843B8-@0x5843D8, the bank below), and neither
            // it nor the submit (0x4D9FB0 LABEL_102) touches a crime's state.
            // Nor does the street escort. Retail's class 17
            // has no bank of its own; the police escort is the tag-18 squad's goal 32
            // (0x746950), whose station bank (case 3, below) appends him and books the police
            // docket's press record, and a police crime is solved only by its investigation
            // squad's weekly roll (JusticeSystem::police_investigation_weekly, 0x7425E0). The
            // cuff's insert (mark_suspect_captured) is gone.
            s.phase = 1;
            s.scan_count = 0;   // The home leg's retries
            s.leg_active = false;
            movement.cancel_goto(s.entity_index);
            (void)send_escort_car();   // lane squads r15: phase 0's car, phase 1 waits for it
            return false;
        }
        const int drift =
            std::max(std::abs(static_cast<int>(target->fine_col) - s.chase_col),
                     std::abs(static_cast<int>(target->fine_row) - s.chase_row));
        // The leg gave up and he has not moved: no route reaches him. Give up, as
        // the two arms below do for a sealed man and a refused leg; he stays
        // wanted and the next pairing may send an officer again. The recode's
        // choice: retail's street-cop pursuit (0x5DE990, read in part) was not
        // settled for this case.
        if (s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
            !movement.goto_arrived(s.entity_index))
            return true;
        if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
            int tc = target->fine_col, tr = target->fine_row;
            if (!movement.walkable(tc, tr)) {
                bool found = false;
                for (int radius = 1; radius <= 2 && !found; ++radius)
                    for (int dy = -radius; dy <= radius && !found; ++dy)
                        for (int dx = -radius; dx <= radius && !found; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius)
                                continue;
                            if (movement.walkable(target->fine_col + dx,
                                                  target->fine_row + dy)) {
                                tc = target->fine_col + dx;
                                tr = target->fine_row + dy;
                                found = true;
                            }
                        }
                if (!found) return true;   // sealed: give up
                // S39: the street pursuit 0x5DE990 routes through 0x5E03A0 -> 0x407068 =
                // 0x564060: a built cell's door point (walk_to_door).
                walk_to_door(movement, target->fine_col, target->fine_row, tc, tr);
            }
            movement.ensure_agent(s.entity_index);
            const bool first_leg = !s.leg_active;
            if (!movement.order_goto(s.entity_index, tc, tr)) return true;
            s.leg_active = true;
            s.chase_col = target->fine_col;
            s.chase_row = target->fine_row;
            // Lane squads r12: 0x746950 phase 0 routes each man after the head once (0x401B5E);
            // the recode's chase re-plans as the captive drifts and the men are not re-routed
            // (reduction, named).
            if (first_leg && (o.flags & kOrderPoliceSquad) != 0 && world_.police_squad_route_men)
                world_.police_squad_route_men(s.entity_index, tc, tr, false);
        }
        return false;
    }

    // Escort phase: walk to the station (anchor); the captive is dragged one
    // step behind the officer (the original's 12000-tick follow order).
    target->fine_col = e.fine_col;
    target->fine_row = e.fine_row;
    target->sub_x = static_cast<std::int8_t>(e.sub_x > 40 ? e.sub_x - 24 : e.sub_x + 24);
    target->sub_y = e.sub_y;
    const auto bank = [&](bool at_station) {
        target->custody = true;
        if (fix_original_bugs_) target->car_slot1 = 0;
        target->escort_officer = 0;
        movement.set_controlled(o.target_index1 - 1, false);
        // The F.B.I. detail's goal 32 at the station
        // (0x583DC0 case 3, @0x58436A / @0x5843A4) appends its captive to the force's +0xF8
        // list (0x40829C = 0x434960, which skips a man already on it), the F.B.I.'s +0xB0
        // (JusticeSystem::fbi_custody), so the F.B.I. weekly 0x4F4340 decides his release
        // and the police pass leaves him alone. The on-the-spot bank (the recode's CHOICE
        // for a walk home that never arrives) stands in for the same delivery.
        // For a class 28 / 31 captive every man of his +0x114 list
        // goes on first (@0x584371-@0x58438A), then he (@0x5843A4) and his +0xA4 := 0
        // (@0x5843AE; the recode's escort_officer, cleared above). The recode's custody is
        // the +0xF8 append's mapping, so each crew man appended is in custody (off the map)
        // and out of the escort's hold; retail moves none of them here (no setPos), so he
        // keeps the cell he stood on.
        // Then the F.B.I. docket's crime naming the captive
        // (0x402DA6 = 0x4F7FC0, @0x5843C7, ecx = the detail's +0x8C) gets the type-9 press
        // record (0x40486D = 0x438C80, @0x5843D8); no crime is solved, no suspect added.
        if ((o.flags & kOrderFbiDetail) != 0 && world_.justice) {
            std::vector<std::uint32_t>& list = world_.justice->fbi_custody();
            const auto append = [&list](std::uint32_t who1) {
                if (std::find(list.begin(), list.end(), who1) == list.end())
                    list.push_back(who1);
            };
            if (detail_crew_head(*target)) {
                for (const std::uint32_t m1 : detail_crew(all, *target)) {
                    append(m1);
                    Entity& m = all[m1 - 1];
                    if (!m.custody) {
                        movement.cancel_goto(m1 - 1);
                        movement.set_controlled(m1 - 1, false);
                    }
                    m.arrested = true;
                    m.custody = true;
                    if (fix_original_bugs_) m.car_slot1 = 0;
                    m.escort_officer = 0;
                }
            }
            append(o.target_index1);
            world_.justice->book_press_record(
                o.target_index1, world_.justice->fbi_docket_crime(o.target_index1));
        } else if (world_.justice) {
            // The police escort's bank, the tag-18 squad's
            // goal 32 at the station (0x746950 case 3, from the station-cell test @0x746EC3):
            // him onto the police's list (0x40829C @0x746F4B, a class 28 / 31 at @0x746F85;
            // the recode's custody, set above), then the police docket's crime naming him
            // (0x40466A = 0x578A30, @0x746FA8) gets the type-9 press record (0x40486D =
            // 0x438C80, @0x746FB9). No crime is solved.
            // C4: a class 28 / 31 captive's +0x114 men go on first (@0x746F6B), each
            // as the F.B.I. bank's (the recode's custody; retail moves none here).
            if (detail_crew_head(*target)) {
                for (const std::uint32_t m1 : detail_crew(all, *target)) {
                    Entity& m = all[m1 - 1];
                    if (!m.custody) {
                        movement.cancel_goto(m1 - 1);
                        movement.set_controlled(m1 - 1, false);
                    }
                    m.arrested = true;
                    m.custody = true;
                    if (fix_original_bugs_) m.car_slot1 = 0;
                    m.escort_officer = 0;
                }
            }
            world_.justice->book_press_record(
                o.target_index1, world_.justice->police_docket_crime(o.target_index1));
        }
        s.phase = 0;
        s.scan_count = 0;
        s.leg_active = false;
        if (world_.telemetry) {
            world_.telemetry->count_arrest();
            if (at_station)
                sim_log("arrest: tag-%u of gang %d banked at the station",
                        target->raw_tag, target->gang);
            else
                sim_log("arrest: tag-%u of gang %d in custody (on the spot)",
                        target->raw_tag, target->gang);
        }
        telegram_event(TelegramKind::Arrested, o.target_index1);
        return true;
    };
    // Retail's escort (0x583DC0 phase 3, 058/00583DC0.txt) puts the
    // suspect into custody only when the officer stands on the station cell
    // (his force's +344 / +346) and the suspect has come up; from anywhere
    // else phase 2 routes to the station again. The leg went to the anchor
    // itself, a cell inside the station that no walk reaches, and goto_done
    // was taken for the arrival: the first plan gave up and the suspect was
    // "banked at the station" on the cell where he was cuffed. The leg goes
    // to the station's door cell (home_door_cell: the recode's walkers do
    // not enter built cells) and the bank waits for the arrival.
    if (!s.leg_active) {
        movement.ensure_agent(s.entity_index);
        int dc = s.anchor_col, dr = s.anchor_row;
        if (station_leg(dc, dr)) return false;
        const int sc = dc, sr = dr;
        const bool home = home_door_cell(movement, e.fine_col, e.fine_row, sc, sr, dc, dr);
        if (home) walk_to_door(movement, sc, sr, dc, dr);
        if (!home || !movement.order_goto(s.entity_index, dc, dr))
            return false;   // lane squads r13: no on-the-spot bank (retail: phase 2 routes again)
        s.leg_active = true;
        // Lane squads r12: phase 1's 0x40131B and vt+0xC8, the men copy the head's walk.
        if ((o.flags & kOrderPoliceSquad) != 0 && world_.police_squad_route_men)
            world_.police_squad_route_men(s.entity_index, dc, dr, true);
    } else if (movement.goto_done(s.entity_index)) {
        // At the station a class 28 / 31 captive also needs his own
        // vt+0xD0 (0x4C5F70, his crew gathered, @0x58433F-@0x58434B); until then the detail
        // stands there (the default case) and asks again next tick.
        if (movement.goto_arrived(s.entity_index)) {
            // Lane squads r10: 0x746950 case 3 (@0x746EC3-@0x746F4B): at the station the squad's
            // vt+0xD0 (0x744FE0, every +0x98 man idle) must hold before the captive is handed
            // in; else Stop(1, 0) and vt+0x80, the squad asks again on its next update. The
            // recode's Stop is this return (the Stop(1, 0) clears itself once the men are free,
            // 0x743CE0; reduction, named: the frame gate and idle pick are not run).
            if ((o.flags & kOrderPoliceSquad) != 0 && world_.police_men_idle &&
                !world_.police_men_idle(s.entity_index))
                return false;
            // C4: the police squad's goal 32 tests it too (0x746950 case 3 @0x746F08+).
            if ((o.flags & (kOrderFbiDetail | kOrderPoliceSquad)) != 0 &&
                detail_crew_head(*target) &&
                !detail_crew_gathered(all, *target, static_cast<std::uint32_t>(s.entity_index) + 1,
                                      movement))
                return false;
            return bank(true);
        }
        // The walk home gave up. Retail routes again from where he stands (phase 3 -> 2) with no
        // bound (lane squads r13: the recode's eight-leg CHOICE and its on-the-spot bank are gone).
        s.leg_active = false;
        // Lane squads r13: the CHOICE bound (eight legs, then the bank on the spot) is gone; retail has none.
    }
    return false;
}

// 0x580360, the head of the F.B.I. detail's
// weekly (vt+0x50 of the detail vtable 0x77FD68, thunk 0x405939), which 0x4F4340 runs over
// the F.B.I.'s +0x70 details after its +0xD0 records and before its +0xB0 custody walk. With
// a captive (+0xB8):
//  - his goal +0x54 is deleted (@0x58041E); class 27's +0xEC and class 26's +0xAC are zeroed
//    (KIT1: the car entities on his list go on no list, as the custody walks do);
//  - with the case +0xBC (@0x580475): onto the force's +0xF8 list (@0x58048C; 0x434960 skips
//    a man already on it), 0x723A10(case, him) (he becomes one of its suspects), the press
//    record 0x438C80 on the case and vt+4(force + 0x158) = 0x5D1E50, a setPos to the station
//    point (@0x580625 - @0x580645);
//  - with none: the police docket's crime naming him (0x40466A = 0x578A30, @0x5804C3); with
//    one, the same append, the press record on it and the setPos, no suspect added;
//  - with neither, only his goal is gone;
//  - then +0xB8 := 0 (@0x580648): the detail holds no captive, and its goal 32 (0x583DC0, which
//    ends on a null +0xB8) is over at its next tick.
// The recode's detail is the raid squad's escorting officer; the case rides his order
// (Order::money, from RaidSquad::case_serial). A delivered captive is the recode's custody
// (the station bank's mapping), placed at the escort's station anchor, off the escort and on
// the F.B.I.'s list; the officer's order ends here. The recode's chase (slot phase 0) is its
// approach to a man retail's detail already holds (0x4D9FB0 LABEL_102 sets his bit 0x80 at the
// submit), so he is delivered as well and is held (arrested) from then on.
// Reductions (named): the walk is the officers' slot order, not the +0x70 list order; a
// captive (or a crew man) with neither a case nor a police crime keeps bit
// 0x80 in retail, while the recode's escort upkeep frees him once the escort is
// gone; the Arrested telegram and the arrest count go with the delivery, as with the
// recode's station bank (retail sends "I've been arrested!" at the submit).
void OrderSystem::fbi_detail_weekly(MovementSystem& movement, EntityStore& entities) {
    auto& all = entities.all_mutable();
    for (Slot& s : slots_) {
        const Order* o = s.q.current();
        if (!o || o->kind != OrderKind::ArrestEscort || (o->flags & kOrderFbiDetail) == 0)
            continue;
        if (s.entity_index >= all.size() || !all[s.entity_index].alive) continue;
        const std::uint32_t t1 = o->target_index1;
        if (t1 == 0 || t1 > all.size()) continue;
        Entity& t = all[t1 - 1];
        if (t.kind != EntityKind::Person || !t.alive || t.custody) continue;
        const std::uint32_t case_serial = static_cast<std::uint32_t>(o->money);
        // His +0x114 list as it stands; the recode's clear() below
        // dissolves it, retail's goal delete (@0x58041E) does not.
        const std::vector<std::uint32_t> crew =
            detail_crew_head(t) ? detail_crew(all, t) : std::vector<std::uint32_t>{};
        clear(t1 - 1);
        movement.cancel_goto(t1 - 1);
        // A class 28 / 31's +0x114 men first (@0x5804D7-@0x5805AB),
        // each as he is: with the case, onto the +0xF8 list (@0x580510), 0x723A10(case, him)
        // (@0x58051E, ecx = +0xBC), the press record on the case (@0x580537) and the setPos to
        // the station point (@0x580542); without, the police docket's crime naming him
        // (@0x580557) and with one the same append, press and setPos, no suspect added; with
        // neither he is left as he is. Their goals are not touched (only the captive's go);
        // the recode's custody at the station anchor stands for the list and the setPos.
        if (!crew.empty() && world_.justice) {
            std::vector<std::uint32_t>& list = world_.justice->fbi_custody();
            for (const std::uint32_t m1 : crew) {
                Entity& m = all[m1 - 1];
                const std::uint32_t mc =
                    case_serial != 0 ? case_serial : world_.justice->police_docket_crime(m1);
                if (mc == 0) continue;
                if (std::find(list.begin(), list.end(), m1) == list.end()) list.push_back(m1);
                if (case_serial != 0)
                    world_.justice->add_case_suspect(case_serial, m1, m.gang >= 0 ? m.gang : 15);
                world_.justice->book_press_record(m1, mc);
                if (!m.custody) {
                    movement.cancel_goto(m1 - 1);
                    movement.set_controlled(m1 - 1, false);
                }
                m.arrested = true;
                m.custody = true;
                if (fix_original_bugs_) m.car_slot1 = 0;
                m.escort_officer = 0;
                m.fine_col = s.anchor_col;
                m.fine_row = s.anchor_row;
                m.sub_x = 48;
                m.sub_y = 48;
            }
        }
        if (t.raw_tag == 27 || t.raw_tag == 26) unlink_held_cars(all, t1);
        std::uint32_t crime = case_serial;
        if (crime == 0 && world_.justice) crime = world_.justice->police_docket_crime(t1);
        if (crime != 0 && world_.justice) {
            std::vector<std::uint32_t>& list = world_.justice->fbi_custody();
            if (std::find(list.begin(), list.end(), t1) == list.end()) list.push_back(t1);
            if (case_serial != 0)
                world_.justice->add_case_suspect(case_serial, t1, t.gang >= 0 ? t.gang : 15);
            world_.justice->book_press_record(t1, crime);
            t.arrested = true;
            t.custody = true;
            if (fix_original_bugs_) t.car_slot1 = 0;
            t.escort_officer = 0;
            movement.set_controlled(t1 - 1, false);
            t.fine_col = s.anchor_col;
            t.fine_row = s.anchor_row;
            t.sub_x = 48;
            t.sub_y = 48;
            if (world_.telemetry) {
                world_.telemetry->count_arrest();
                sim_log("arrest: tag-%u of gang %d delivered to the station at the F.B.I. "
                        "weekly (0x580360)", t.raw_tag, t.gang);
            }
            telegram_event(TelegramKind::Arrested, t1);
        }
        const std::size_t oi = s.entity_index;
        s.q.complete_current();
        s.phase = 0;
        s.scan_count = 0;
        s.leg_active = false;
        movement.cancel_goto(oi);
    }
}

// C5: the police squad's weekly delivery, 0x7425E0 (vt+0x50 = 0x40233D) @0x74260B-
// @0x74278B, run by 0x56D5E0 on every squad before its prisoner walk. With a captive (+0xBC):
// his goal deleted (@0x742619); a class 28 / 31 (@0x742634): each +0x114 man (@0x7426BE): the
// police docket's crime naming him (0x578A30 @0x7426DA) -> onto the police +0xB8 list
// (@0x7426FA), press record (@0x74270C), setPos to the station (@0x742722), a man no crime
// names is left as he is; other captives: class 26 / 27 vehicle words cleared (@0x742642); then
// the captive the same way (@0x742730-@0x742788); +0xBC := 0. The recode's custody is the
// list append's mapping. CHOICE (named): run with the F.B.I. weekly at the head of the justice
// weekly, not inside each squad's walk of 0x56D5E0; the squad's own order is its escort.
void OrderSystem::police_squad_weekly(MovementSystem& movement, EntityStore& entities) {
    auto& all = entities.all_mutable();
    for (Slot& s : slots_) {
        const Order* o = s.q.current();
        if (!o || o->kind != OrderKind::ArrestEscort || (o->flags & kOrderPoliceSquad) == 0)
            continue;
        if (s.entity_index >= all.size() || !all[s.entity_index].alive) continue;
        const std::uint32_t t1 = o->target_index1;
        if (t1 == 0 || t1 > all.size()) continue;
        Entity& t = all[t1 - 1];
        if (t.kind != EntityKind::Person || !t.alive || t.custody) continue;
        // Lane squads r4 (5): a held gang command (0x7425E0's last arm,
        // for a class 30): his goal +0x54 deleted (the order's dtor; his queue stays,
        // the Stop with it), then, when a police docket crime names him (0x40466A = 0x578A30), the
        // station list (0x40829C), the press record (0x40486D = 0x438C80) and vt+4(station +3816)
        // = 0x5D1E50: set down ON THE MAP at the station, held standing (no custody). With none
        // he stays where he is, 0x80 still set (only the station walk 0x56D5E0, a crime's delete
        // 0x724F9A or the F.B.I. walk clear it). +0xBC := 0 either way.
        if (t.held_standing) {
            delete_current(t1 - 1);
            set_lead_stop(t1 - 1, 0);
            movement.cancel_goto(t1 - 1);
            const std::uint32_t crime =
                world_.justice ? world_.justice->police_docket_crime(t1) : 0;
            if (crime != 0) {
                world_.justice->book_press_record(t1, crime);
                std::vector<std::uint32_t>& list = world_.justice->police_commands();
                if (std::find(list.begin(), list.end(), t1) == list.end()) list.push_back(t1);
                t.fine_col = s.anchor_col;
                t.fine_row = s.anchor_row;
                t.sub_x = 48;
                t.sub_y = 48;
                reset_leg(t1 - 1);
                if (world_.telemetry) world_.telemetry->count_arrest();
                sim_log("arrest: command of gang %d set down at the station at the police weekly "
                        "(0x7425E0 / 0x5D1E50)", t.gang);
            }
            const std::size_t oi = s.entity_index;
            s.q.complete_current();
            s.phase = 0;
            s.scan_count = 0;
            s.leg_active = false;
            movement.cancel_goto(oi);
            continue;
        }
        const std::vector<std::uint32_t> crew =
            detail_crew_head(t) ? detail_crew(all, t) : std::vector<std::uint32_t>{};
        clear(t1 - 1);   // the captive's goal (@0x742619); the recode's clear() also dissolves
                         // his +0x114 list, held in `crew` above
        movement.cancel_goto(t1 - 1);
        const auto deliver = [&](std::uint32_t who1) -> bool {
            if (!world_.justice) return false;
            const std::uint32_t crime = world_.justice->police_docket_crime(who1);
            if (crime == 0) return false;
            Entity& m = all[who1 - 1];
            world_.justice->book_press_record(who1, crime);
            if (!m.custody) {
                movement.cancel_goto(who1 - 1);
                movement.set_controlled(who1 - 1, false);
            }
            m.arrested = true;
            m.custody = true;
            if (fix_original_bugs_) m.car_slot1 = 0;
            m.escort_officer = 0;
            m.fine_col = s.anchor_col;
            m.fine_row = s.anchor_row;
            m.sub_x = 48;
            m.sub_y = 48;
            return true;
        };
        for (const std::uint32_t m1 : crew) (void)deliver(m1);
        if (!detail_crew_head(t) && (t.raw_tag == 27 || t.raw_tag == 26))
            unlink_held_cars(all, t1);
        if (deliver(t1)) {
            if (world_.telemetry) {
                world_.telemetry->count_arrest();
                sim_log("arrest: tag-%u of gang %d delivered to the station at the police "
                        "weekly (0x7425E0)", t.raw_tag, t.gang);
            }
            telegram_event(TelegramKind::Arrested, t1);
        }
        const std::size_t oi = s.entity_index;
        s.q.complete_current();
        s.phase = 0;
        s.scan_count = 0;
        s.leg_active = false;
        movement.cancel_goto(oi);
    }
}

// Lane gapmisc r10: 0x74AF90, the class-18 vtable slot behind thunk
// 0x402315 that 0x56D5E0 runs five times over the squad lists (@0x56E4F0-@0x56E6E0), and its
// first arm inlined in 0x7425E0 (@L267-@L279, ahead of the no-order disband test @L284).
//  - queue (+0x78) not empty: the current order +0x54 is deleted, each queued order front to back
//    has its phase bits cleared (+0x0C &= 0xFFFF83FF) and becomes +0x54, so the LAST one (the
//    oldest suspended: 0x568F20 links a suspended order in FRONT) stays; 0x405FB0 = 0x569140
//    unlinks it and 0x403BF2 = 0x569230 deletes every other queued order. OrderQueue::
//    collapse_to_oldest.
//  - current order of kind 32 (the escort): deleted (+0x54 := 0); any other: its goal list is
//    emptied (0x407FD1 = 0x5631B0).
// 0x7425E0 @L338-@L349 (the kept squads, kinds 1 / 14 / 33): phase cleared, goals emptied, and for
// kind 1 the done bit (+0x0C bit 0) too. The recode keeps the squad's goals as the Slot's walk
// leg and Stop count plus the kOrderSquadGoals marks (orders.h): the three calls drop them.
void OrderSystem::police_squad_slot_reset(Slot& s, MovementSystem& movement) {
    if (s.leg_active) movement.cancel_goto(s.entity_index);
    s.leg_active = false;
    s.chase_col = 0xFFFF;
    s.chase_row = 0xFFFF;
    s.wait_ticks = 0;
    s.hold_ticks = 0;
    s.served_mask = 0;
    s.scan_count = 0;
    s.holster_complete = false;
}

bool OrderSystem::police_squad_collapse(std::size_t head, MovementSystem& movement) {
    Slot* s = slot_for(head);
    if (!s || !s->q.collapse_to_oldest()) return false;
    if (Order* c = s->q.current_mutable())
        c->flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals);
    police_squad_slot_reset(*s, movement);
    s->phase = 0;
    return true;
}

void OrderSystem::police_squad_restart(std::size_t head, MovementSystem& movement) {
    Slot* s = slot_for(head);
    Order* c = s ? s->q.current_mutable() : nullptr;
    if (!c) return;
    c->flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals);
    if (c->kind == OrderKind::GuardLocation || (fix_original_bugs_ && c->kind == OrderKind::Investigate))
        c->flags &= ~static_cast<std::uint32_t>(kOrderDone);
    c->set_phase(0);
    police_squad_slot_reset(*s, movement);
    s->phase = 0;
}

void OrderSystem::police_squad_drop_escort(std::size_t head, MovementSystem& movement) {
    Slot* s = slot_for(head);
    Order* c = s ? s->q.current_mutable() : nullptr;
    if (!c) return;
    if (c->kind == OrderKind::ArrestEscort) {
        s->q.delete_current();
        police_squad_slot_reset(*s, movement);
        s->phase = 0;
        return;
    }
    c->flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals);
    police_squad_slot_reset(*s, movement);
}

// 0x4D9FB0 (class 28, vt+0x104 of 0x77EF60) / 0x49A530 (class 31,
// vt+0x104 of 0x77E848) at LABEL_102, after the submit (score above 128). The first crew loop
// (@0x4DA61C-@0x4DA647: +0x84 |= 0x80 and 0x4039D6 = 0x6F8D70 on each +0x114 man) is the
// World's (raid_hold_crew). This is the second (@0x4DA727-@0x4DA81E): per man, his +0x68 :=
// the head's (the detail's group, 0x5212C0's record: not modelled), his order's kind byte
// +0x10 := 0 and its goal stack emptied (0x407FD1 = 0x5631B0), then a goal 12 of 12000 ticks
// on the detail (0x402DB0 = 0x565790(0, 0x2EE0, detail), @0x4DA7B8) under a walk to the
// group's next ring spot (0x404656 = 0x60BAB0 on group + 4, then 0x407068 = 0x564060), and his
// vt+0x80. The recode's detail acts through its escorting officer, and its group's spot is
// that officer's cell when the escort is given (the raid site); the walk ends at its door
// point (walk_to_door), as the escort's own legs. He is held (arrested, escort_officer = the
// officer, a movement hold) until a delivery banks him or the escort upkeep frees him.
// Reductions (named): the group record and its ring (one spot for all), goal 12's own 32-tick
// upkeep, the vt+0x80 refresh. Round 10: goal 12 itself is hold_stop12 (case 0xC:
// the count, the face to the officer and the loop draws), under the walk to the spot.
// Stages 3 / 4 (`record1`, the squad's or the detail's challenge record, 0x7496F0 /
// 0x585CB0): LABEL_102's head arm (0x4D9FB0): his old +0x68's vt+4 (+0x150
// &= ~0xC), +0x68 := the record, its vt+8 on him (a class 0x1C / 0x1F: he and his +0x114 men are
// listed), a spot off its ring (his walk and Stop(12000) are the escort's here: REDUCTION, named);
// then each crew man's +0x68 := it and his walk goes to the record's next ring spot (L476).
// Without a record the old shape stands (one spot for all, the officer's door cell).
int OrderSystem::hold_detail_crew(std::size_t officer, std::uint32_t head_index1,
                                  MovementSystem& movement, EntityStore& entities,
                                  IRng& rng, std::uint32_t record1) {
    auto& all = entities.all_mutable();
    if (officer >= all.size() || head_index1 == 0 || head_index1 > all.size()) return 0;
    const Entity& det = all[officer];
    Entity& head = all[head_index1 - 1];
    if (!detail_crew_head(head)) return 0;
    const std::uint32_t officer1 = static_cast<std::uint32_t>(officer) + 1;
    // 0x6F8F90 -> 0x4D9FB0. A surrender
    // during embark replaces the whole boarding order immediately,
    // before the next door scan. Keep the +114 links.
    const bool boarding = world_.driving &&
        (world_.driving->fetching(head_index1 - 1) ||
         world_.driving->car_goal_sub_state(head_index1 - 1) == 1);
    if (boarding) {
        world_.driving->end_ride(entities, head_index1 - 1, movement);
        head.arrested = true;
        head.escort_officer = officer1;
        hold_stop12(head_index1 - 1, officer1);
        movement.hold(head_index1 - 1);
    }
    const bool rec = record1 != 0 && record1 <= movement.records().size();
    if (rec) {
        if (head.marker1 != 0) movement.record_remove(head.marker1, head_index1);
        head.marker1 = record1;
        movement.record_add(record1, head_index1);
        for (const std::uint32_t c1 : crew_list(all, head_index1))
            if (c1 != 0 && c1 <= all.size()) movement.record_add(record1, c1);
        int hc = 0, hr = 0, hx = 0, hy = 0;
        movement.record_spot(record1, rng, hc, hr, hx, hy);   // the head's (L459)
        if (boarding && movement.order_goto(head_index1 - 1, hc, hr))
            movement.set_dest_sub(head_index1 - 1, hx, hy);
    }
    int taken = 0;
    for (const std::uint32_t m1 : detail_crew(all, head)) {
        Entity& m = all[m1 - 1];
        // C6: only a man in custody is left as he is (0x4DA727-0x4DA81E tests nothing);
        // a kidnapped man's abduction ends with the hold.
        if (m.custody) continue;
        abductions_.erase(std::remove_if(abductions_.begin(), abductions_.end(),
                                         [m1](const Abduction& a) {
                                             return a.captive_index1 == m1;
                                         }),
                          abductions_.end());
        m.arrested = true;
        const std::size_t mi = m1 - 1;
        if (boarding && world_.driving->riding(mi))
            world_.driving->end_ride(entities, mi, movement);
        // The queue only: clear() would take him off the head's +0x114 list,
        // which retail's 0x5631B0 leaves alone.
        if (Slot* ms = slot_for(mi)) reset_slot(*ms);
        // Round 10: L479 (@0x4DA7B8) Stop(0, 12000, detail) as his goal (the
        // recode's detail is its escorting officer), under the walk below.
        hold_stop12(mi, officer1);
        movement.cancel_goto(mi);
        movement.hold(mi);
        m.escort_officer = officer1;
        ++taken;
        movement.ensure_agent(mi);
        if (rec) {
            m.marker1 = record1;
            int sc = 0, sr = 0, sx = 0, sy = 0;
            movement.record_spot(record1, rng, sc, sr, sx, sy);
            if (movement.order_goto(mi, sc, sr)) {
                movement.set_dest_sub(mi, sx, sy);
                continue;
            }
            movement.halt_walk(m, mi, rng);
            continue;
        }
        int dc = det.fine_col, dr = det.fine_row;
        if (home_door_cell(movement, m.fine_col, m.fine_row, det.fine_col, det.fine_row, dc,
                           dr)) {
            walk_to_door(movement, det.fine_col, det.fine_row, dc, dr);
            if (movement.order_goto(mi, dc, dr)) continue;
        }
        // No walk to the spot (no agent, no cell near it): the emptied goal stack leaves him
        // standing where he is (the halt), his goal 12 on top.
        movement.halt_walk(m, mi, rng);
    }
    return taken;
}

// (lane gaps1to1 r3): the class-28 / 29 / 31 update 0x6F22D0 runs goal 3
// (the class-30 command's is the base executor's, the police / F.B.I. theirs: 0x516A70 / 0x425A90).
bool OrderSystem::hood_shoot_goal(const Slot& s, const Entity& e, const Order& o) const {
    if (!world_.shoot_pick || !world_.shoot_sight) return false;
    if (o.kind != OrderKind::Shoot &&
        !(o.kind == OrderKind::KillPerson && kill_shoot_goal(s.entity_index))) return false;
    const int c = person_class(e, static_cast<std::uint32_t>(s.entity_index) + 1,
                               world_.gang_command);
    return c == 28 || c == 29 || c == 31;
}

void OrderSystem::shoot_goal_target(Slot& s, Order& o, std::uint32_t t1,
                                    const EntityStore& entities) const {
    const auto& all = entities.all();
    if (kill_shoot_goal(s.entity_index)) {
        s.kill_shot1 = t1 <= all.size() ? t1 : 0;
        return;
    }
    if (t1 == 0 || t1 > all.size()) {
        o.target_index1 = 0;
        o.target_id = 0;
        return;
    }
    o.target_index1 = t1;
    o.target_id = all[t1 - 1].id;
    o.dest_col = all[t1 - 1].fine_col;
    o.dest_row = all[t1 - 1].fine_row;
}

// 0x6F22D0 (the 8th-update pick) and (the null target's pick): a new target
// moves the goal's phase byte +12: 3 / 4 -> SetPhase(2) (LABEL_69), 5 -> SetPhase(1) (LABEL_74),
// 0..2 as it is (4f: the phase 4 is the goal's own byte now, so 4 takes its arm too).
void OrderSystem::shoot_new_target_phase(Slot& s, Entity& e, MovementSystem& movement) {
    const int ph = goal_phase(s);
    const int w = shooter_kit(e).weapon;
    if (ph == 3 || ph == 4) {
        shoot_set_phase(s, e, ph, 2, w, movement);
    } else if (ph == 5) {
        shoot_set_phase(s, e, 5, 1, w, movement);
        s.holster_complete = false;
    }
}

// (lane gaps1to1 r3): 0x6F22D0 goal 3 on the update whose
// ++(+0x44) is a multiple of 8 (the look pass steps +0x44 and calls this).
//   a target with +0x24 & 0x38000000 (dead / falling / burning; the recode's custody
//     the held man) is re-found by id (0x4022FC = 0x664E30 on the city list: the recode keeps a
//     man at his index, so the same man) and, still so, replaced by 0x404EB2(him).
//   a target vt+0x44 fails (World::street_look_valid) -> 0x404EB2(him); a new one
//     takes shoot_new_target_phase (its default arm, a phase byte past 5, cannot occur).
//   (LABEL_76): no target -> phase 0 / 4: the goal pops; 1..3: SetPhase(5), the put-away
//     (its row's end with no target pops, case 5); 5: kept. The recode leaves the
//     word 0 and the exec's null arm runs those (execute_shoot).
void OrderSystem::hood_shoot_retarget(std::size_t i, MovementSystem& movement,
                                      EntityStore& entities) {
    Slot* s = slot_for(i);
    auto& all = entities.all_mutable();
    if (!s || i >= all.size()) return;
    Order* o = s->q.current_mutable();
    Entity& e = all[i];
    if (!o || !hood_shoot_goal(*s, e, *o)) return;
    std::uint32_t t1 = o->target_index1 <= all.size() ? o->target_index1 : 0;
    (void)kill_shoot_goal(i, &t1);
    if (t1 == 0) return;   // the null target is the exec's, every update
    const std::uint32_t was = t1;
    const Entity& t = all[t1 - 1];
    if (!t.alive || t.burning || t.custody) t1 = world_.shoot_pick(i, t1);
    bool moved_phase = false;
    if (t1 != 0 && !world_.shoot_sight(i, t1 - 1)) {
        t1 = world_.shoot_pick(i, t1);
        if (t1 != 0) moved_phase = true;
    }
    if (t1 == was) return;
    shoot_goal_target(*s, *o, t1, entities);
    if (moved_phase) shoot_new_target_phase(*s, e, movement);
    sim_log("shoot: g%d #%zu's goal 3 target %u -> %u (0x6F22D0 L655-L703)", e.gang, i, was, t1);
}

// (lane gaps1to1 r3): 0x6F22D0 goal 3 for a class-28 / 29 / 31 man's Shoot
// order, the update's part after the +0x44 step (the look pass makes the 8th-update test,
// hood_shoot_retarget). True: the goal is done (the caller's put-away from 1..3, then the pop).
//   no target (+8 = 0) -> 0x404EB2(0) every update; a new one takes the phase arms
//     (shoot_new_target_phase); none -> LABEL_76: the goal ends (0 / 4 pop, 1..3 the put-away).
//   a dead target is checked every eighth
//     update. The goal itself still steps on intervening updates.
//   (phase 0): 0x407C1B(+8 + 4, 0) = the line 0x609200; none -> +8 := 0 and return,
//     the next update's null arm picks.
//   (phase 3, the roll's hit, release_shot's Die): +8 := 0x404EB2(him) at once; none ->
//     return (the next update's null arm); vt+0xC0 on the new man fails -> SetPhase(5), whose row
//     end with a target is LABEL_170, SetPhase(4) (the dispatcher); else SetPhase(2) (LABEL_143).
// (carry r6): the reach is the hit-table band (shoot_reach, 0x6F97A0), the goal runs at a
// man out of reach in phase 4 (the step is the goal's own, pinned, 0x606700(1)), and a blocked step
// takes the next pick or pops the goal with no put-away.
// 0x516A70,585-592,653-693,785-796 / 0x425A90,
// 406-413,474-513 have the same update with the officer's own pick.
bool OrderSystem::execute_person_shoot(Slot& s, Entity& e, MovementSystem& movement,
                                     EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    Order* o = s.q.current_mutable();
    if (!o) return true;
    // 4g (the gunless pop only): vt+0x80 0x6F65C0 (@0x6F6613-@0x6F6644) runs at every
    // goal-3 entry (0x6F7360): a goal whose man's +0xC4 is not 1 / 2 / 3 / 9 / 10 is popped and
    // deleted at once, so a gunless hood never shoots.
    const bool officer = (o->flags & kOrderPoliceShoot) != 0;
    if (goal_phase(s) == 0 && !officer &&
        !(e.weapon == 1 || e.weapon == 2 || e.weapon == 3 || e.weapon == 9 ||
                                e.weapon == 10)) {
        s.leg_active = false;
        s.goal_fresh = false;   // popped: no 0x5D7110 for goal 3 (the host's refresh is shoot_goal_end's)
        return true;
    }
    std::uint32_t ti1 = o->target_index1 <= all.size() ? o->target_index1 : 0;
    (void)kill_shoot_goal(s.entity_index, &ti1);
    if (ti1 == 0) {
        ti1 = world_.shoot_pick(s.entity_index, 0);
        if (ti1 == 0) return true;
        shoot_goal_target(s, *o, ti1, entities);
        shoot_new_target_phase(s, e, movement);
        sim_log("shoot: g%d #%zu's goal 3 picks %u (0x6F22D0 L1038-L1056)", e.gang,
                s.entity_index, ti1);
    }
    Entity& target = all[ti1 - 1];
    if (s.goal_fresh) {   // 4g: 0x6F7360, the push then vt+0x80
        s.goal_fresh = false;
        shoot_refresh(s, e, &target, movement, rng);
    }
    if (goal_phase(s) == 0 && !los_between(e, target)) {
        shoot_goal_target(s, *o, 0, entities);
        return false;
    }
    // 4b / 4c: no range pop (the goal runs at him in phase 4 until he is in reach; the
    // 8th-update test and the picks end it); the goal steps the man itself.
    const ShootStep step = shoot_goal(s, e, target, ti1, movement, entities, rng);
    if (step == ShootStep::Popped) {
        // 0x6F22D0: the pick gave the same man back: the goal pops with no put-away.
        s.leg_active = false;
        return true;
    }
    if (step == ShootStep::Killed) {
        const std::uint32_t nt = world_.shoot_pick(s.entity_index, ti1);
        shoot_goal_target(s, *o, nt, entities);
        sim_log("shoot: g%d #%zu's goal 3 hit %u, picks %u (0x6F22D0 L871-L882)", e.gang,
                s.entity_index, ti1, nt);
        if (nt == 0) return false;
        const Entity& n = all[nt - 1];
        const bool reach = shoot_reach(s, e, n);
        const int w = shooter_kit(e).weapon;
        shoot_set_phase(s, e, 3, reach ? 2 : 5, w, movement);
        shoot_pin(s, movement, true);
        return false;
    }
    return false;
}

// Shoot (0x03): fire at the target from where we stand (reactive kill goal);
// with `chase` (pursuit arrival behaviour) close in first.
bool OrderSystem::execute_shoot(Slot& s, Entity& e, const Order& o,
                                MovementSystem& movement, EntityStore& entities,
                                IRng& rng, bool chase) {
    if (!world_.combat) return true;
    // (lane gaps1to1 r3): a gang man's goal 3 (0x6F22D0).
    if (hood_shoot_goal(s, e, o)) return execute_person_shoot(s, e, movement, entities, rng);
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    // Goal 3 of the hood tick 0x6F22D0 tests its target's
    // +0x24 & 0x38000000 (dead / held) and vt+0x44 (0x6F6660: alive, the deltas, the line);
    // nothing reads the car (vt+0xA4), so a rider at his boarding Pos (M1.2) stays a target.
    // A gang man's goal (class 28 / 29 / 31) is execute_hood_shoot (the
    // every-8 cadence, the 0x4022FC re-lookup and 0x404EB2's new pick). Reductions (the shared
    // exec, any other shooter): the test runs every tick and a dead or held target ends it.
    if (!target || !target->alive || target->custody) return true;
    // Shoot ph0 LOS gate (@0x6F22D0 ln 732-737: `0x609200(target+4, 0)`
    // fail drops the target and the goal pops).
    if (!los_between(e, *target)) {
        if (!chase) return true;
        chase_target(s, e, *target, movement, 1);
        return false;
    }
    // 4b: no range pop; an engaged shooter runs at him in phase 4 (the Kill-style `chase`
    // arrival stays the pursuit walk).
    if (chase && !shoot_reach(s, e, *target) && goal_phase(s) == 0 &&
        range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y, target->fine_col,
                    target->fine_row, target->sub_x, target->sub_y) > 7) {
        chase_target(s, e, *target, movement, 5);
        return false;
    }
    if (s.goal_fresh) {   // 4g: 0x516770 / 0x425790 push, then vt+0x80
        s.goal_fresh = false;
        shoot_refresh(s, e, target, movement, rng);
    }
    // SHOOT-ANIM: draw, aim and fire through the goal's phases (shoot_goal);
    // the roll runs on the fire cycle's wrap. 4c: the goal steps him in phases 0 / 4.
    const ShootStep step = shoot_goal(s, e, *target, ti1, movement, entities, rng);
    if (step == ShootStep::Killed || step == ShootStep::Popped) {
        s.leg_active = false;
        return true;
    }
    if (step == ShootStep::Run && e.action != 2) {
        // chase: the pursuit walk's count (the Kill-style arrival): he stands with the gun out.
        e.action = 2;
        e.frame = 0;
        if (const data::ActionsTable* t = movement.actions())
            e.anim_id = t->anim_for(e.anim_set, e.action);
    }
    return false;
}

// Assault (0x18, close combat — NON-LETHAL, 0x4D6060). Chase to contact,
// swing (cc_swing); a landed beating cows the victim: the local occupier
// fear channel rises toward our gang. The beating never kills —
// retail 0x4D6060 carries no death call (its ph5 is the 0x4DE430(100)
// attitude cascade + the vt+0x6C gang-hostility +16, then complete), and
// the close-combat blow 0x465C20 only lowers the victim's STAMINA nibble
// (desc+8 bits 10-13: `v16 = rand % row[3] + 1; stamina <= v16 ? 0 :
// stamina - v16`), never the death latch. The Cart.xtx wound
// accumulator (Slot::cc_wounds, >= 3 kills — un-anchored, and never reset
// so every landed assault from a hood's third on was fatal) is
// retired with it; the recode carries no stamina model, so the Cart
// reaction rows have no consumer here (documented no-carry).
bool OrderSystem::execute_assault(Slot& s, Entity& e, const Order& o,
                                  MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (target_gone(target)) {
        // The target-invalid arm reports (retail 0x4D6060 carries
        // the 0x40818E wire) — the beating never landed.
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    // Round 12: 0x4D6060's person arm reads vt+0xD0 at phase 0 (L252) before the
    // pursuit goal, which vt+0xC8 copies to the men (L326), and at phase 1 (L357) once it pops.
    // The recode's arm has no phase split: 5 marks phase 1 passed (the contact).
    if (exec_gate_applies(e, o) && rest_gate(s) == 0) {
        if (!gate_ph0(s, e, o)) return false;
        gate_copy(s, e, o, target->fine_col, target->fine_row, false, ti1, 1);
    }
    if (!chase_target(s, e, *target, movement, 1, true, true)) return false;   // pursuit; d.4
    if (target->aboard) return false;
    if (exec_gate_applies(e, o) && (rest_gate(s) == 1 || rest_gate(s) == 2)) {
        if (!gate_ph1(s, e, o)) return false;
        s.gate_state = 5;
        s.gate_gen = s.q.generation();
    }
    // In contact: one opposed swing per cadence tick. No Msg_Fight here - neither
    // 0x4D6060 (the assault exec) nor the kidnap exec calls T:0x401BE5; the street look's three
    // ports (0x6F66E0, 0x4C9A60 case 0, 0x4CA9D0) are the only Fight producers.
    if (cooling(s.fire_cooldown)) return false;
    s.fire_cooldown = 10;
    bool landed = true;
    if (world_.combat) {
        const int atk = skill_class(e.intimidation);
        // CC defender (@0x4651EF): 17/19 the melee byte, 28/29/31
        // Stealth, everyone else rolls 1..4.
        const int def =
            cc_defender_class(*target, rng, is_gang_command(*target, ti1, world_.gang_command));
        landed = cc_swing(*world_.combat, atk, def, /*fists*/ 0, /*range*/ 0, rng);
    }
    if (!landed) return false;   // keep swinging next cadence
    // The landed grab is 0x4DFCB0's success arm (return 1):
    // Sound_PlayCombatOneShot cat 3 at the attacker (04d/004DFCB0.txt L291;
    // then the NoPlease bark the order table plays on this completion).
    push_combat_cue(3, e, s.entity_index, /*bark=*/false);
    // The beating's 0x6AC6D0 event frame -> +0xC5 -> 0x6A89D0's
    // melee row, one strike per landed assault (retail: one per anim cycle).
    if (e.raw_tag >= 28 && e.raw_tag <= 31)
        push_combat_cue(CombatSoundCue::kAnimStrike, e, s.entity_index, false);
    // (0x4D6060 ph5 @0x4D6DC4): the 0x4DE430 cascade at 100 on the
    // beaten victim. Retired with it: the old port's fear +32 / hostility
    // -16 on the CELL under the victim (no retail writer - a person
    // victim's own attitude bytes are not modeled; the cascade books the
    // officials' arms, the claims arm and the neighbourhood walk).
    person_cascade(world_, e.gang, 100, *target, o);
    // (0x4D6060 ph5 @0x4D6DC9..0x4D6DEC): a beaten gang rank (class
    // 26..31, 0x712D30) with a gang books +16 on that gang toward ours.
    if (world_.gangs && target->gang >= 0 &&
        ((target->raw_tag >= 26 && target->raw_tag <= 31) ||
         target->source_section == 0xFF))
        gang_hostility_direct(*world_.gangs, target->gang, e.gang, 16,
                              "member assaulted");
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::AssaultPerson),
                                   entities, s.entity_index, ti1,
                                   target->fine_col, target->fine_row,
                                   world_.grid, rng);
    return true;
}

// Assault (0x18), the street branch of 0x4D6060 (class 15 targets are
// the first switch, whose ph3 is the shop-keeper arm the recode's targets do not
// reach). ph0 chase, ph1 contact, ph2 -> ph5 once the goal is off him, ph5 the
// cascade and complete. A true return completes the order.
bool OrderSystem::execute_assault_bout(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                       EntityStore& entities, IRng& rng) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (target_gone(target)) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    switch (o.phase()) {
        case 0:
            // a leader out with his men ((+0x150 & 0xC) != 0, the squad state
            // of 0x4C3DD0; the recode reads a non-empty squad) clears +0xB8 bit 1 on
            // himself and each of them, so they fight in their own sets.
            if (!e.squad.empty()) {
                e.order_ended = false;
                auto& ents = entities.all_mutable();
                for (std::uint32_t f : e.squad)
                    if (f != 0 && f <= ents.size()) ents[f - 1].order_ended = false;
            }
            // Round 12: L252 vt+0xD0 before the pursuit, L326 its copy to the men, L357
            // vt+0xD0 again when it pops (phase 1's head).
            if (!gate_ph0(s, e, o)) return false;
            gate_copy(s, e, o, target->fine_col, target->fine_row, false, ti1, 1);
            if (!chase_target(s, e, *target, movement, 1, true, true)) return false;   // d.4
            if (target->aboard) return false;
            if (!gate_ph1(s, e, o)) return false;
            o.set_phase(1);
            [[fallthrough]];
        case 1: {
            if (target->aboard) {   // he got in between two rounds: after him again
                o.set_phase(0);
                return false;
            }
            if (target->kind != EntityKind::Person || target->raw_tag <= 15) {
                // L536: retail just returns and waits; every order must end here.
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (world_.grid) {
                // a target inside a building completes the order with
                // no fight (captured on the police HQ and a c32 indoors).
                const Cell* c = world_.grid->at(target->fine_col, target->fine_row);
                if (c && c->type >= 1 && c->type <= 11) {
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
            }
            // d.5: no retry cadence (0x4D6060 f.487-f.509: result 0 -> flags &=
            // 0xFFFF83FF, phase 0, chase again; result 2 -> shoot back or 0x4010D7, then
            // phase 0; no cooldown, no count).
            // 0x4E02E0, the attacker's side outnumbered: the bark, the report,
            // and the order is over.
            if (!bout_side_matches(s.entity_index, ti1 - 1)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            const int r = bout_target_reacts(ti1 - 1, s.entity_index, movement, rng);
            if (r != 1) {
                // Result 0: chase again. Result 2 he shoots: armed I shoot back
                // (vt+0x148, vt+0x14C), unarmed 0x4010D7 and chase again. Retail
                // can chase a shooter for ever (d.5: the recode's 8-round bail and
                // 10-tick cooldown are gone).
                // The phase reset is the ASSAULT's
                // (0x4D6060: the Shoot goal goes on top, then the
                // order's flags &= 0xFFFF83FF), so it comes before the push.
                // engage() preempts this very queue: after it `o` names the
                // Shoot, and the reset used to land on that.
                o.set_phase(0);
                // Last: nothing below may read `o` (the tick sees the push
                // through the queue's generation and ends nothing).
                // 4A / vt+0x148 ? (vt+0xB4 == -1 -> vt+0x14C) :
                // 0x4010D7 = 0x4E0AB0. Gone home, the current order is the new kind-16 one,
                // its phase 0 (L510's &= 0xFFFF83FF lands on it).
                if (r == 2)
                    (void)shoot_back_or_go_home(s.entity_index, ti1, target->id, movement,
                                                entities, rng);
                return false;
            }
            s.scan_count = 0;
            const std::uint32_t head = bout_head_of(ti1);
            if (head != 0) {
                bout_brawl(s.entity_index, head, movement, rng);
            } else if (!in_close_combat(s.entity_index)) {
                bout_push(s.entity_index, ti1, e.facing, movement, rng);
            }
            o.set_phase(2);
            return false;
        }
        case 2:
            o.set_phase(5);
            return false;
        default:
            break;
    }
    person_cascade(world_, e.gang, 100, *target, o);
    if (world_.gangs && target->gang >= 0 &&
        ((target->raw_tag >= 26 && target->raw_tag <= 31) || target->source_section == 0xFF))
        gang_hostility_direct(*world_.gangs, target->gang, e.gang, 16, "member assaulted");
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::AssaultPerson), entities,
                                   s.entity_index, ti1, target->fine_col, target->fine_row,
                                   world_.grid, rng);
    return true;
}

// Kidnap (0x14) — the escort-controller machine (0x4D45B0, the largest
// tactical exec). IDA settlement (live decompile, 2026-07-25):
//   ph0 target-acquire; ph1 grab (OnSeized vt+0x130 -> 0x4E13F0);
//   ph3/ph2 walk home with the captive + squad (the "ransomTimer
//   +0x11C := +0x114" reading is RETIRED — @0x4D4CFA..0x4D4D08 that triple
//   is the captor's followers list HEAD/ITERATOR/guard (+0x114/+0x11C/
//   +0x130, the coverage_04 lieutenant layout) resetting for the squad
//   go-home loop); ph2's per-round victim call is vt+0x134 -> 0x4E1790:
//   IF the captor is UNARMED (vt+0x148 = weapon class in {1,2,3,9,10},
//   0x6F9AA0) a muscle contest runs — SUM(Fists +0xAD) + RNG(0)%16 per
//   side, victim's squad vs captor's squad — and a victim win breaks the
//   hold (outcome 3); otherwise the victim SUBMITS (controlled-by +0xA4 :=
//   captor, moveFlags |= 0x80|0x80000, a kind-4 follow order). The recode
//   seizes at ph1 and runs the surround (the grab record, the ring spots and
//   the Stop(80)) as its phase 8; the contest is wired at phase 8's end
//   (rounds 2-3, FG.4 / FG.8).
//   ph5 walks to the GANG HQ + stamps the captor's +0x154 onto the victim
//   (+0xAC / +0xEC / +0x154; meaning unread, not money); ph6 verifies custody AT the HQ and ph7 REGISTERS the
//   prisoner (a 0x5C record, ctor sub_402635, onto gang+0x17C — tags
//   26/27/28/31 and each +0x114 man of a 28/31; a hood or the command
//   gets none and stays held; the recode's class-16 civilian stand-in
//   still registers) and the ORDER
//   COMPLETES. There is NO tick-counted hold anywhere: custody persists
//   until the prisoner machinery resolves it (the recode's weekly
//   layer). The old staged 800-tick hold + auto-payoff is retired.
//   No money moves: retail has no ransom — 0x4D45B0 has no money
//   access, the 0x5C record (0x4A69F0) has no amount field and 0x5B8DC0
//   case 0x11 writes no +28. Open (c) is closed.
bool OrderSystem::execute_kidnap(Slot& s, Entity& e, Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities, IRng& rng) {
    const auto my_index1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    // Drop this captor's IN-FLIGHT grab only: a REGISTERED prisoner
    // (held=true) belongs to the gang book, not to this order run — a later
    // kidnap's failure must not free the earlier custody.
    const auto drop_abduction = [&]() {
        abductions_.erase(
            std::remove_if(abductions_.begin(), abductions_.end(),
                           [&](const Abduction& a) {
                               return a.captor_index1 == my_index1 &&
                                      !a.held;
                           }),
            abductions_.end());
    };
    const auto release_captive = [&](Entity* t, std::uint32_t ti1) {
        // Only his own captive: 0x4D45B0 writes nothing on a man the police hold.
        if (t && t->arrested && t->escort_officer == my_index1) {
            t->arrested = false;
            t->escort_officer = 0;
            if (ti1 > 0) movement.set_controlled(ti1 - 1, false);
        }
        drop_abduction();
    };
    // The kidnap debrief (0x49B700 case 0x14 -> 0x4D7AA0) — a
    // FINISHED kidnap (order done bit, whatever the outcome) whose target
    // carries a gang (+0x74) books +16 on that gang toward ours. Retail
    // books it at the lieutenant's weekly mission wrap; the recode settles
    // at completion (the settle_buy/run/setup convention).
    const auto debrief = [&](const Entity* t) {
        if (world_.gangs && t && t->gang >= 0)
            gang_hostility_direct(*world_.gangs, t->gang, e.gang, 16,
                                  "member kidnapped");
    };

    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    // The captive disappears from the pavement before his captor.
    // Both goal-10 lists run under DrivingSystem until set-down.
    if (o.phase() == 3 && world_.driving && target && target->alive && !target->custody &&
        !target->detached && target->arrested && target->escort_officer == my_index1 &&
        world_.driving->riding(s.entity_index)) return false;
    if (target_gone(target)) {
        // Target dead/detached (+0x24 & 0x38000000): bark 74/75, fail, done.
        release_captive(target, ti1);
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(7);
        debrief(target);
        return true;
    }
    // Lane squads r13 (the class-16 victim): retail never kidnaps a civilian. The
    // grab's answer is the victim's vt+0x130 (0x4D45B0 L477), and the civilian vtable 0x7803C0
    // ends at +0xF8 (no vt+0x130 slot), so no retail order ever reaches it with a class-16
    // victim. The recode's stand-in seized, surrounded and registered him; the order now ends
    // as a vanished target does (the bark, the done bit), touching him not at all.
    if (target && target->raw_tag == 16) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(7);
        return true;
    }
    // Retail's custody step (0x4D45B0 phase 6, 04D/004D45B0.txt)
    // registers the prisoner only while the victim is held by THIS
    // captor (+0x84 & 0x80 and & 0x80000, +0xA4 == the captor); anything
    // else is LABEL_246: the order's done bit, nobody registered, no
    // Msg_OrderFailed. The home leg and the registration did not look: a
    // captive freed, or cuffed by a policeman, while a reactive goal ran was
    // dragged home and registered all the same. Whoever holds him now keeps
    // him (the in-flight record goes; his flags are not this order's).
    const auto still_mine = [&] {
        return target->arrested && target->escort_officer == my_index1;
    };
    const auto lost_captive = [&] {
        drop_abduction();
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        o.set_phase(6);
        debrief(target);
        return true;
    };
    // Round 6: LABEL_246 (0x4D45B0) is the order's done bit and nothing
    // else. Phase 6 reaches it when the captor or the victim is off the hideout cell,
    // so a walk home that ends anywhere else writes nothing on the victim: he keeps +0x84
    // 0x80 | 0x80000 and +0xA4 = the captor. The recode let him go there. Now he stays held;
    // only the in-flight entry goes (there is no record). What frees him later is his class's
    // own hold check, in the escort upkeep (OrderSystem::tick): 28 / 31 when the captor is gone
    // (0x4DA9D0's arrested arm), the others never. (Lane squads
    // r13: the civilian stand-in arm is gone, a class-16 victim never reaches the grab.)
    const auto keep_hold = [&] {
        if (fix_original_bugs_ && still_mine())
            release_held_gangster(ti1 - 1, movement, entities);
        drop_abduction();
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        o.set_phase(6);
        debrief(target);
        return true;
    };

    // Round 2: the grab's 0x68 record (0x4D45B0): the captor's
    // old +0x68's vt+4 and 0x521E00 (done), +0x68 := 0; a new record (0x4025A9 = 0x5212C0, mode 0)
    // as his +0x68, 0x5214F0 on the victim's Pos (the snap's draws, the serial), listed on city
    // +0x2A8 unless listed; then the victim's vt+0x130. Each grab attempt makes one.
    // Round 4: a captor on a muster leaves it (vt+4 = 0x522570) and the same 0x521E00
    // marks the meeting done (+0x1C): it never releases its captured orders (0x522EA0).
    const auto grab_record = [&]() {
        if (e.marker1 != 0) {
            movement.record_remove(e.marker1, my_index1);
            movement.record_set_done(e.marker1);
        } else if (world_.meetings) {
            world_.meetings->leave_522570(my_index1, entities, true);
        }
        e.marker1 = movement.record_new(MovementSystem::kRecordOrder, target->fine_col,
                                        target->fine_row, target->sub_x, target->sub_y, rng);
    };
    // The vt+0x130 answers 0 / 2 / 3 (LABEL_117): the record's
    // vt+4 on the captor (he is not on its list) and his +0x68 := 0 (+0x150 &= ~0xC with it).
    const auto leave_grab_record = [&]() { e.marker1 = 0; };
    // Round 8 (FG.17): the class-29 hood's vt+0x130 / vt+0x134 are 0x6F9B70 /
    // 0x6F9BA0. With a boss (+0xBC, head_index1) both call the boss's own slot with this = the boss
    // (a boss who is a hood forwards again): the grab's answer, the contest and the hold are his.
    // The answerer is the order's victim otherwise.
    const auto answerer = [&]() -> std::uint32_t {
        const auto& all = entities.all();
        std::uint32_t a = ti1;
        for (int k = 0; k < 8; ++k) {
            const Entity& t = all[a - 1];
            if (person_class(t, a, world_.gang_command) != 29) break;
            const std::uint32_t b = t.head_index1;
            if (b == 0 || b > all.size() || b == a || all[b - 1].kind != EntityKind::Person) break;
            a = b;
        }
        return a;
    };

    switch (o.phase()) {
        case 0: {
            // ph0: group gather + Tail goal mode 4 ("close-shadow"). When the
            // shadow closes to the target's cell the grab phase arms.
            // Round 13: vt+0xD0 (0x4D45B0 L217, LABEL_13's Stop(1, 0) when closed), then
            // the pursuit goal 0x401B77(target, mode 4, 4) which vt+0xC8 copies to the men
            // (L249): each man chases the same target and parks when it pops.
            if (exec_gate_applies(e, o) && rest_gate(s) == 0) {
                if (!gate_ph0(s, e, o)) return false;
                gate_copy(s, e, o, target->fine_col, target->fine_row, false, ti1, 1);
            }
            if (!chase_target(s, e, *target, movement, 1, true)) return false;
            if (target->aboard) return false;
            o.set_phase(1);
            return false;
        }
        case 1: {
            if (target->aboard) {
                o.set_phase(0);
                return false;
            }
            // ph1 grab attempt. Retail's grab arm reads no gate (L643 is the same-cell arm's);
            // the copied pursuit is spent here, so the bookkeeping state is cleared.
            if (rest_gate(s) == 1 || rest_gate(s) == 2) s.gate_state = 0;
            const int range = std::max(
                std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                std::abs(static_cast<int>(target->fine_row) - e.fine_row));
            // In contact as the chase reads it: within a cell, or
            // on the door cell of a target the pavement stops two cells
            // short of. "Within one cell" alone sent the order back to
            // phase 0, whose chase had arrived: the two phases handed it
            // back and forth for ever.
            if (range >
                std::max(1, door_distance(movement, target->fine_col, target->fine_row))) {
                o.set_phase(0);
                return false;
            }
            // Inside a building (interior test 0x403F44): retail barks,
            // Stops(160), then RE-ROUTES THE INTERIOR LEG (0x407068 direct)
            // and retries — the grab happens AT the target's interior
            // position (ph1). The recode used
            // to re-arm the 160-tick wait forever WITHOUT the leg, so an
            // HQ-holed target wedged the machine in endless retry (soak
            // leg4d2..d7). The doorstep Stop runs once, then the captor
            // steps inside (the bomb-plant interior-entry precedent) and
            // the phase clears for the retry.
            if (!movement.walkable(target->fine_col, target->fine_row) &&
                (e.fine_col != target->fine_col ||
                 e.fine_row != target->fine_row)) {
                if (waiting(s.wait_ticks)) return false;
                if (!s.leg_active) {   // arm the doorstep Stop(160) once
                    s.wait_ticks = 160;
                    s.leg_active = true;
                    return false;
                }
                s.leg_active = false;
                movement.cancel_goto(s.entity_index);
                e.fine_col = target->fine_col;   // the interior leg
                e.fine_row = target->fine_row;
                o.set_phase(0);   // clear phase -> retry (grab at the cell)
                return false;
            }
            // OnSeized (victim vtbl+0x130): gang ranks 28 / 29 / 31 answer 0x4E13F0 (outcome
            // 2 -> fight); everyone else follows (outcome 1).
            // The command's vt+0x130 is 0x462DB0 (vtable off_781428),
            // which takes him along and returns 1, a civilian's answer; 28 / 31's is
            // 0x4E13F0. The recode's boss is raw_tag 31, so he is named here.
            // Round 8: the answer is the answerer's (a hood's boss, 0x6F9B70); a hood
            // with no boss answers 0x462DB0 (listed, answer 1) like the specialists.
            const std::uint32_t ai1 = answerer();
            Entity& ans = entities.all_mutable()[ai1 - 1];
            const int acls = person_class(ans, ai1, world_.gang_command);
            const bool hood_victim = acls == 28 || acls == 31;   // 0x4E13F0
            if (hood_victim && bout_ready()) {
                // The gang classes' OnSeized is 0x4E13F0.
                //  - The exec first (0x4D45B0): 0x4E02E0(captor, victim) false,
                //    the captor's side is outnumbered: the bark and the order fails.
                //  - No captor, he or one of his men, known to the victim's gang
                //    (0x461600, +0x84 bits 8-11), or the victim's side no match for the
                //    captor's (0x4E02E0 the other way round): he submits, result 1.
                //  - Else a victim with a gun shoots, result 2: an armed captor shoots
                //    back, an unarmed one reports the failure.
                //  - Else result 3: he brawls the captor (0x4E0C90), the captor the
                //    victim's head or goal 13 on himself, and the grab goes
                //    back to ph0.
                // Equal sides brawl again on every return and neither function ends
                // that; the recode's 8-round bail does, so the order always ends. The
                // other classes are handled below.
                // The side test is the order's, on its victim; the rest is the
                // answerer's 0x4E13F0 (this = the boss for a hood with one).
                if (bout_of(ai1 - 1) != nullptr) return false;
                const auto fail_grab = [&] {
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    o.set_phase(7);
                    s.scan_count = 0;
                    debrief(target);
                    return true;
                };
                if (!bout_side_matches(s.entity_index, ti1 - 1)) return fail_grab();
                grab_record();
                bool known = false;
                if (ans.gang >= 0 && ans.gang < kMaxGangs) {
                    const auto& ents = entities.all();
                    known = ((e.identity_known_mask >> ans.gang) & 1) != 0;
                    for (std::uint32_t f : e.squad)
                        if (f != 0 && f <= ents.size() &&
                            ((ents[f - 1].identity_known_mask >> ans.gang) & 1) != 0)
                            known = true;
                }
                if (known && bout_side_matches(ai1 - 1, s.entity_index)) {
                    leave_grab_record();   // answers 2 / 3
                    if (++s.scan_count >= 8) return fail_grab();
                    if (is_gun_code(ans.weapon)) {
                        engage(ai1 - 1, my_index1, e.id);
                        // 4A / result 2. Armed (vt+0x148, the head's
                        // staff majority 0x4E0950) -> vt+0xB4 == -1 -> vt+0x14C(victim); else a
                        // gang captor whose order holds 0x20 / 0x80 says Msg_OrderFailed (0x40818E)
                        // and goes home (0x4E0AB0). Both arms: the order's phase := 0 (
                        // set first, the engage preempts this queue). Not modelled, the
                        // +0x68 group record's leave and +0x150 &= ~0xC.
                        o.set_phase(0);
                        const bool armed = vt148_armed(entities.all(), my_index1,
                                                       world_.gang_command);
                        // `+0x0C & 0xA0`: retail 0x80 is kOrderCopy80 (kOrderAutoIssued
                        // is the recode's planted marker, S34 / S34b).
                        if (!armed && e.gang >= 0 && e.gang < kMaxGangs &&
                            (o.flags & (kOrderReport | kOrderCopy80)) != 0)
                            telegram_event(TelegramKind::OrderFailed, my_index1,
                                           static_cast<std::uint8_t>(o.kind));
                        // the captor's vt+0x14C aims at the order's victim.
                        (void)shoot_back_or_go_home(s.entity_index, ti1, target->id, movement,
                                                    entities, rng);
                        return false;
                    }
                    bout_brawl(ai1 - 1, my_index1, movement, rng);   // 0x404CC3(captor), this = ans
                    const std::uint32_t head = bout_head_of(ti1);
                    if (head != 0) {
                        bout_brawl(s.entity_index, head, movement, rng);
                    } else if (!in_close_combat(s.entity_index)) {
                        bout_push(s.entity_index, ti1, e.facing, movement, rng);
                    }
                    return false;
                }
                s.scan_count = 0;
            }
            // Every other victim submits on the first ph1 tick. Retail's
            // vt+0x130 for the accountant (0x4C1140) and lawyer (0x762080)
            // is 0x462DB0, which reads no skill and returns 1 (0x4E02E0 default: 1 for
            // 26 / 27 / 30); 17..20 have no vt+0x130 at all (vtables end at +0x104) and
            // retail never targets them, so the old Intimidation roll arm (8 misses -> fail)
            // was recode-only and is gone. A 28 / 29 / 31 victim with no bout system
            // (fixtures without Cart / combat) also seizes at once.
            // Seize: escort-controller attach (0x5212C0/0x5214F0 — the SAME
            // class the police arrest escort uses) + city abduction list.
            // The seize is the retail Msg_Kidnapped broadcast (0x4808C0 via
            // 0x4018D4): the captive reports "I've been kidnapped!".
            if (!hood_victim || !bout_ready()) grab_record();
            // 0x462DB0 holds a specialist immediately. A gang
            // answer (0x4E13F0 /111-119) just clears the goals
            // and pushes the surround Stop. No holder until 0x4E1790.
            movement.cancel_goto(ai1 - 1);
            movement.halt_walk(ans, ai1 - 1, rng);
            if (hood_victim) {
                if (Slot* victim = slot_for(ai1 - 1)) {
                    stop12_push(*victim, week_time(), my_index1);
                    victim->stop12_crew = true;
                }
            } else {
                ans.arrested = true;
                ans.escort_officer = my_index1;
                movement.hold(ai1 - 1);
                hold_stop12(ai1 - 1, my_index1);
                abductions_.push_back({my_index1, ai1});
            }
            // 0x4C1140 0x762080, after the 0x462DB0 take-along:
            // the specialist's car (+0xAC accountant / +0xEC lawyer) goes onto the limbo bank
            // (game+0x24, no reader) and the field is zeroed; KIT1's kCarNoList is that state.
            if (acls == 26 || acls == 27) unlink_held_cars(entities.all_mutable(), ai1);
            telegram_event(TelegramKind::Kidnapped, ti1);
            // Kidnapping is a filed crime (investigation hooks 0x4A69F0).
            if (world_.justice)
                world_.justice->file_crime(static_cast<int>(o.kind), entities,
                                           s.entity_index, ti1,
                                           target->fine_col, target->fine_row,
                                           world_.grid, rng);
            kidnap_surround(s, e, ans, ai1, hood_victim, movement, entities, rng);
            o.set_phase(8);   // retail ph1 answer 1 -> ph2: the surround, then the leave
            return false;
        }
        case 8: {
            // Round 2: retail phase 2 runs once the captor's goals are spent (the run
            // to his ring spot, then the Stop(80) under it). Then: the record's
            // vt+4 on the captor, his +0x68 := 0, +0x150 &= ~0xC; the victim's +0x68's vt+4 on him
            // and his +0x68 := 0. Then (L727) the victim's vt+0x134(captor): for the gang classes
            // (vtables 0x77EF60 / 0x77E848 +0x134 = 0x4E1790) the contest below; the walk home is
            // the recode's phase 3 (retail's 4 / 5).
            // Round 8: the hold, the goal clear and vt+0x134 are the answerer's (a
            // hood's boss, 0x6F9BA0's forward).
            const std::uint32_t ai1 = answerer();
            Entity& ans = entities.all_mutable()[ai1 - 1];
            const int acls = person_class(ans, ai1, world_.gang_command);
            bool gang_victim = acls == 28 || acls == 31;
            // Earlier saves may already carry this captor's hold.
            const bool mine = ans.arrested && ans.escort_officer == my_index1;
            if (!mine && (!gang_victim || ans.arrested || !ans.alive || ans.custody)) {
                leave_grab_record();
                return lost_captive();
            }
            if (s.leg_active) {
                if (!movement.goto_done(s.entity_index)) return false;
                s.leg_active = false;
                return false;   // the run's last update; the Stop(0, 80, victim) is under it
            }
            // Round 9: the goal-12 Stop (0x5D2740 case 0xC) holds every update until
            // it pops; phase 2's own code runs on the update after.
            if (stop12_update(s, e, movement, rng)) return false;
            leave_grab_record();
            if (target->marker1 != 0) {   // the order's victim leaves his +0x68
                movement.record_remove(target->marker1, ti1);
                target->marker1 = 0;
            }
            movement.cancel_goto(ai1 - 1);
            if (acls == 29) {
                // Round 8 (FG.17): 0x6F9BA0 with no boss re-makes him
                // (World::kidnap_reclass_hood) and then calls vt+0x134 on the OLD record, which
                // answers 0x462EF0: answer 1, no contest (original_bugs). The new 28 / 31
                // has the copy's hold bits and the ctor's +0xA4 = 0, so his 0x4DCC30 no-holder arm
                // (no +0x68, bit 0x80, +0xA4 == 0, no police list) lets him go home at his next
                // 16th person update (round 9: World::run_street_looks, 4DCC30-UPKEEP); the walk
                // home finds no hold to the captor (LABEL_246).
                const int nc = world_.kidnap_reclass_hood ? world_.kidnap_reclass_hood(ai1 - 1) : 0;
                if (nc == 0) {
                    // No gang: 0x462EF0 on him (answer 1), then phase 5 sets the victim to his
                    // +0xBC, 0, and the L913 stamp writes through it. Stand-in: the order
                    // ends as LABEL_246 and he stays held.
                    if (!fix_original_bugs_) return keep_hold();
                    // Keep the original victim when no head exists.
                    o.set_phase(3);
                    return false;
                }
                if (!fix_original_bugs_) {
                    o.set_phase(3);
                    return false;
                }
                // The replacement answers the normal contest.
                gang_victim = nc == 28 || nc == 31;
            }
            // Round 3: 0x4E1790 (this = the victim, a2 = the captor). With the
            // captor unarmed (vt+0x148 = 0x4E0950, the head's staff majority): v = the victim's
            // Fists (+0xAD) + each of his +0x114 men's + (rand(0) & 0xF), c = the captor's + each
            // of his men's; v > c + rand(0) % 16 (two game draws, 0x408D96(0), victim's first):
            // 0x404CC3(captor) and answer 3: the 69 bark, then: the captor's 0x404CC3 on
            // the victim's head (28: him; 29: his +0xBC; 31: him when his +0xC0 is himself, else
            // +0xBC), and phase 0. Else (or armed) he submits (answer 1: +0xA4, +0x84 |= 0x80 |
            // 0x80000 on him and his men, his order's kind byte := 4): the 62 bark and the walk.
            // Round 8: the contest is the answerer's (a hood's boss: his Fists and his
            // +0x114 men, the hood among them); the captor's L842 brawl still reads the order's
            // victim (bout_head_of: a hood's +0xBC).
            if (gang_victim && !vt148_armed(entities.all(), my_index1, world_.gang_command)) {
                const auto& ents = entities.all();
                int v = ans.skills_aux[1], c = e.skills_aux[1];
                for (const std::uint32_t m1 : crew_list(ents, ai1))
                    if (m1 != 0 && m1 <= ents.size()) v += ents[m1 - 1].skills_aux[1];
                for (const std::uint32_t m1 : crew_list(ents, my_index1))
                    if (m1 != 0 && m1 <= ents.size()) c += ents[m1 - 1].skills_aux[1];
                v += static_cast<int>(rng.next_u32() & 0xFu);
                if (v > c + static_cast<int>(rng.next_u32() % 16u)) {
                    push_feedback(s.entity_index, o.kind, kRefusalNone);   // the 69 bark
                    if (mine) release_captive(&ans, ai1);
                    if (bout_ready()) {   // the brawls need the close-combat tables
                        bout_brawl(ai1 - 1, my_index1, movement, rng);   // 0x404CC3(captor)
                        const std::uint32_t head = bout_head_of(ti1);
                        if (head != 0) bout_brawl(s.entity_index, head, movement, rng);
                        else if (!in_close_combat(s.entity_index))
                            bout_push(s.entity_index, ti1, e.facing, movement, rng);
                    }
                    o.set_phase(0);
                    return false;
                }
            }
            // Round 5: 0x4E1790's submit arm (armed captor, or the contest lost):
            // +0x84 |= 0x80 | 0x80000 on each of the victim's +0x114 men too (after his
            // own). No +0xA4, no goal clear: they stay where they stand, held (the
            // recode's `arrested` with no escort link), until a prisoner record of theirs is
            // released or killed (0x4A7CD0 / 0x4A7D90) or a dropped crime naming them as suspects
            // is deleted (0x724DD0). No person update clears the bit.
            if (gang_victim) {
                // 0x4E1790 /154-170: only a submission sets the
                // holder, parks the answerer's order and replaces his goals.
                ans.arrested = true;
                ans.escort_officer = my_index1;
                movement.hold(ai1 - 1);
                if (!mine) abductions_.push_back({my_index1, ai1});
                if (Slot* victim = slot_for(ai1 - 1)) {
                    victim->stop12 = victim->stop12_crew = victim->stop12_hold = false;
                    victim->stop12_count = 0;
                    victim->stop12_target1 = 0;
                    if (Order* current = victim->q.current_mutable()) {
                        current->kind = OrderKind::Stand;
                    } else {
                        Order stand;
                        stand.kind = OrderKind::Stand;
                        stand.flags = kOrderAutoIssued;
                        victim->q.assign(stand);
                    }
                }
                auto& mut = entities.all_mutable();
                for (const std::uint32_t m1 : crew_list(mut, ai1))
                    if (m1 != 0 && m1 <= mut.size()) {
                        mut[m1 - 1].arrested = true;
                        // Lane squads r16: the man's Stop of the answer (0x4E13F0 L117) stays,
                        // now the hold the 0x4DCC30 release deletes with his order.
                        if (Slot* ms = slot_for(m1 - 1);
                            ms && ms->stop12 && ms->stop12_crew) {
                            ms->stop12_crew = false;
                            ms->stop12_hold = true;
                        }
                    }
            }
            // Round 8: retail phase 5, the stamp switch on the victim's
            // class: a hood (0x1D) is replaced as the order's victim by his +0xBC (one level), so
            // the walk home, the hold test and custody are the boss's from here (his record, and
            // one for each of his +0x114 men, the hood among them).
            if (ai1 != ti1 && person_class(*target, ti1, world_.gang_command) == 29) {
                const std::uint32_t b1 = target->head_index1;
                const auto& ents = entities.all();
                if (b1 != 0 && b1 <= ents.size()) {
                    o.target_index1 = b1;
                    o.target_id = ents[b1 - 1].id;
                }
            }
            o.set_phase(3);   // return-leg with the captive
            return false;
        }
        case 3: {
            // ph3: walk home with the captive in tow (dest := home, GoTo
            // semantics with flags|0x10 PLANNED).
            if (!still_mine()) return lost_captive();
            o.flags |= kOrderPlanned;
            const std::uint16_t hc =
                o.dest_col != 0xFFFF ? o.dest_col : s.anchor_col;
            const std::uint16_t hr =
                o.dest_row != 0xFFFF ? o.dest_row : s.anchor_row;
            if (s.leg_active) {
                target->fine_col = e.fine_col;
                target->fine_row = e.fine_row;
            }
            if (!s.leg_active) {
                // An interior seize leaves the captor on an unwalkable
                // cell — step out through the pavement ring first (the
                // bomb-plant leave-leg precedent) so the home leg routes.
                // S39: unless the door scan finds the building's
                // door, which the walk's plan leaves by (MovementSystem::door_start).
                // 0x4D45B0. The order now addresses the
                // +BC leader of a class-29 victim. Give him a kind-32
                // copy with his own walk to the very same door.
                const int cls = person_class(*target, ti1, world_.gang_command);
                if (world_.driving && e.car_slot1 && ti1 != my_index1 &&
                    (cls == 26 || cls == 27 || cls == 28 || cls == 31) &&
                    movement.walkable(e.fine_col, e.fine_row) &&
                    movement.walkable(target->fine_col, target->fine_row) &&
                    world_.driving->maybe_start_journey(entities, s.entity_index, hc, hr, movement)) {
                    gate_copy(s, e, o, hc, hr, true);
                    const auto copy_held = [&](std::uint32_t id, std::size_t from) {
                        Slot* held = slot_for(id - 1);
                        if (!held) return;
                        Order copy = o;
                        copy.kind = OrderKind::ArrestEscort;
                        copy.target_index1 = id;
                        copy.target_id = entities.all()[id - 1].id;
                        copy.flags = kOrderAutoIssued;
                        copy.dest_col = hc;
                        copy.dest_row = hr;
                        if (auto* current = held->q.current_mutable()) *current = copy;
                        else held->q.assign(copy);
                        held->stop12 = held->stop12_hold = held->stop12_crew = false;
                        held->leg_active = false;
                        world_.driving->copy_member_ride(entities, from, id - 1, movement, rng);
                    };
                    copy_held(ti1, s.entity_index);
                    if (cls == 28 || cls == 31) {
                        for (auto m1 : crew_list(entities.all(), ti1)) {
                            const Entity& m = entities.all()[m1 - 1];
                            if (m.on_map() && m.arrested && !m.burning && !m.falling)
                                copy_held(m1, ti1 - 1);
                        }
                    }
                    return false;
                }
                target->fine_col = e.fine_col;
                target->fine_row = e.fine_row;
                if (!movement.walkable(e.fine_col, e.fine_row) &&
                    !movement.door_start(e.fine_col, e.fine_row)) {
                    bool out = false;
                    for (int radius = 1; radius <= 2 && !out; ++radius)
                        for (int dy = -radius; dy <= radius && !out; ++dy)
                            for (int dx = -radius; dx <= radius && !out;
                                 ++dx) {
                                if (std::max(std::abs(dx), std::abs(dy)) !=
                                    radius)
                                    continue;
                                if (!movement.walkable(e.fine_col + dx,
                                                       e.fine_row + dy))
                                    continue;
                                e.fine_col = static_cast<std::uint16_t>(
                                    e.fine_col + dx);
                                e.fine_row = static_cast<std::uint16_t>(
                                    e.fine_row + dy);
                                out = true;
                            }
                }
                movement.ensure_agent(s.entity_index);
                // Retail registers the prisoner (0x4D45B0 phase 6,
                // 04D/004D45B0.txt) only with the captor and the
                // victim both on the gang's hideout cell (gang +720 / +722);
                // a walk that ended anywhere else is LABEL_246: the done bit
                // and nobody registered. The leg went to the hideout cell
                // itself, inside a building: its first plan gave up, and
                // goto_done was taken for the arrival, so custody registered
                // at the grab. The leg goes to the hideout's door cell
                // (home_door_cell) and only its arrival registers.
                int dc = hc, dr = hr;
                if (!home_door_cell(movement, e.fine_col, e.fine_row, hc, hr, dc, dr))
                    return keep_hold();   // no cell to walk home to: LABEL_246, he stays held
                // S39: the walk home (0x4D45B0 -> 0x407068 = 0x564060) ends at the
                // hideout's door point when the scan finds it (walk_to_door).
                walk_to_door(movement, hc, hr, dc, dr);
                if (!movement.order_goto(s.entity_index, dc, dr)) {
                    // Sealed hideout: custody registers on the spot.
                    o.set_phase(2);
                    return false;
                }
                s.leg_active = true;
                // Retail's ph5 walk (0x401389 @L905) copies it to the men (vt+0xC8).
                gate_copy(s, e, o, dc, dr);
            } else if (movement.goto_done(s.entity_index)) {
                s.leg_active = false;
                if (!movement.goto_arrived(s.entity_index)) {
                    // LABEL_246: he is not at the hideout. No prisoner, no
                    // Msg_OrderFailed; the victim keeps his hold (round 6).
                    return keep_hold();
                }
                o.set_phase(2);
            }
            return false;
        }
        case 2: {
            // Retail's ph6 reads vt+0xD0 first (L953) and returns while it is closed.
            if (exec_gate_applies(e, o) && !gate_ph1(s, e, o)) return false;
            // ph2 at the hideout: CUSTODY REGISTRATION (retail ph6->ph7,
            // @0x4D5766: the report entry + the gang+0x17C prisoner record;
            // the armed captor's victim already submitted via 0x4E1790).
            // The order COMPLETES here; the captive stays arrested +
            // controlled at the hideout until the prisoner-choice
            // layer (weekly) resolves it — no tick timer exists in retail.
            if (!still_mine()) return lost_captive();
            target->fine_col = e.fine_col;
            target->fine_row = e.fine_row;
            // No money moves at custody. Retail has no ransom
            // (0x4D45B0 has no treasury access; the 0x5C record
            // ctor 0x4A69F0 / init 0x4A6C60 has no amount field).
            // Round 5: the class switch @0x4D5779-@0x4D5785 on the victim:
            //  - 26 / 27: one 0x5C record (0x402635, 0x4012AD(victim, gang)) on gang +0x17C;
            //  - 28 / 31 (0x1C / 0x1F): his record, then one for each man of his +0x114
            //    (LABEL_281), wherever the man stands;
            //  - 29 / 30, the default (0x4D59FD = LABEL_246): no record, only the done bit. He
            //    keeps 0x80 | 0x80000 and is never let go: no record to release, and neither the
            //    hood's vt+0x138 (0x6F8050, a follow) nor the command's (0x462F30, retn) frees
            //    him. . His escort link stays the captor (+0xA4):
            //    since round 6 the escort upkeep keeps a kidnap hold of these classes for good.
            const int vcls = person_class(*target, ti1, world_.gang_command);
            if (!fix_original_bugs_ && (vcls == 29 || vcls == kClassCommand)) {
                abductions_.erase(std::remove_if(abductions_.begin(), abductions_.end(),
                                                 [&](const Abduction& a) {
                                                     return a.captor_index1 == my_index1 &&
                                                            a.captive_index1 == ti1 && !a.held;
                                                 }),
                                  abductions_.end());
                o.set_phase(6);
                debrief(target);
                return true;
            }
            for (Abduction& ab : abductions_)
                if (ab.captor_index1 == my_index1 &&
                    ab.captive_index1 == ti1) {
                    ab.held = true;
                    draw_prisoner_told(ab, entities);
                }
            if (vcls == 28 || vcls == 31) {
                const auto& ents = entities.all();
                for (const std::uint32_t m1 : crew_list(ents, ti1)) {
                    if (m1 == 0 || m1 > ents.size()) continue;
                    const bool listed = std::any_of(
                        abductions_.begin(), abductions_.end(), [&](const Abduction& a) {
                            return a.captive_index1 == m1 && a.held && a.status == 0;
                        });
                    if (listed) continue;
                    Abduction ab;
                    ab.captor_index1 = my_index1;
                    ab.captive_index1 = m1;
                    ab.held = true;
                    draw_prisoner_told(ab, entities, true);
                    abductions_.push_back(std::move(ab));
                }
            }
            o.set_phase(6);   // retail ph6/7: custody verified + registered
            debrief(target);
            return true;
        }
        case 4:
        case 5:
            // Legacy-resume arms (an earlier save mid-handover): finish
            // the
            // old model's release so those files complete gracefully.
            release_captive(target, ti1);
            debrief(target);
            return true;
        default:
            // ph6/ph7: abort/cleanup (group flags cleanup +0x150 &= ~0xC).
            release_captive(target, ti1);
            debrief(target);
            return true;
    }
}

// Round 2: the grab's answer 1 on the record of the captor's +0x68.
// - The victim's vt+0x130. 0x462DB0 (classes 26 / 27 / 30): +0x84 |= 0x80 | 0x80000, +0xA4 := the
//   captor (the recode's seize, before this), the goals cleared, his old +0x68's vt+4, +0x68 := the
//   captor's record and its vt+8 (he is listed), a spot off its ring (0x404656 -> 0x60BAB0 on the
//   record +4), Stop(0, 12000, captor), the walk to the spot (0x407068(.., 0, 0)), vt+0x80.
//   0x4E13F0's submit (28 / 29 / 31): the same spot, Stop and walk for him and for each of his
//   +0x114 men, no list (no vt+8, his +0x68 untouched).
// - The captor (0x4D45B0, @0x4D4CA7-): the 29..31 sound; the order's +0x14 := a spot off
//   the ring, +0x10 := 0, +0xC |= 0x10 (the run), +0x50 := 0; Stop(0, 80, victim) and the walk to
//   it over it (0x401B5E = 0x568870); each +0x114 man the same with his own spot (@0x4D4D49) and
//   vt+0x80; phase 2 (0x800).
// REDUCTIONS (named): the captor's and the hood victim's +0x114 men take no spot (the recode's
// follow keeps them); the victim's Stop(0, 12000, captor) is goal 12 round 10
// (hold_stop12, pushed at the seize; round 9 moved the captor's Stop(0, 80) onto Slot::stop12).
// Part 2 (lane gaps1to1 r3): the victim's vt+0x80 runs after his walk push
// (0x462DB0 L46, 0x4E13F0 LABEL_42): his order record +0x54 is set (0x462DB0 makes one) and the
// walk is on top, so 0x5D7110 / 0x6F65C0 draws its rand(0x296). The captor's men's vt+0x80 go with
// their spots (not taken, above).
void OrderSystem::kidnap_surround(Slot& s, Entity& e, Entity& target, std::uint32_t ti1,
                                  bool hood_victim, MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    const std::uint32_t r = e.marker1;
    if (r == 0 || r > movement.records().size()) return;
    int c = 0, w = 0, sx = 0, sy = 0;
    {
        if (!hood_victim) {   // 0x462DB0: listed on the captor's record
            if (target.marker1 != 0) movement.record_remove(target.marker1, ti1);
            target.marker1 = r;
            movement.record_add(r, ti1);
        }
        movement.record_spot(r, rng, c, w, sx, sy);   // the victim's spot
        if (movement.order_goto(ti1 - 1, c, w)) movement.set_dest_sub(ti1 - 1, sx, sy);
        if (!hood_victim) {
            (void)rng.next_u32();   // the victim's vt+0x80: rand(0x296) (0x5D7110 L87)
        } else {
            // Lane squads r16: 0x4E13F0 @0x4E1555-@0x4E15DE (the
            // answer, both arms, before the contest 0x4E1790): after his own spot, Stop and walk,
            // each +0x114 man of the answerer in list order: his order's kind byte := 0 (not
            // written), goals flushed (0x407FD1), his own spot off the captor's record ring
            // (0x404656), Stop(0, 12000, captor) (0x402DB0), the walk to the spot over it
            // (0x407068) and vt+0x80 (0x5D7110: rand(0x296)); the victim's own vt+0x80 comes last
            // (@0x4E1624 / @0x4E1777). The Stop is Slot::stop12_crew (see there).
            const auto& ents = entities.all();
            const std::uint32_t cap1 = static_cast<std::uint32_t>(s.entity_index) + 1;
            for (const std::uint32_t m1 : crew_list(ents, ti1)) {
                if (m1 == 0 || m1 > ents.size()) continue;
                movement.record_spot(r, rng, c, w, sx, sy);
                if (Slot* ms = slot_for(m1 - 1)) {
                    stop12_push(*ms, week_time(), cap1);
                    ms->stop12_crew = true;
                    ms->leg_active = false;
                }
                if (movement.order_goto(m1 - 1, c, w)) movement.set_dest_sub(m1 - 1, sx, sy);
                (void)rng.next_u32();   // the man's vt+0x80: rand(0x296)
            }
            (void)rng.next_u32();   // the victim's vt+0x80: rand(0x296) (0x5D7110 L87)
        }
    }
    movement.record_spot(r, rng, c, w, sx, sy);   // the captor's
    movement.ensure_agent(s.entity_index);
    // Round 9: L510 Stop(0, 80, the order's victim) under the run (goal 12: he faces
    // the victim and plays the idle draws until the count is spent).
    stop12_push(s, 80, ti1);
    s.leg_active = movement.order_goto(s.entity_index, c, w);
    if (s.leg_active) {
        movement.set_dest_sub(s.entity_index, sx, sy);
        movement.set_run(s.entity_index, true);
    }
    // Lane squads r13 (0x4D45B0, @0x4D4D49): each +0x114 man the same, in the list's
    // order: his own spot off the record's ring (0x404656), the order's run bit, Stop(0, 80,
    // victim) on his goals (L618) and the walk to the spot over it (0x401B5E), then vt+0x80 (the
    // 0x296 draw). The Stop runs when the walk is over (run_squad_member). REDUCTION (named): the
    // men are the leader's squad (the recode's followers with a cloned order), not the +0x114 list.
    auto& all = entities.all_mutable();
    const std::uint32_t me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    for (const std::uint32_t m1 : e.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        Entity& m = all[m1 - 1];
        if (!m.alive || !m.on_map() || m.aboard || m.squad_leader1 != me1) continue;
        Slot* ms = slot_for(m1 - 1);
        if (!ms || !ms->q.has_current()) continue;
        movement.record_spot(r, rng, c, w, sx, sy);
        stop12_push(*ms, 80, ti1);
        movement.ensure_agent(m1 - 1);
        ms->leg_active = false;
        if (movement.order_goto(m1 - 1, c, w)) {
            movement.set_dest_sub(m1 - 1, sx, sy);
            movement.set_run(m1 - 1, true);
        }
        (void)rng.next_u32();   // the man's vt+0x80: rand(0x296)
    }
}

// Tail (0x1D): follow at distance without engaging. Completes only when the
// target is gone (the original's tail order runs until cancelled).
bool OrderSystem::execute_tail(Slot& s, Entity& e, const Order& o,
                               MovementSystem& movement, EntityStore& entities) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (target_gone(target)) return true;
    // Round 12: 0x4D4460 phase 0 reads vt+0xD0 (L36; closed: Stop(1, 0)), pushes the
    // pursuit goal 0x401B77 and copies it to the men (vt+0xC8, L69): each pursues the target.
    if (exec_gate_applies(e, o) && rest_gate(s) == 0) {
        if (!gate_ph0(s, e, o)) return false;
        gate_copy(s, e, o, target->fine_col, target->fine_row, false, ti1, 3);
    }
    const int range =
        std::max(std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                 std::abs(static_cast<int>(target->fine_row) - e.fine_row));
    if (range > 4) chase_target(s, e, *target, movement, 3, true);   // pursuit
    else if (s.leg_active) {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
    }
    return false;
}

// Guard location/position (0x01/0x1E, exec 0x4CBD00): walk to the order's
// destination and hold it. Guards hold forever.
// GUARD-01 (GitHub #8): 0x4CBD00 (04C/004CBD00.txt), Guard Location on a building.
//  - phase 0: vt+0xD0, the walk to the door (0x607530 on the dest, 0x4C5810);
//  - phase 1: vt+0xD0, then the door test 0x609F40. It passes: with bit 0x100 (the card's Wait)
//    the bit goes and 0x4DC130 holds him there; else 0x40573B(-1) = 0x4C56E0 walks him and his
//    men into the building, bark 24 for the local gang, the stimulus 11 and phase 2. It fails:
//    barks 4 / 5, Msg_OrderFailed and the done bit;
//  - done (phase 2 spent): on the dest cell he stands (Stop 12000); off it the door test again:
//    phase 0 when it passes, else the order ends.
// The recode never sets the done bit itself: on a guard order it is the watch strip's Continue.
int OrderSystem::guard_building_4CBD00(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                       EntityStore& entities, IRng& rng) {
    if (!world_.grid || !world_.civilians || o.dest_col == 0xFFFF) return -1;
    const Cell* site = world_.grid->at(o.dest_col, o.dest_row);
    if (!site || site->type < 1 || site->type > 11) return -1;
    if (o.phase() == 2) {
        if (movement.goto_active(s.entity_index)) return 0;   // 0x4C56E0's walk in
        s.leg_active = false;
        if (e.fine_col == o.dest_col && e.fine_row == o.dest_row) return 0;   // he stands in there
        if (waiting(s.wait_ticks)) return 0;
        const int gang = (e.gang >= 0 && e.gang < kMaxGangs) ? e.gang : 15;
        if (!world_.civilians->buy_site_gate(o.dest_col, o.dest_row, gang, movement, rng)) {
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return 1;
        }
        s.wait_ticks = 166;   // recode guard: no new walk on every tick when the way in is shut
        o.door_col = 0xFFFF;
        o.set_phase(0);
        return 0;
    }
    const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegSite);
    if (leg == -2) return -1;
    if (leg == 0) return 0;
    if (leg < 0) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return 1;
    }
    if ((o.flags & kOrderNoDistract) != 0) {
        o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderNoDistract);
        Order hold;
        hold.kind = OrderKind::GuardPosition;
        hold.flags = kOrderAutoIssued;
        hold.dest_col = e.fine_col;
        hold.dest_row = e.fine_row;
        if (telegram_order_reportable(o))
            telegram_event(TelegramKind::OrderWaiting, static_cast<std::uint32_t>(s.entity_index) + 1,
                           static_cast<std::uint8_t>(o.kind));
        o.set_phase(1);
        s.q.preempt(hold);
        return 0;
    }
    reveal_arrival(e, o.dest_col, o.dest_row);
    push_employ_police_bark(s.entity_index, e, 24, 0);
    stimulus_11_at_dest(s, o);
    walk_in_crew_4C56E0(s, o, movement, entities, rng, -1);
    o.set_phase(2);
    return 0;
}

bool OrderSystem::execute_guard(Slot& s, Entity& e, const Order& o,
                                MovementSystem& movement, IRng& rng) {
    // A hold released by the watch strip's Continue (0x4DC2E0
    // sets +12 |= 1 and empties its sub-goal stack, 0x5631B0) ends here at
    // its next step. Nothing else sets the bit on a guard order.
    if (o.flags & kOrderDone) {
        // That 0x5631B0 took the step with the walk goal
        // (0x5D2740): a guard released on his way to the post stands there.
        if (s.leg_active) {
            movement.cancel_goto(s.entity_index);
            movement.halt_walk(e, s.entity_index, rng);
        }
        return true;
    }
    const std::uint16_t gc = o.dest_col != 0xFFFF ? o.dest_col : s.anchor_col;
    const std::uint16_t gr = o.dest_row != 0xFFFF ? o.dest_row : s.anchor_row;
    const int here = std::max(std::abs(static_cast<int>(gc) - e.fine_col),
                              std::abs(static_cast<int>(gr) - e.fine_row));
    // Where the walk to the post can end: the post, or the nearest walkable
    // cell of its radius 1..2 ring (a post indoors is stood at its door).
    int tc = gc, tr = gr;
    bool found = movement.walkable(tc, tr);
    for (int radius = 1; radius <= 2 && !found; ++radius)
        for (int dy = -radius; dy <= radius && !found; ++dy)
            for (int dx = -radius; dx <= radius && !found; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (movement.walkable(gc + dx, gr + dy)) {
                    tc = gc + dx;
                    tr = gr + dy;
                    found = true;
                }
            }
    // He is on post within a cell of it, or on that door cell when
    // the pavement starts two cells out (a block-centre post with all eight
    // neighbours built). At two cells the walk arrived and "within one" was
    // never met: the arrived leg was ordered again on every tick.
    const int reach =
        found ? std::max(1, std::max(std::abs(tc - static_cast<int>(gc)),
                                     std::abs(tr - static_cast<int>(gr))))
              : 1;
    // Round 12: 0x4CBD00 reads vt+0xD0 at phase 0 before the walk L170 (L154) and at
    // phase 1 once it is spent, before the 0x609F40 test (L79); the walk is copied to the men.
    const bool gate = exec_gate_applies(e, o);
    const bool walk_out = gate && (rest_gate(s) == 1 || rest_gate(s) == 2);
    if (walk_out && (here <= reach || (s.leg_active && movement.goto_done(s.entity_index))) &&
        !gate_ph1(s, e, o))
        return false;
    if (here > reach) {
        // Retail's Guard, phase 1 (0x4CBD00, 04C/004CBD00.txt)
        // : the route goal has ended; when the arrival test (0x609F40
        // through thunk 0x4046A6) fails he barks (samples 4 / 5),
        // Msg_OrderFailed goes out (0x40818E, order flags & 0xA0) and the
        // order's done bit is set. A leg that gave up was ordered again on
        // every tick instead: the Guard never ended and its walker spent a
        // plan a tick.
        if (s.leg_active && movement.goto_done(s.entity_index) &&
            !movement.goto_arrived(s.entity_index)) {
            s.leg_active = false;
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        if (!s.leg_active && gate && rest_gate(s) == 0 && !gate_ph0(s, e, o))
            return false;   // LABEL_30: Stop(1, 0)
        if (!s.leg_active || movement.goto_done(s.entity_index)) {
            movement.ensure_agent(s.entity_index);
            if (!found) {
                // An unreachable post reports (retail
                // 0x4CBD00 GuardLocation carries the 0x40818E wire) —
                // the guard never stood it.
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (!movement.order_goto(s.entity_index, tc, tr)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (tc == gc && tr == gr)
                movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
            s.leg_active = true;
            if (gate) gate_copy(s, e, o, tc, tr);
        }
        return false;
    }
    s.leg_active = false;
    // On post = arrived at the guard cell (goal-arrival reveal).
    reveal_arrival(e, gc, gr);
    // The waiting Guard, 0x4CB0C0 phase 1 with 0x8000 (@0x4CB2D6-@0x4CB2E1): his
    // team's +0x179 := 1, Stop(0, 32), vt+0x80 - again every 32 ticks while he stands.
    if (o.kind == OrderKind::GuardPosition && (o.flags & kOrderHandedBack) != 0 &&
        !waiting(s.wait_ticks)) {
        if (world_.team_poke) world_.team_poke(s.entity_index);
        s.wait_ticks = 32;
    }
    // On post he stands (0x4CBD00's done arm: Stop 12000 and the walk restart). The
    // executor itself looks at nobody: who a standing man fires on is the hood
    // tick's look (0x6F22D0's goal-1 cadence, AcquireTarget 0x6F76B0) with its
    // keep test, which drops a gang man at Alliance or Peace
    // (World::threat_kept, sim/street_look.cpp). The old scan here shot the
    // nearest man of any other gang within five cells whatever the stance: with
    // the hit tables wired that is what set the rivals at each other inside
    // the first ten weeks.
    return false;
}

// ---- the police post squad's order --------------------
// Retail: the station-post former 0x574DF0 makes a squad (a new 0xCC tag-18
// head, vt 0x782360) and books it a kind-0x1E order at the 0x6071E0 door point
// whose template flags carry bit 0 (0x5751D9; setOrder 0x745860 -> 0x568810 ->
// 0x567220 copies it to the runtime order's +12, the done bit). The squad
// dispatcher 0x743CE0 runs the kind's tick when the squad's goal stack is
// empty: case 0x1E is 0x747290 (case 0x15, 0x7477D0, is the RAID tick).
// Recode: the head is the post's first constable (X2's reduction) and runs
// 0x747290 below; the squad's goal stack is his walk (s.leg_active) and the
// Stop(0, 12000) wait (s.wait_ticks). His men run what they are handed.
bool OrderSystem::police_post_order(const Entity& e, const Order& o) {
    // Lane squads r10: the class-18 guard squad's kind-1 order (0x747A30, the Guard list) is
    // the post's shape: its head's GuardLocation names the head, its men stand on a Stand
    // naming him.
    return e.raw_tag >= 17 && e.raw_tag <= 20 && o.target_index1 != 0 &&
           (o.kind == OrderKind::GuardPosition || o.kind == OrderKind::GuardLocation ||
            o.kind == OrderKind::Stand);
}

void OrderSystem::police_post_men(std::size_t head, const EntityStore& entities,
                                  std::vector<std::uint32_t>& out) {
    const auto& all = entities.all();
    if (!post_men_built_) {
        post_men_.clear();
        for (const Slot& ms : slots_) {
            const Order* mo = ms.q.current();
            if (!mo || ms.entity_index >= all.size()) continue;
            if (!police_post_order(all[ms.entity_index], *mo)) continue;
            if (mo->target_index1 - 1 == ms.entity_index) continue;   // the head himself
            post_men_.emplace_back(mo->target_index1 - 1, ms.entity_index);
        }
        post_men_built_ = true;
    }
    out.clear();
    for (const auto& [h, m] : post_men_) {
        if (h != head || m >= all.size() || !all[m].alive || all[m].custody) continue;
        const Slot* ms = slot_for(m);
        const Order* mo = ms ? ms->q.current() : nullptr;
        if (mo && police_post_order(all[m], *mo) && mo->target_index1 == head + 1)
            out.push_back(m);
    }
}

// 0x744FE0: a man is idle with no order, an order of kind 4, or a top goal
// that is a wait (Stop with +0xA set, 12, or 6 over such a Stop). The recode's
// men are on Stand (idle) or walking a handed leg (goal 2: not idle).
bool OrderSystem::police_post_idle(std::size_t head, const EntityStore& entities) {
    std::vector<std::uint32_t> men;
    police_post_men(head, entities, men);
    for (const std::uint32_t m : men) {
        const Slot* ms = slot_for(m);
        const Order* mo = ms ? ms->q.current() : nullptr;
        if (mo && mo->kind != OrderKind::Stand) return false;
    }
    return true;
}

// 0x747F90 (squad vt+0xC8): every man not dead or arrested (+0x24 &
// 0x38000000) gets a copy of the squad's order (0x568CF0) re-rooted at his own
// position (0x565F00). 0x565F00 runs 0x562990 on each leg goal of the copy:
// the leg's end byte along its axis moves by 8 * (rand(2 / 3) % 4), up when
// rand % 2 (the sign draw first), re-rolled until the spot passes 0x609AC0
// (a street cell's walkable quadrant; at most 25 rolls inside 0..95), and
// the cross axis keeps the byte he walks on. That is how each man ends 0..24
// sub from the head (C13 s3: 6531 at (82,33) beside his head's (82,49)).
// With the head and the man both on the post
// cell, the copy is retail's lane chain: the head's 0x565120 goals, 0x565E40's prefix
// route from the man to the first of them, 0x562990 on every goal, then 0x563670's
// drop / merge / corner cut (MovementSystem::lane_copy), and the man walks those goals
// from the hand-off (0x747F90 hands the goal list over; vt+0x80 starts it). a man off the
// post cell (or under a head off it) copies the same way, his prefix
// being 0x564060's long route (0x5642C0 -> 0x563DB0 -> 0x564850) and every goal rolled
// (MovementSystem::lane_far); he walks retail's goals, not the ped router's planned path.
void OrderSystem::police_post_hand_off(std::size_t head, const Order& o, bool walk,
                                       MovementSystem& movement, EntityStore& entities,
                                       IRng& rng, const std::vector<std::uint32_t>* escort) {
    std::vector<std::uint32_t> post;
    if (!escort) police_post_men(head, entities, post);
    const auto& men = escort ? *escort : post;
    const auto& all = entities.all();
    // The squad's goals: 0x564060 inside one cell is one 0x565120 (flag 0), from the
    // head's position to the dest Pos6.
    const Entity& hd = all[head];
    const bool head_in = hd.fine_col == o.dest_col && hd.fine_row == o.dest_row;
    const std::vector<MovementSystem::LaneGoal> squad =
        head_in ? movement.lane_route_cell(o.dest_col, o.dest_row, hd.sub_x, hd.sub_y, o.dest_sub_x,
                                           o.dest_sub_y)
                : std::vector<MovementSystem::LaneGoal>{};
    // 0x744A70: the head compiles once before vt+0xC8. Hand
    // out that uncut list and keep it on the head (no second route).
    // 0x744A70 -> 0x568870 case 0, and 0x565E40 on each
    // member: both call 0x407068 = 0x564060. Across cells either end can take
    // the building scan, including a member starting inside.
    std::optional<CivilianRouteArms> scans;
    if (world_.civilians) scans.emplace(*world_.civilians, movement);
    const auto* arms = scans ? &*scans : nullptr;
    std::vector<MovementSystem::WorldGoal> squad_far;
    if (walk) {
        if (head_in) {
            for (const MovementSystem::LaneGoal& g : squad)
                squad_far.push_back({o.dest_col * 96 + g.sx, o.dest_row * 96 + g.sy, g.gx, g.gy,
                                     g.cut});
        } else {
            movement.route_goals(head, hd.fine_col, hd.fine_row, hd.sub_x, hd.sub_y, o.dest_col,
                                 o.dest_row, o.dest_sub_x, o.dest_sub_y, 1, squad_far, arms, &rng, true);
            if (movement.has_router()) movement.set_goals(head, hd, squad_far, false);
        }
    }
    const auto quad = [&](int sx, int sy) {
        return movement.street_quadrant(o.dest_col, o.dest_row, sx, sy);
    };
    const bool stop = !walk && (o.flags & kOrderDone);   // 0x747290
    for (const std::uint32_t m : men) {
        Slot* ms = slot_for(m);
        if (!ms || !all[m].alive || all[m].custody || all[m].burning || all[m].falling)
            continue;   // 0x747F90 L26
        // 0x747F90 copies a walk or a Stop here, replacing every old goal.
        if (world_.driving) world_.driving->end_ride(entities, m, movement);
        Order c;
        std::vector<MovementSystem::LaneGoal> lane;
        bool chain = false;
        if (walk) {
            c = o;
            const Entity& me = all[m];
            const bool inside = me.fine_col == o.dest_col && me.fine_row == o.dest_row;
            if (inside && !squad.empty()) {
                chain = true;
                lane = MovementSystem::lane_copy(
                    me.sub_x, me.sub_y, squad, rng, quad,
                    [&](int ax, int ay, int bx, int by) {   // The post cell's full rule
                        return movement.lane_route_cell(o.dest_col, o.dest_row, ax, ay, bx, by);
                    });
                c.dest_sub_x = lane.empty() ? me.sub_x : lane.back().sx;
                c.dest_sub_y = lane.empty() ? me.sub_y : lane.back().sy;
            } else if (!squad_far.empty() &&
                       movement.lane_far(m, me.fine_col, me.fine_row, me.sub_x, me.sub_y,
                                         squad_far, rng, lane, arms, true)) {
                // 0x565E40's prefix is 0x564060's long route to the squad's first goal;
                // 0x562990 rolls each of its goals and the squad's, 0x563670 cuts them.
                chain = true;
                c.dest_sub_x = lane.back().sx;
                c.dest_sub_y = lane.back().sy;
            } else if (movement.has_router()) {
                c.kind = OrderKind::Stand;   // 0x565E40: no Walk to prefix
                c.flags = kOrderAutoIssued;
                c.target_index1 = static_cast<std::uint32_t>(head) + 1;
            }
        } else {
            // A copy with no goal: he stands (C13: kind 4 / Stop). One who
            // already stands on it is left as he is.
            const Order* mo = ms->q.current();
            if (!stop && mo && mo->kind == OrderKind::Stand && !ms->leg_active) continue;
            c.kind = OrderKind::Stand;
            c.flags = kOrderAutoIssued;
            c.target_index1 = static_cast<std::uint32_t>(head) + 1;
        }
        if (ms->leg_active) {
            movement.cancel_goto(m);
            // The goal-less copy replaces his walk. 0x747F90 copies
            // the head's order onto him by 0x40145B = 0x568CF0, which deletes his goal list
            // (+0x5C loop) and clones the head's; the head's holds only the Stop(0, 12000)
            // 0x747290 pushed on an empty list (0x743CE0 runs the exec only when 0x4033EB
            // finds no goal), so 0x565E40 finds no Walk goal to prefix. The step is
            // the walk goal's own (0x5D2740): he stands where he is.
            if (!walk) movement.halt_walk(entities.all_mutable()[m], m, rng);
        }
        if (escort) {
            suspend_install(m, c, SuspendRule::AsIs);   // overwrite the escort copy, keep the order under it
        } else {
            reset_slot(*ms);
            ms->q.assign(c);
        }
        // The copied goals run from the hand-off.
        if (chain && !lane.empty()) {
            movement.ensure_agent(m);
            if (movement.order_goto(m, o.dest_col, o.dest_row)) {
                movement.set_dest_sub(m, c.dest_sub_x, c.dest_sub_y);
                movement.set_lane(m, lane);
                ms->leg_active = true;
            }
        }
        // 0x747F90, 0x519470: one draw with a Walk or Stop on top.
        if (ms->leg_active || stop) (void)rng.next_u32();
    }
    if (stop || !squad_far.empty()) (void)rng.next_u32();   // 0x744A70 L36, head last
}

// Lane squads r10: the class-18 investigation squad's kind-33 tick
// 0x747080 (read whole; vtable tick 0x743CE0 -> 0x40303F -> 0x747080, run when the squad's goal
// stack is empty: a route in hand is a goal, the recode's s.leg_active). 0x576B30 books the order
// (kind 33, flags clear, no Pos) and sets the squad's +0xC0 to the crime.
//  - done bit (@0x747235-@0x747287): the squad on the station's cell (dept +3816 / +3818) ->
//    Stop(1, 0) and vt+0x80, held standing; else dest := the station, 0x40131B (0x744A70: the
//    route, vt+0xC8 to the men) and vt+0x80. Nothing clears the bit (the weekly 0x7425E0 clears
//    the phase and the goals only, @0x7425E0 L341 / L349): the squad goes out once, then waits
//    at the station until its crime ends and it disbands;
//  - no case (+0xC0) -> the done bit; phase 0: vt+0xD0 (the men idle; none here) false -> nothing;
//    true -> rand(0x2D2) % 3: 0 the done bit; 1 dest := the case's Pos and 0x408C33 (0x609CF0, the
//    street-door gate, its own draw) -> 0x40131B and phase 1, else the done bit; 2 a witness of
//    the case's +0x18 / +0x1C list at rand(0x2D3) % n, dest := his +0x3E / +0x3F cell with subs
//    48 / 48, 0x40131B and phase 1, with none the done bit. Phase 1: phase 2, Stop(0, the order's
//    +8 word = 0) and vt+0xC8. Phase 2: dest := the station, 0x40131B, the done bit.
// The station is the slot's anchor; the walkers do not enter built cells, so the route ends at the
// cell's door (home_door_cell) and "on the station" is that cell too. Reductions (named): the
// squad's 0x168 car (0x576B30) and its men (none are given an investigation squad).
void OrderSystem::execute_police_investigation(Slot& s, Entity& e, Order& o,
                                               MovementSystem& movement, IRng& rng) {
    const std::size_t idx = s.entity_index;
    // Lane squads r12: a car goal on the squad's stack (0x744A70's vehicle arm: the head's ride, his
    // men's goals 10) is the goal on top: no kind tick until it is off. The walk the rest of the way
    // is the ride's end (0x743CE0; adopt_post_ride_walk).
    if (world_.driving && world_.driving->riding(idx)) return;
    movement.ensure_agent(idx);
    movement.set_controlled(idx, true);
    if (waiting(s.wait_ticks)) return;
    if (s.leg_active) {
        if (!movement.goto_done(idx)) return;   // the route goal is on the stack: no kind tick
        s.leg_active = false;
    }
    const auto route_to = [&](int col, int row) {
        int dc = col, dr = row;
        if (!home_door_cell(movement, e.fine_col, e.fine_row, col, row, dc, dr)) return;
        walk_to_door(movement, col, row, dc, dr);
        if (dc == e.fine_col && dr == e.fine_row) return;   // already there: no goal
        // 0x40131B = 0x744A70, the squad's move: a car goal when the squad has its 0x168 car and
        // 0x4BFE00's gate wants it (the car more than 1800 fine units off, or across the river),
        // else the walk.
        if (world_.police_squad_ride && world_.police_squad_ride(idx, dc, dr)) return;
        if (movement.order_goto(idx, dc, dr)) s.leg_active = true;
    };
    if (o.flags & kOrderDone) {
        int dc = s.anchor_col, dr = s.anchor_row;
        const bool home = home_door_cell(movement, e.fine_col, e.fine_row, s.anchor_col,
                                         s.anchor_row, dc, dr);
        if (home) walk_to_door(movement, s.anchor_col, s.anchor_row, dc, dr);
        const bool there = (e.fine_col == s.anchor_col && e.fine_row == s.anchor_row) ||
                           (home && e.fine_col == dc && e.fine_row == dr);
        if (!there) route_to(s.anchor_col, s.anchor_row);
        return;
    }
    OrderWorldContext::PoliceCase pc;
    if (!world_.police_case || !world_.police_case(idx, pc)) {
        o.flags |= kOrderDone;
        return;
    }
    switch (o.phase()) {
        case 0: {
            if (world_.police_men_idle && !world_.police_men_idle(idx)) return;
            const std::uint32_t roll = rng.next_u32() % 3u;   // rand(0x2D2) % 3
            sim_log("police-look: investigation squad %zu rolls %u (0x747080 phase 0)", idx,
                    static_cast<unsigned>(roll));
            if (roll == 1) {
                if (world_.police_site_gate && world_.police_site_gate(pc.col, pc.row)) {
                    route_to(pc.col, pc.row);
                    o.set_phase(1);
                } else {
                    o.flags |= kOrderDone;
                }
            } else if (roll == 2) {
                if (pc.witness_homes.empty()) {
                    o.flags |= kOrderDone;
                } else {
                    const auto& h = pc.witness_homes[rng.next_u32() % pc.witness_homes.size()];
                    route_to(h.first, h.second);   // rand(0x2D3) % n
                    o.set_phase(1);
                }
            } else {
                o.flags |= kOrderDone;
            }
            return;
        }
        case 1:
            o.set_phase(2);   // Stop(0, 0) and vt+0xC8 (no men)
            return;
        case 2:
            route_to(s.anchor_col, s.anchor_row);
            o.flags |= kOrderDone;
            return;
        default:
            o.flags |= kOrderDone;
            return;
    }
}

void OrderSystem::execute_police_post(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                      EntityStore& entities, IRng& rng) {
    movement.ensure_agent(s.entity_index);
    movement.set_controlled(s.entity_index, true);
    const std::size_t head = o.target_index1 - 1;
    const auto stand = [&] {
        if (s.leg_active) movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        Order st;
        st.kind = OrderKind::Stand;
        st.flags = kOrderAutoIssued;
        st.target_index1 = o.target_index1;
        s.q.replace_current(st);
    };
    if (head != s.entity_index) {
        // A man runs the goals he holds. A copy with a walk (phase 1, the
        // done bit clear) walks to his rolled spot; with none (the done bit,
        // or phase 0) he has no goal and stands. C13 s3: each man ends his
        // walk with no goal for a tick, then holds kind 4 / Stop.
        if (o.phase() == 1 && !(o.flags & kOrderDone)) {
            if (!s.leg_active) {
                if (movement.order_goto(s.entity_index, o.dest_col, o.dest_row)) {
                    movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
                    s.leg_active = true;
                    return;
                }
            } else if (!movement.goto_done(s.entity_index)) {
                return;
            }
        }
        stand();
        return;
    }
    // The head: 0x747290 (074/00747290.txt).
    if (waiting(s.wait_ticks)) return;   // Stop(0, 12000) on the squad's goal stack
    // Lane squads r7: the squad's goal 1 with +10 = 1 (kOrderSquadWait, the Stop(1, 0) below).
    // 0x743CE0 walks the +0x98 men and, when every man's +0x54 is none or of kind 4,
    // sets the Stop's count +8 := 1; LABEL_36 then runs 0x516A70 on the squad, whose case 1 ends
    // in 0x5D2740 case 1: a mode-1 Stop with count 1 is destroyed (0x5E0670). The
    // tick does not run on that update (the goal was on top when 0x743CE0 looked); it runs on the
    // squad's next update. The men are the post's (police_post_men, the set 0x744FE0's port
    // reads); the recode's free man is one with no order or a Stand. Reductions (named): the
    // Stop's frame gate (+0x0F zero) and the idle pick 0x5E0560's draws are not made (the
    // recode's Stop analogues count no frame, a).
    if (o.flags & kOrderSquadWait) {
        if (police_post_idle(head, entities))
            o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderSquadWait);
        return;
    }
    // 0x40124E(1, 0) = 0x565C30: the squad's Stop that waits for its men (then vt+0x80).
    const auto wait_for_men = [&] {
        if (s.leg_active) movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        o.flags |= kOrderSquadWait;
    };
    std::vector<std::uint32_t> men;
    if ((o.flags & kOrderDone) != 0 && o.kind == OrderKind::GuardLocation) {
        // Lane squads r10: 0x747A30's done arm (@0x747ADF-@0x747B1E), the class-18 guard
        // squad's kind-1 tick (vtable tick 0x743CE0 -> 0x403742 -> 0x747A30). Phases 0 / 1 are
        // 0x747290's (above). The done arm tests the head alone: on the order's +0x14 / +0x16
        // cell -> 0x40124E(0, 12000) (the Stop that holds him) and vt+0x80, with no vt+0xC8;
        // else the done bit and the phase are cleared and the next tick starts over (idle ->
        // 0x744A70 routes the head home and vt+0xC8 sends the men after him).
        // 0x747A30: compare the exact cell, even indoors.
        if (e.fine_col == o.dest_col && e.fine_row == o.dest_row) {
            if (s.leg_active) movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.wait_ticks = static_cast<std::uint16_t>(week_time());
            sim_log("police-look: guard squad %zu holds its post (0x747A30 done arm)", head);
            return;
        }
        sim_log("police-look: guard squad %zu is off its post: the bit and phase cleared (0x747A30)",
                head);
        o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderDone);
        o.set_phase(0);
        return;
    }
    if (o.flags & kOrderDone) {
        // Done bit: v6 = nobody of the squad (head or man) on the dest cell.
        bool v6 = e.fine_col != o.dest_col || e.fine_row != o.dest_row;
        police_post_men(head, entities, men);
        const auto& all = entities.all();
        for (const std::uint32_t m : men)
            if (all[m].fine_col == o.dest_col && all[m].fine_row == o.dest_row) v6 = false;
        if (v6) {
            // 0x565C30(0, 12000): Stop with +8 = 12000, then vt+0xC8 / vt+0x80.
            if (s.leg_active) movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.wait_ticks = static_cast<std::uint16_t>(week_time());
            police_post_hand_off(head, o, false, movement, entities, rng);
            return;
        }
        o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderDone);
        o.set_phase(0);
        return;
    }
    switch (o.phase()) {
        case 0: {
            // Not idle: Stop(1, 0) + vt+0x80, the squad waits for its men.
            if (!police_post_idle(head, entities)) {
                wait_for_men();
                return;
            }
            o.set_phase(1);
            // 0x744A70: post squads have no car (+0xB8), so the order's kind
            // byte goes to 0 for 0x568870, whose case 0 routes the squad's
            // position to the dest Pos6 (0x564060); vt+0xC8 then copies it to
            // the men and vt+0x80 starts the head's goal. Standing on the Pos6
            // already, the route has no goal and the men have none to copy.
            // 0x564060,95-99: hand through a building Pos6 too.
            // The mover walks to its door and then onto the indoor cell.
            const bool there = e.fine_col == o.dest_col && e.fine_row == o.dest_row &&
                               e.sub_x == o.dest_sub_x && e.sub_y == o.dest_sub_y;
            s.leg_active = false;
            if (!there && movement.order_goto(s.entity_index, o.dest_col, o.dest_row)) {
                movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
                // On the post cell the head walks 0x565120's goals (the minor
                // axis first; X5.4: the recode took y first).
                if (e.fine_col == o.dest_col && e.fine_row == o.dest_row)
                    movement.set_lane(s.entity_index,
                                      movement.lane_route_cell(o.dest_col, o.dest_row,
                                                               e.sub_x, e.sub_y, o.dest_sub_x,
                                                               o.dest_sub_y));
                s.leg_active = true;
            }
            police_post_hand_off(head, o, s.leg_active, movement, entities, rng);
            return;
        }
        case 1:
            if (s.leg_active && !movement.goto_done(s.entity_index)) return;   // the route runs
            s.leg_active = false;
            // Idle: the done bit; otherwise Stop(1, 0) until the men stand.
            if (police_post_idle(head, entities)) o.flags |= kOrderDone;
            else wait_for_men();
            return;
        default:
            return;
    }
}

// The Ambush exec 0x4D2840. An empty blob A ends
// the order (flags |= 1). ph0: once the squad is gathered (vt+0xD0 =
// 0x4C5F70, squad_gathered; else the 0x565C30 stand) route to a 0x4D9280
// random area point, phase 1; ph1 (the route goal done): with bit 8 (the job card's
// wait option) clear it and 0x4DC130 — a GuardPosition (0x1E) hold pushed
// over the order at the stand plus the Msg_OrderWaiting line (0x481480) —
// else back to ph0 for the next point. The order loops until cancelled or
// the week flush (no kill completion: the old "springs once" guard reading
// had no retail basis).
// The exec has NO engagement code - its callees are 0x4125C0, 0x4C5D70, 0x4D9280,
// 0x4C5810, 0x565C30 and 0x4DC130 (0x4D2840), nothing reads "the order is an Ambush" to fire
// (0x4C3DD0 reads the kind only at its exec switch and at `!= 4` / `== 20`; the hood tick
// 0x6F22D0 never reads +0x10; the look / engage family has no 0x17 compare), so the roaming
// squad shoots exactly when the ordinary hood / head looks and stimuli make it shoot, and the
// wait hold it pushes is the kind-0x1E wait (0x4CB0C0: positions only). Phase 0 writes the
// point (+0x14 / +0x18), then phase 1, then the trip 0x4C5810 (the car decision, else the
// route): a refused route leaves phase 1 with no goal and the NEXT exec takes phase 1's arm -
// no second point is drawn.
bool OrderSystem::execute_ambush(Slot& s, Entity& e, Order& o,
                                 MovementSystem& movement, EntityStore& entities,
                                 IRng& rng) {
    seed_area(o);
    if (o.area.empty() || o.area.count() == 0) o.flags |= kOrderDone;
    if (o.flags & kOrderDone) return true;
    switch (o.phase()) {
        case 0: {
            // vt+0xD0 0x4C5F70 (L56; round 12: the shared arm's phase-0 site, every leg).
            if (!gate_ph0(s, e, o)) return false;
            int tc = 0, tr = 0;
            MovementSystem::SpotRing point;
            if (!random_area_point(o, movement, rng, tc, tr, &point)) return false;
            o.dest_sub_x = point.sx;
            o.dest_sub_y = point.sy;
            o.dest_col = static_cast<std::uint16_t>(tc);
            o.dest_row = static_cast<std::uint16_t>(tr);
            o.set_phase(1);
            s.scan_count = 0;
            const int r = ambush_trip(s, o.dest_col, o.dest_row, movement, entities);
            // (lane gaps1to1 r5): 0x4D2840 L63 returns 0x401389 = 0x4C5810,
            // whose walk arm runs vt+0x80 after 0x401B5E whether or not the route
            // pushed goals: the head holds the order, rand(0x296) (0x5D7110 L86). The car arm
            // (vt+0xE8, r == 0) draws none; ph1's resumed trip after a car leg is the recode's.
            if (r == 1) s.leg_active = true;
            else if (r == 2) s.scan_count = 1;
            if (r != 2) gate_copy(s, e, o, o.dest_col, o.dest_row, r == 0);
            if (r == 1 && !movement.goto_done(s.entity_index)) (void)rng.next_u32();
            return false;
        }
        case 1: {
            if (s.leg_active) {
                if (!movement.goto_done(s.entity_index)) return false;
                s.leg_active = false;
            } else if (s.scan_count == 0) {
                // The point's trip is still in hand (a car leg, or its walk not yet started).
                const int r = ambush_trip(s, o.dest_col, o.dest_row, movement, entities);
                if (r == 1) {
                    s.leg_active = true;
                    gate_copy(s, e, o, o.dest_col, o.dest_row);
                } else if (r == 2) {
                    s.scan_count = 1;
                }
                return false;
            }
            s.scan_count = 0;
            s.gate_state = 0;   // phase 1 reads no gate; the next leg's phase 0 does
            if (o.flags & kOrderNoDistract) {
                o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderNoDistract);
                Order hold;
                hold.kind = OrderKind::GuardPosition;
                hold.flags = kOrderAutoIssued;
                hold.dest_col = e.fine_col;
                hold.dest_row = e.fine_row;
                if (telegram_order_reportable(o))
                    telegram_event(TelegramKind::OrderWaiting,
                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                   static_cast<std::uint8_t>(o.kind));
                s.q.preempt(hold);
                return false;
            }
            o.set_phase(0);
            return false;
        }
        default:
            o.flags |= kOrderDone;
            return true;
    }
}

// 0x4C5810 for the Ambush exec: the car decision (ai_Person_BeginTravel 0x4BFE00 -
// DrivingSystem::maybe_start_journey, as the GoTo and the business legs call it), else the
// route. 0 = a ride or fetch is in hand, 1 = the walk started, 2 = the route was refused.
int OrderSystem::ambush_trip(Slot& s, std::uint16_t tc, std::uint16_t tr, MovementSystem& movement,
                             EntityStore& entities) {
    if (world_.driving) {
        if (world_.driving->riding(s.entity_index) &&
            !world_.driving->cancel_stale_fetch(s.entity_index, tc, tr, entities, movement))
            return 0;
        if (world_.driving->maybe_start_journey(entities, s.entity_index, tc, tr, movement))
            return 0;
    }
    movement.ensure_agent(s.entity_index);
    if (!movement.order_goto(s.entity_index, tc, tr)) return 2;
    if (const Order* order = s.q.current())
        movement.set_dest_sub(s.entity_index, order->dest_sub_x, order->dest_sub_y);
    return 1;
}

// Business sabotage (Raid 0x15 / SmashUp 0x1B): walk to the business, apply
// the damage model on arrival:
//  - raid: LOOT ROLL off the weekly-profit word (the retail vt+0x110
//    0x626620: profit·skill/126 + profit/2, skill = the raider's business
//    byte +0xAF), close 4 weeks, crime(21). (QA round 4): the old
//    reduction emptied the cell's whole ACCUMULATED till — city-run tills
//    grow unbounded (0x626DC0 has no civilian drain), so one raid on an
//    old rich business banked a five-figure single-week treasury spike
//    through the remit lane (round-3 soak: g3's $83.5k legal-lane week).
//    Retail never touches the till in the raid path; the recode debits it
//    up to the loot (conserving-money reading, like the depot lanes).
//  - smash-up: half the till destroyed (area damage T:0x407D6A), close 2
//    weeks, crime(27).
// Bomb (0x19) and Torch (0x1C) run their own phase machines — the damage
// arrives through the FireSystem projectile fuse + cell violence event.
bool OrderSystem::execute_sabotage(Slot& s, Entity& e, Order& o,
                                   MovementSystem& movement,
                                   EntityStore& entities, IRng& rng) {
    if (!world_.grid) return true;
    Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
    Cell* c = c0;
    if (c0 && (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF))
        c = world_.grid->at_mutable(c0->master_col, c0->master_row);
    // ORDER-05 (1.6): neither exec asks what the building is before the walk. The smash strikes any
    // building (0x4D3290 ph2 / ph3 have no type test: City Hall is lit on its map and is smashed);
    // the raid takes only from a type 3 / 9 cell (0x4D2250 case 3) and else ends when he is there.
    const bool built = c && c->type >= 1 && c->type <= 10;
    if (!c0 || !c || !(c->is_business() || built)) {
        // The class-breach arm reports (the target stopped being
        // a building mid-walk — demolition/churn; retail 0x4D2250 raid and
        // 0x4D3290 smash both carry the 0x40818E wire).
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }

    // The raid 0x4D2250 and the smash's walk-in arm 0x4D3290 (flags
    // bit2 set) approach by phase 0's 0x607530 point and 0x4C5810, phase 1's
    // 0x609F40 && 0x4DD1B0, the smash's also !0x403F44 (0x4C6A10, police at the site); the
    // smash's throw arm (bit2 clear) by 0x402333 = 0x60B5C0's street point and its own
    // phase 1 (Stop(0, 166) while watched; business_door_leg). A dest with no door keeps
    // the recode's travel leg (pavement anchor, within one).
    const int arm = o.kind == OrderKind::Raid ? kLegRaid
                    : (o.flags & kOrderAreaSmall) != 0 ? kLegWalkIn
                                                       : kLegThrow;
    if (o.phase() == 0) {
        const int leg = business_door_leg(s, e, o, movement, entities, rng, arm);
        if (leg == 0) return false;
        if (leg == -1) {   // the 4 / 5 bark, 0x40818E, done
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                                  std::abs(static_cast<int>(o.dest_row) - e.fine_row));
        if (leg == -2 && here > 1) {
            Entity fake;   // destination as a pseudo-target for the shared chase
            fake.fine_col = o.dest_col;
            fake.fine_row = o.dest_row;
            chase_target(s, e, fake, movement, 1);
            return false;
        }
    }

    // SmashUp's bit2-CLEAR arm (0x4D3290 ph1 @0x4D37FC
    // sub_405C5E(&site, 1, 1), then sub_40124E(0, 32) and the 0x5D7FA0 face
    // @0x4D3829): the Stop(32) pushed LAST runs first, then the Throw
    // goal flies an armed incendiary (kind 1) at the site; ph2 then books
    // the success arm below. The recode keeps its adjacency travel leg.
    const bool smash_throw = o.kind == OrderKind::SmashUpBusiness &&
                             (o.flags & kOrderAreaSmall) == 0;
    // The Stop(32) push is followed by the holder's vt+0x80 (0x4D3290 L318: one
    // rand(0x296) draw); the throw starts when the Stop ends (0x5E0670 pops it, vt+0x80 with the
    // throw on top); the strike block runs at the exec's NEXT update after the row's end (the
    // goal stack must be empty for 0x4D3290 to run, 0x4C3DD0).
    if (smash_throw) {
        if (o.phase() == 0) {
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            face_site(movement, e, o);
            s.wait_ticks = 32;
            s.hold_ticks = 0;
            (void)rng.next_u32();   // vt+0x80 with the Stop on top
            // Lane squads r6: 0x4D3290: the throw goal, the Stop(32), vt+0xC8,
            // vt+0x80, 0x407356, then vt+0x88(3, 2, 0xA, 1) (the walk-in arm has none).
            crime_broadcast(s.entity_index, 3);
            o.set_phase(5);
            return false;
        }
        if (o.phase() == 5) {
            if (waiting(s.wait_ticks)) return false;
            throw_start(s, e, o, movement, rng);
            o.set_phase(6);
            return false;
        }
        if (o.phase() == 6) {
            if (run_throw_goal(s, e, o, 1, true, movement)) o.set_phase(7);
            return false;
        }
    }

    switch (o.kind) {
        case OrderKind::Raid: {
            if (!c->is_business()) return true;   // ORDER-05: a warehouse: nothing taken, nobody told
            // Lane squads r6: 0x4D2250 case 3: on a struck cell (the dest, not its
            // master) of type 3 / 9 the raider's vt+0x88(3, 2, 0xA, 1) goes first, before the
            // loot and the occupier's books.
            if (c0->type == 3 || c0->type == 9) crime_broadcast(s.entity_index, 3);
            // Retail loot roll (0x626620 via the cell's vt+0x110): the
            // weekly profit (+0x56) scaled by the raider's Business byte
            // (+0xAF, @0x4D2561 `mov al, [esi+0AFh]`) — profit·skill/126 +
            // profit/2, 0 for a loss week. SKL1: the loot is banked
            // on the raider's +0x134 (@0x4D257F-@0x4D2590) and no till is read
            // or written (the old cap at / debit from biz_till was recode-only;
            // retail mints the haul). A no-trade kind-0x96 cell (+0x44 ==
            // 150) returns 0 at once and sets no window bit.
            if (c->biz_kind != 0x96) {
                const int profit = c->biz_profit > 0 ? c->biz_profit : 0;
                const std::int32_t loot =
                    profit * static_cast<int>(e.business) / 126 + profit / 2;
                e.till += loot;
                // 0x626620 sets the window bit (the week's tick
                // earns nothing, 0x627A20).
                c->order_flags |= 0x20;
            }
            // The exec drops the block's land value 16 (@0x4D2791). No
            // closure: 0x4D2250 calls no vt+0xBC timer.
            block_land_value_drop(*world_.grid, o.dest_col, o.dest_row, 16);
            // (0x4D2250 @0x4D26F9..0x4D2728): a tag-28 front's gang
            // books +12 through 0x40524A; a tag-30 host takes its own
            // vt+0x6C raw add +16 (0x5A2B10, no floor). A civilian keeper's
            // gang-less arm moves no gang book.
            if (world_.gangs) {
                const CellOccupier occ = cell_occupier(*c, entities);
                if (occ.cls == 28)
                    gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 12,
                                          "front raided");
                else if (occ.cls == 30)
                    gang_hostility_raw_add(*world_.gangs, occ.gang, e.gang, 16,
                                           "gang premises raided");
            }
            break;
        }
        case OrderKind::SmashUpBusiness: {
            // The occupier is read BEFORE the strike (0x4D3290 vt+0xA8
            // @ph3 precedes the vt+0xD0 call).
            const CellOccupier occ = cell_occupier(*c, entities);
            if (!smash_throw && world_.fire) {
                // The bit2-SET walk-in arm (0x4D3290 ph3): the
                // site cell's own violence event vt+0xD0(3, this) (@0x4D35C4
                // = 0x524820, fire kind 3) strikes it directly, THEN the
                // resting kind-1 incendiary is planted (@0x4D360D
                // sub_407194(1, &site, 0, this, 1)) — it strikes again when
                // its 166-tick fuse burns down.
                const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
                world_.fire->cell_violence_event(strike_context(world_),
                                                 o.dest_col, o.dest_row, 3,
                                                 me1, rng);
                world_.fire->spawn_projectile(1, o.dest_col, o.dest_row, me1,
                                              rng);
            }
            c->biz_till /= 2;
            // 0x4D3290 drops the block's land value 8 (both arms);
            // it calls no vt+0xBC closure timer.
            block_land_value_drop(*world_.grid, o.dest_col, o.dest_row, 8);
            // (0x4D3290 @0x4D3637 / ph2 twin): a gang-held occupier
            // (tag 28 front / tag 30 host) books +33 on its gang through
            // 0x40524A — any struck cell type (no 3/9 gate in this exec);
            // then the 0x4DE430 cascade at the FIXED magnitude 100
            // (@0x4D36A4 / @0x4D39EA — the old port fed the destroyed half
            // of the till in as the "damage value").
            if (world_.gangs && (occ.cls == 28 || occ.cls == 30))
                gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 33,
                                      "gang business smashed");
            FireSystem::violence_cascade(cascade_context(world_), e.gang, 100,
                                         cascade_victim_of(c, occ, entities, world_),
                                         (o.flags & kOrderAreaSmall) != 0);
            break;
        }
        default:
            break;
    }
    // The strike's hostility is the executor's direct book bump
    // above and nothing else — the old +16 echo into the
    // victim's +0x52C window was invented (retail never writes it).
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(o.kind), entities,
                                   s.entity_index, 0, c->fine_col, c->fine_row,
                                   world_.grid, rng);
    return true;
}

// The person Throw goal (type 8). The push 0x5659F0 stores the site Pos6 (+8), released = 0
// (+14), the projectile kind (+15) and armed (+16); the holder's vt+0x80 starts it (throw_start);
// the tick 0x6F22D0 case 8 then steps it (run_throw_goal)
//  start  vt+0x80 = 0x6F65C0 (a gang man's set == +0xC4 -> 0) -> 0x5D7110: one rand(0x296)
//         draw (L86), case 8: action 11, anim := Actions(set, 11) (81 on every stock
//         row: 8 facings x 13 frames), face the site (0x5D7A50 -> 0x5D7FA0), frame := 0;
//  step   frame += tickSpeed; not yet released: frame < 8 -> wait, else released := 1 and the
//         throw cue (+0xC5 += 1, @0x6F5BC1-@0x6F5BC5) and, when the site lies > 30 fine units
//         off on an axis, sub_407194(kind, &person+4, &site, person, armed) (0x721AC0's thrown
//         branch); then frame < the row's frame count -> wait; else frame := count - 1 and the
//         goal pops (0x4030D5; the empty stack's vt+0x80 draws nothing, 0x6F65C0);
//  the throw's one counter is +0xC5 (the byte the cue reads); the "+0x314" the first port wrote
//  was that index read as a dword array.
// The counter lives in s.hold_ticks (the pinned frame the stand writes cannot clobber) and is
// mirrored into e.frame. face_site reads the original order's +0x14 Pos6.
void OrderSystem::throw_start(Slot& s, Entity& e, const Order& o, MovementSystem& movement,
                              IRng& rng) {
    const int cls = person_class(e, static_cast<std::uint32_t>(s.entity_index) + 1,
                                 world_.gang_command);
    if (field_class(cls) && e.anim_set == e.weapon) e.anim_set = 0;   // 0x6F65C0
    (void)rng.next_u32();   // 0x5D7110 L86: rand(0x296)
    e.action = 11;
    e.anim_id = movement.actions() ? movement.actions()->anim_for(e.anim_set, 11)
                                   : static_cast<std::uint8_t>(81);
    face_site(movement, e, o);
    e.frame = 0;
    s.hold_ticks = 0;
    s.throw_on = true;   // 3.A row 8: the goal is on the stack from its push
    s.throw_gen = s.q.generation();
}

bool OrderSystem::run_throw_goal(Slot& s, Entity& e, const Order& o, int kind, bool armed,
                                 MovementSystem& movement) {
    e.action = 11;
    e.anim_id = movement.actions() ? movement.actions()->anim_for(e.anim_set, 11)
                                   : static_cast<std::uint8_t>(81);
    int facings = 8, frames = 13;
    shoot_row_shape(movement, e, facings, frames);
    const int before = s.hold_ticks;
    const int now = before + tick_scale_;
    s.hold_ticks = static_cast<std::uint16_t>(now);
    e.frame = static_cast<std::uint8_t>(std::min(now, 255));
    if (before < 8) {
        if (now < 8) return false;
        constexpr std::int8_t kSiteSub = 48;
        const int dx = 96 * (static_cast<int>(o.dest_col) - e.fine_col) - e.sub_x + kSiteSub;
        const int dy = 96 * (static_cast<int>(o.dest_row) - e.fine_row) - e.sub_y + kSiteSub;
        if ((std::abs(dx) > 30 || std::abs(dy) > 30) && world_.fire)
            world_.fire->spawn_thrown_projectile(
                kind, e.fine_col, e.fine_row, e.sub_x, e.sub_y, o.dest_col, o.dest_row,
                kSiteSub, kSiteSub, static_cast<std::uint32_t>(s.entity_index) + 1, armed);
        // @0x6F5BC5 bumps +0xC5 at the release; 0x6A89D0 action 0xB plays 48 for
        // the gang classes.
        if (e.raw_tag >= 28 && e.raw_tag <= 31)
            push_combat_cue(CombatSoundCue::kAnimThrow, e, s.entity_index, false);
    }
    if (now < frames) return false;
    e.frame = static_cast<std::uint8_t>(frames - 1);
    s.throw_on = false;   // the row has played out: the goal pops
    return true;
}
// . 0x4DFB70 (bomb) / 0x4E03F0 (torch): walk the struck cell's occupant chain (0x4053F8 /
// 0x407B5D: the persons standing exactly there, no master forwarding): classes 17..20 give +0x70
// (the bomb takes >> 2; police 18 / 20 are not recode entities), 28 / 29 / 31 of another gang
// give Stealth +0xB0 (a free man is code 15, which counts; class 30 is the default arm), the
// rest 0; the strike takes iff max <= skill, +0xB1 Explosives (bomb) / +0xAC Arson (torch). No
// cell (off the map) fails WITHOUT the tip-off. A fail runs 0x4C64C0: a keeper (or a
// stationed front) whose +0x20 toward the perp's gang is over 200 takes the crime and the mark.
bool OrderSystem::strike_gate(std::size_t perp_index, const Entity& perp, const Order& o, bool bomb,
                              EntityStore& entities, IRng& rng) {
    const CityGrid* grid = world_.grid;
    if (!grid || !grid->at(o.dest_col, o.dest_row)) return false;
    const int skill = perp.skills_aux[bomb ? 3 : 0];
    int worst = 0;
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.on_map()) continue;
        if (p.fine_col != o.dest_col || p.fine_row != o.dest_row) continue;
        int v = 0;
        if (p.raw_tag >= 17 && p.raw_tag <= 20) {
            v = bomb ? (p.police_stats[0] >> 2) : p.police_stats[0];
        } else if (field_class(person_class(p, static_cast<std::uint32_t>(i) + 1,
                                            world_.gang_command)) &&
                   p.gang != perp.gang) {
            v = p.stealth;
        }
        worst = std::max(worst, v);
    }
    if (worst <= skill) return true;
    // 0x4C64C0: the occupier's +0x20 toward the perp's gang > 200 files and marks.
    if (!world_.justice || perp.gang < 0 || perp.gang >= kMaxGangs) return false;
    Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row);
    if (!m) return false;
    const auto G = static_cast<std::size_t>(perp.gang);
    const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(perp.gang));
    const CellOccupier occ = cell_occupier(*m, entities);
    if (occ.cls == 15 && m->occ_crime[G] > 200) {
        if (world_.justice->file_tipped_crime(static_cast<int>(o.kind), entities, perp_index,
                                              0, m->fine_col, m->fine_row, world_.grid,
                                              rng) != 0)
            m->occ_tip_marks |= bit;
    } else if (occ.cls == 28 && m->runner_entity > 0 && m->runner_entity <= all.size()) {
        Entity& front = entities.all_mutable()[m->runner_entity - 1];
        if (front.attitude_crime[G] > 200 &&
            world_.justice->file_tipped_crime(static_cast<int>(o.kind), entities, perp_index,
                                              m->runner_entity, front.fine_col, front.fine_row,
                                              world_.grid, rng) != 0)
            front.tip_marks |= bit;
    }
    return false;
}

void OrderSystem::strike_fail(std::size_t perp_index, const Entity& perp, const Order& o,
                              EntityStore& entities) {
    Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row);
    const CellOccupier occ = m ? cell_occupier(*m, entities) : CellOccupier{};
    FireSystem::violence_cascade(cascade_context(world_), perp.gang, 50,
                                 cascade_victim_of(m, occ, entities, world_),
                                 (o.flags & kOrderAreaSmall) != 0);
    // 0x40818E: Msg_OrderFailed for a gang other than 15 whose order flags hold 0x20 / 0x80.
    if (perp.gang != 15 && (o.flags & (kOrderReport | kOrderCopy80)) != 0)
        push_feedback(static_cast<std::uint32_t>(perp_index), o.kind, kRefusalNone);
}

void OrderSystem::strike_file_crime(std::size_t perp_index, const Order& o, EntityStore& entities,
                                    IRng& rng) {
    const Cell* c = world_.grid ? world_.grid->at(o.dest_col, o.dest_row) : nullptr;
    if (!world_.justice || (c && c->type == 2)) return;   // vt+0x144 unless the cell type is 2
    std::uint32_t victim1 = 0;
    if (Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row)) {
        const CellOccupier occ = cell_occupier(*m, entities);
        if (occ.cls == 28) victim1 = m->runner_entity;
    }
    world_.justice->file_crime(static_cast<int>(o.kind), entities, perp_index, victim1,
                               o.dest_col, o.dest_row, world_.grid, rng);
}

// Bomb business (0x19, exec 0x4D2950) — TWO machines selected by flags bit2
// (the UI tri-state "small area": the old port had the arms
// swapped — the note):
//   bit2 SET (plant): walk in (vt+0x8C(col, row, 11, 3, 0)) -> the order+8
//     countdown (333 from creation, minus tickScale per call) -> plant the resting kind-3
//     projectile (@0x4D2C59 sub_407194(3, &site, 0, this, 1)) -> phase 4 -> done (round 11,
//     No leave leg, no Stop, the capture's shape).
//   bit2 CLEAR (throw): route out (sub_402333) -> ph1 Stop(32) + face
//     (0x5D7FA0 @0x4D2F40) -> ph2 push the Throw goal (@0x4D3086
//     sub_405C5E(&site, 3, 1)): a FLYING bomb that detonates on impact.
// The planted fuse lives on the projectile; the blast damage arrives via
// FireSystem::cell_violence_event when it burns down / lands.
// The bomb stock is the TEAM's. 0x4D2950 never tests a stock (the
// booking 0x4917D0 @0x491F8A is the only gate, against team +0x198); it spends one stick at
// the plant (@0x4D2CC8-@0x4D2CEC, in the 0x408C1A success arm) and after the throw
// (@0x4D31FE-@0x4D321F, hit or miss): v = [[this+0xC0]+0x198] (the crew head's
// dynamite, Entity::lt_armory[5], the count cmd27 give moves into and the booking reads);
// if (v > 0 || [[this+0x74]+0x340] > 0) [..+0x198] = v - 1. The gang's +0x340 word
// (kOrderBombSlot) is only that fallback's test and is never decremented here, so a head
// with none spends into -1 while the gang's pool holds any (retail's own arithmetic). The
// recode used to refuse here (-6, "need dynamite") and spend the gang word: a team given
// dynamite (pool -> head) walked out and refused (the 2026-11-30 playtest report).
bool OrderSystem::execute_bomb(Slot& s, Entity& e, Order& o,
                               MovementSystem& movement, EntityStore& entities,
                               IRng& rng) {
    if (!world_.grid || o.dest_col == 0xFFFF) return true;
    const auto my_index1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    const bool plant_mode = (o.flags & kOrderAreaSmall) != 0;

    const auto consume_bomb = [&]() {
        auto& all = entities.all_mutable();
        // 0x4D2950 read [[this+0xC0]+0x198] as stored, with no
        // life test: +0xC0 is the team record, the class-31 lieutenant (himself for a
        // lieutenant, whose own +0xC0 the recode keeps 0; his crew_leader_index1 for a man),
        // and a dead lieutenant's record stays a team record until the rollover
        // So his men spend his +0x198. No team (a pool man or the command:
        // retail would dereference a null +0xC0, unreachable there) spends nothing.
        std::uint32_t h1 = person_class(e, my_index1, world_.gang_command) == 31
                               ? my_index1
                               : e.crew_leader_index1;
        // CHOICE (kept from BM1): a raw-28 head with no class-31 record above him (a section-6..9
        // crew head, bm1_head) is his own team, as crew_head_of names him; retail's +0xC0 for
        // such a man is not read.
        if (h1 == 0) h1 = crew_head_of(all, my_index1);
        if (h1 == 0 || h1 > all.size()) return;
        std::int32_t& team_bombs = all[h1 - 1].lt_armory[5];   // +0x198
        std::int32_t pool = 0;                                  // gang +0x340
        const std::size_t slot =
            static_cast<std::size_t>(e.gang) * kOrderArmorySlots + kOrderBombSlot;
        if (world_.armories && e.gang >= 0 && slot < world_.armories->size())
            pool = (*world_.armories)[slot];
        if (team_bombs > 0 || pool > 0) team_bombs = team_bombs - 1;
    };
    // The success arm as the bomb leaves the hand (0x4D2950 @0x4D2C62..
    // 0x4D2CF6 throw / @0x4D30FB..0x4D31F9 plant): the direct +100 on a
    // gang-held occupier of a type-3/9 struck cell, THEN the 0x4DE430
    // cascade with the fixed magnitude 400 (the miss arm's 50 is strike_fail, after the
    // 0x4DFB70 gate).
    const auto bomb_success_attitudes = [&]() {
        Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row);
        const CellOccupier occ = m ? cell_occupier(*m, entities) : CellOccupier{};
        if (world_.gangs && (occ.cls == 28 || occ.cls == 30))
            gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 100,
                                  "gang business bombed");
        FireSystem::violence_cascade(cascade_context(world_), e.gang, 400,
                                     cascade_victim_of(m, occ, entities, world_),
                                     (o.flags & kOrderAreaSmall) != 0);
    };
    const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                              std::abs(static_cast<int>(o.dest_row) - e.fine_row));

    switch (o.phase()) {
        case 0: {
            // Fresh machine: clear stale slot scratch. only on the
            // approach's first update (no point converted yet, no walk in hand). The throw
            // arm's phase 1 holds Stop(0, 166) on this word while an officer watches him
            // (0x4D2950: 0x403F44(this + 2), the 2 / 3 bark, 0x40124E(0, 166); the
            // phase runs again only once vt+0xD0 finds the goal stack empty, so the Stop is
            // counted down first). Clearing it every update re-tested the watch each update.
            if (o.door_col == 0xFFFF && !s.leg_active) s.wait_ticks = 0;
            s.scan_count = 0;
            // No stock test here (0x4D2950 plant / throw
            // route out with none; the booking's -6 is the only refusal).
            if (!plant_mode) {
                // The throw arm (flags bit2 clear, 0x4D2950)
                // walks to 0x402333 = 0x60B5C0's street point across the building's edge
                // (0x4C5810), and its phase 1 holds on Stop(0, 166) while an officer watches
                // him (0x403F44(this + 1); business_door_leg). A dest with no such point keeps
                // the recode's stand-off route.
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegThrow);
                if (leg == 0) return false;
                if (leg == -2 && here > 3) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    chase_target(s, e, fake, movement, 2);
                    return false;
                }
                // ph1 (outside): Stop(32) + face the site, then ph2 (vt+0x80 with the Stop on
                // top: one rand(0x296), 0x4D2950).
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                face_site(movement, e, o);
                s.wait_ticks = 32;
                // Lane squads r6: 0x4D2950: Stop(0, 32), 0x407356, vt+0x88(15, 2, 0xA,
                // 1), then vt+0x80.
                crime_broadcast(s.entity_index, 15);
                (void)rng.next_u32();
                o.set_phase(2);
            } else {
                // The walk-in arm (flags bit2, 0x4D2950)
                // approaches by 0x607530's point and 0x4C5810, then 0x609F40 && 0x4DD1B0 &&
                // !0x403F44 (0x4C6A10, police at the site; business_door_leg). A dest with no
                // door keeps the recode's leg (the site's door cell, as the chase
                // reads it).
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
                if (leg == 0) return false;
                if (leg == -1) {   // the 4 / 5 bark, 0x40818E, done
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
                if (leg == -2 && here > 1) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    if (!chase_target(s, e, fake, movement, 1)) return false;
                }
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                // (lane gaps1to1 r4): 0x40573B(1) = 0x4C56E0 (L113) walks
                // him onto the premises (was a set-down on the cell); ph3 waits for the walk.
                walk_in_4C56E0(s, o, movement, rng);
                o.set_phase(3);
            }
            return false;
        }
        case 2: {
            if (!plant_mode) {
                // ph2: the 0x4DFB70 gate (L249), the Throw goal push (armed on a pass, the
                // unarmed dud 0x5659F0(pos, 3, 0) on a fail), the stock decrement
                // (both arms); the goal then flies the bomb (ph5 / ph6).
                if (waiting(s.wait_ticks)) return false;
                const bool hit = strike_gate(s.entity_index, e, o, true, entities, rng);
                consume_bomb();
                if (hit) {
                    bomb_success_attitudes();
                    strike_file_crime(s.entity_index, o, entities, rng);
                } else {
                    strike_fail(s.entity_index, e, o, entities);
                }
                throw_start(s, e, o, movement, rng);   // the push's vt+0x80 (0x4D2950)
                o.set_phase(hit ? 5 : 6);
                return false;
            }
            // Plant machine ph2: retail case 2 sets phase 3 (flags & 0x8FFF | 0xC00) and calls the
            // entry 0x665A90 (not run here: the walk-in is 0x4C56E0's, ph0). GAP-PLANT-LEAVE-
            // 4D2950 (round 11): the leave-building leg and the Stop(166) safety wait this arm
            // used to hold are retired - retail's plant arm has neither (capture 2026-12-17).
            o.set_phase(3);
            return false;
        }
        case 5: {
            // The Throw goal (kind 3, armed): the order's done arm runs at the exec's next update
            // after the row's end (crime 25 below).
            if (!run_throw_goal(s, e, o, 3, true, movement)) return false;
            s.wait_ticks = 0;
            o.set_phase(4);
            return false;
        }
        case 6: {
            // The unarmed throw (a fail): the goal plays out, nothing flies armed.
            if (!run_throw_goal(s, e, o, 3, false, movement)) return false;
            s.wait_ticks = 0;
            o.set_phase(4);
            return false;
        }
        case 3: {
            // Plant machine ph3 (0x4D2950 switchD case 3). (round 11, capture
            // 2026-12-17 run B): while the order's +8 word is above 0 it goes down by the tickScale
            // byte (city+0x16D8) and the call returns (333 from creation, hand_timer, 34 calls at
            // 10); only then the plant (@0x4D2C59 0x407194(3, dest, 0, this, 1)), phase 4. No Stop,
            // no leave leg: case 4 sets the done bit, the order is freed on the next call and the
            // planter takes his next order at once.
            if (movement.goto_active(s.entity_index))
                return false;   // The walk-in in hand
            if (o.timer > 0) {
                o.timer = static_cast<std::int16_t>(o.timer - tick_scale_);
                return false;
            }
            // 0x4D2950 L158: a failed gate plants nothing, spends no stick
            // (PrivFail, Msg_OrderFailed, the done bit, 0x4DE430(50)).
            if (!strike_gate(s.entity_index, e, o, true, entities, rng)) {
                strike_fail(s.entity_index, e, o, entities);
                return true;
            }
            consume_bomb();
            if (world_.fire)
                world_.fire->spawn_projectile(3, o.dest_col, o.dest_row, my_index1, rng);
            bomb_success_attitudes();
            strike_file_crime(s.entity_index, o, entities, rng);
            // Lane squads r6: 0x4D2950: the plant, the +100, the crime (vt+0x144),
            // then vt+0x88(15, 2, 0xA, 1) (before the stick and the 400 cascade, which the
            // recode books in bomb_success_attitudes above).
            crime_broadcast(s.entity_index, 15);
            o.set_phase(4);   // flags & 0x93FF | 0x1000
            return false;
        }
        case 4: {
            // The crime (25) is filed at the gate's pass (strike_file_crime), not here.
            // Plant arm case 4: the done bit (retail `flags |= 1`); the throw arm's ph4 likewise.
            return true;
        }
        default:
            return true;
    }
}

// Torch business (0x1C, exec 0x4D3AB0) and crime(28) — two machines on
// flags bit2 like the bomb: bit2 SET enters and PLANTS the molotov
// (kind 0, fuse 166, then fire kind 2 — power 10), bit2 CLEAR stands off,
// Stop(32) + face (0x5D7FA0 @0x4D40E1), then pushes the Throw goal
// (@0x4D4229 sub_405C5E(&site, 0, 1)) — a flying molotov. The Arson skill
// gate (0x4E03F0 / 0x405290, Entity::skills_aux[0] = +0xAC) is strike_gate; a
// fail throws the unarmed molotov (@0x4D4367) or plants nothing.
bool OrderSystem::execute_torch(Slot& s, Entity& e, Order& o,
                                MovementSystem& movement, EntityStore& entities,
                                IRng& rng) {
    if (!world_.grid || o.dest_col == 0xFFFF) return true;
    const auto my_index1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    const bool plant_mode = (o.flags & kOrderAreaSmall) != 0;
    const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                              std::abs(static_cast<int>(o.dest_row) - e.fine_row));
    // The success arm (0x4D3AB0 @0x4D3E34..0x4D3EE7 / ph2 twin): the +66
    // on a gang-held occupier of a type-3/9 struck cell, then the
    // 0x4DE430 cascade at magnitude 200 (the fail arm's 50 is strike_fail, after the
    // 0x4E03F0 gate).
    const auto torch_success_attitudes = [&]() {
        block_land_value_drop(*world_.grid, o.dest_col, o.dest_row, 16);   // @0x4D3ECD
        Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row);
        const CellOccupier occ = m ? cell_occupier(*m, entities) : CellOccupier{};
        if (world_.gangs && (occ.cls == 28 || occ.cls == 30))
            gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 66,
                                  "gang business torched");
        FireSystem::violence_cascade(cascade_context(world_), e.gang, 200,
                                     cascade_victim_of(m, occ, entities, world_),
                                     (o.flags & kOrderAreaSmall) != 0);
    };
    switch (o.phase()) {
        case 0: {
            if (!plant_mode) {
                // Throw arm: the route to 0x402333 = 0x60B5C0's street point across the
                // building's edge (0x4D3AB0), its phase 1
                // holding on Stop(0, 166) while an officer watches him (0x403F44(this + 1),),
                // then Stop(32) + face the site (ph1) before the Throw push (ph4).
                // A dest with no such point keeps the recode's stand-off route.
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegThrow);
                if (leg == 0) return false;
                if (leg == -2 && here > 3) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    chase_target(s, e, fake, movement, 2);
                    return false;
                }
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                face_site(movement, e, o);
                s.wait_ticks = 32;
                s.scan_count = 0;
                // Lane squads r6: 0x4D3AB0: Stop(0, 32), 0x407356, vt+0x88(10, 2, 0xA,
                // 1), then vt+0x80.
                crime_broadcast(s.entity_index, 10);
                (void)rng.next_u32();   // vt+0x80 with the Stop on top (0x4D3AB0 L390)
                o.set_phase(4);
                return false;
            }
            // The plant arm (flags bit2, 0x4D3AB0)
            // approaches by 0x607530's point and 0x4C5810, then 0x609F40 && 0x4DD1B0 &&
            // !0x403F44 (0x4C6A10, police at the site; business_door_leg). A dest with no door
            // keeps the recode's leg.
            {
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
                if (leg == 0) return false;
                if (leg == -1) {   // the 4 / 5 bark, 0x40818E, done
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
                if (leg == -2 && here > 1) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    chase_target(s, e, fake, movement, 1);
                    return false;
                }
            }
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.wait_ticks = 0;
            s.scan_count = 0;
            e.fine_col = o.dest_col;
            e.fine_row = o.dest_row;
            o.set_phase(3);
            return false;
        }
        case 4: {
            // Throw arm ph2: the Throw goal push + the success arm, then the
            // goal flies the molotov; the order completes at the release.
            if (waiting(s.wait_ticks)) return false;
            if (s.scan_count == 0) {
                // The 0x4E03F0 gate (L280): a fail throws the unarmed molotov
                // (0x5659F0(pos, 0, 0)) and books the 50 cascade.
                const bool hit = strike_gate(s.entity_index, e, o, false, entities, rng);
                if (hit) {
                    torch_success_attitudes();
                    strike_file_crime(s.entity_index, o, entities, rng);
                } else {
                    strike_fail(s.entity_index, e, o, entities);
                }
                throw_start(s, e, o, movement, rng);   // the push's vt+0x80 (0x4D3AB0)
                s.scan_count = hit ? 1 : 3;
                return false;
            }
            if (s.scan_count == 3) {   // the unarmed throw
                if (run_throw_goal(s, e, o, 0, false, movement)) s.scan_count = 2;
                return false;
            }
            // The done arm is the exec's update after the throw's pop (scan_count 2).
            if (s.scan_count == 1) {
                if (run_throw_goal(s, e, o, 0, true, movement)) s.scan_count = 2;
                return false;
            }
            s.scan_count = 0;
            return true;   // The crime (28) was filed at the gate's pass
        }
        case 3: {
            // Plant the fire + a short set-up pause. The retail
            // plant is KIND 0, the molotov (0x4D3AB0 @0x4D3E09 `push 0` ->
            // sub_407194(0, &site, 0, this, 1); detonation = fire kind 2,
            // power 10) — the incendiary kind 1 belongs to SmashUp.
            if (s.scan_count == 0) {
                // 0x4D3AB0 L177: a failed gate plants nothing (bark, Msg,
                // the done bit, 0x4DE430(50)).
                if (!strike_gate(s.entity_index, e, o, false, entities, rng)) {
                    strike_fail(s.entity_index, e, o, entities);
                    return true;
                }
                if (world_.fire)
                    world_.fire->spawn_projectile(0, o.dest_col, o.dest_row,
                                                  my_index1, rng);
                torch_success_attitudes();
                strike_file_crime(s.entity_index, o, entities, rng);
                // Lane squads r6: 0x4D3AB0: the plant, the +66, the crime, the land
                // value, then vt+0x88(10, 2, 0xA, 1) (before the 200 cascade, which the recode
                // books in torch_success_attitudes above).
                crime_broadcast(s.entity_index, 10);
                s.wait_ticks = 32;
                s.scan_count = 1;
                return false;
            }
            if (waiting(s.wait_ticks)) return false;
            s.scan_count = 0;
            o.set_phase(2);
            return false;
        }
        case 2: {
            // Leave the building, then complete (the crime 28 was filed at the gate's pass).
            if (movement.walkable(e.fine_col, e.fine_row) &&
                std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                         std::abs(static_cast<int>(o.dest_row) - e.fine_row)) >= 2)
                return true;
            if (!s.leg_active || movement.goto_done(s.entity_index)) {
                bool moved = false;
                for (int radius = 2; radius <= 3 && !moved; ++radius)
                    for (int dy = -radius; dy <= radius && !moved; ++dy)
                        for (int dx = -radius; dx <= radius && !moved; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius)
                                continue;
                            const int tc = o.dest_col + dx, tr = o.dest_row + dy;
                            if (!movement.walkable(tc, tr)) continue;
                            movement.ensure_agent(s.entity_index);
                            if (movement.order_goto(s.entity_index, tc, tr)) {
                                s.leg_active = true;
                                moved = true;
                            }
                        }
                if (!moved) return true;
            }
            return false;
        }
        default:
            return true;
    }
}

std::int64_t police_chief_price(const PoliceChief& chief, int g,
                                const data::GameConstants* constants) {
    // 0x579820: dword_9028B4 + dword_902904 * res / 255 (Constants 118 / 119,
    // loader 0x72AED0's v118 / v119; 10,000 and 10,000 in the shipped file).
    return data::constant_or(constants, 118, 10000) +
           static_cast<std::int64_t>(data::constant_or(constants, 119, 10000)) * chief.res(g) / 255;
}

// / S16: the kind-41 order Bribe 36 puts on an AI
// lawyer's list for the police chief, run by 0x75F940 (0x75E0E0 case 41).
// Phase 0 walks him to the chief's post (Scene1's (96,52)); phase 1 is the
// answer: accepted iff res(g) <= the lawyer's +0x80 + 48. Accepted, the class-33
// arm takes A[g] = 80 * A / 100 and B[g] = min(255, 110 * B / 100); the price is
// then re-read at the new res, wealth +0x514 pays it into the bribe lane +0x500,
// and vt+0x34 sets the bribed bit. Refused, A[g] += 16 (clamped).
// The executor is 0x75F940 whole. Phase 0 copies the target's +0x3E / +0x3F
// (the booking's dest) and runs the travel 0x75EC00: the car when the trip is long
// (DrivingSystem::vehicle_wanted), else the walk; phase 1 answers when the goal stack is empty,
// arrived or not (no distance test, no teleport, no failure for a missing route); an accepted
// answer holds phase 2 for CrimeTime[41] (12,000 stock: the rest of the week; the AI's
// auto-issued order goes with the weekly recall); a refusal or a silent end is the done bit.
// (lane police2): the car is his own slot +0xEC (0x75ED20,
// DrivingSystem::maybe_start_own_car_journey), not the team pick within the fetch radius.
//
// (lane LAW2): the same order is the player's Bribe Officials (World::bribe_official
// books it) and every kind-41 order runs through here when the World's answer hook is
// set (OrderWorldContext::official_bribe = World::official_bribe_answer, the class switch
// of 0x75F940 phase 1). Phase 0's switch on the target's class (@0x75F989-@0x75F9A1): 0x11,
// 0x12, 0x15, 0x16, 0x20, 0x21 head for his home cell; any other (0x22, the F.B.I. head)
// ends the order with nothing done or said. The order's +0xC low byte is the class
// (Order::bkind; 0 = the AI's planted chief order). An order with no destination (a
// generated city carries no mayor / chief post) is answered where the lawyer stands
// (never in a world with the posts).
bool OrderSystem::execute_chief_bribe(Slot& s, Entity& e, Order& o,
                                      MovementSystem& movement, EntityStore& entities, IRng& rng) {
    const auto idx = static_cast<std::uint32_t>(s.entity_index);
    // ONE kind-41 path (0x75F940). The order's class (Order::bkind = the target's
    // class byte +0x0A) selects the arm, and a class outside {0x11, 0x12, 0x15, 0x16, 0x20,
    // 0x21} (a classless order, bkind 0, included) ends done with nothing paid and nothing
    // said (`or ebx, 1` @0x75F9A8). The answer hook is always installed by the World.
    {
        const int cls = o.bkind;
        const bool known = cls == 0x11 || cls == 0x12 || cls == 0x15 || cls == 0x16 ||
                           cls == 0x20 || cls == 0x21;
        if (!world_.official_bribe || e.gang < 0 || e.gang >= kMaxGangs || !known) return true;
    }
    // Phase 0 always heads for the target's +0x3E / +0x3F, zero included (the booking
    // wrote it); only a world with no post at all (a fixture: dest 0xFFFF) answers where he stands.
    if (o.phase() == 0) {
        // 0x75F940 phase 0 (@0x75F9B9-@0x75F9F4): the dest is his home, the phase becomes 1 and the
        // travel 0x75EC00 starts: his own car (+0xEC, 0x75ED20) when he has one and the trip is
        // long (DrivingSystem::vehicle_wanted's test), else the walk 0x568870.
        o.set_phase(1);
        s.leg_active = false;
        if (o.dest_col != 0xFFFF) {
            if (world_.driving &&
                world_.driving->maybe_start_own_car_journey(entities, s.entity_index, o.dest_col,
                                                            o.dest_row, movement))
                return false;
            movement.ensure_agent(s.entity_index);
            if (movement.order_goto(s.entity_index, o.dest_col, o.dest_row)) {
                s.leg_active = true;
                if (rng.imported_play() && movement.has_router()) {
                    push_door_walk(s, movement, rng);
                    (void)rng.next_u32();   // 0x75ECD4 vt+0x80
                }
                return false;
            }
            // No route: the goal stack is empty at once and phase 1 runs.
        }
    }
    if (o.phase() == 1) {
        // The exec runs only with an empty goal stack: the walk or the drive having ended is
        // the arrival (retail tests no distance), reached or not.
        if (s.leg_active) {
            if (!movement.goto_done(s.entity_index)) return false;
            s.leg_active = false;
        }
        if (world_.driving && world_.driving->riding(s.entity_index)) return false;
        const int outcome = world_.official_bribe(s.entity_index, o);
        if (outcome == OrderWorldContext::kBribeRefused)
            push_feedback(idx, o.kind, kRefusalNone);
        if (outcome != OrderWorldContext::kBribeAccepted) return true;   // the done bit
        // Accepted: phase 2 (`& 0xFFFF83FF | 0x800`), the order's +8 = CrimeTime[41] still to run.
        o.set_phase(2);
        s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::BribeOfficial, week_time()));
        return false;
    }
    // Phase 2: +8 > 0 -> -= the speed byte, else the done bit. With CrimeTime[41]
    // the lawyer holds the order at the official's door for the rest of the week.
    return !waiting(s.wait_ticks);
}
// Bribe person (0x11, exec 0x4D0060 + roll 0x4DD6A0 — 15_dynamic P1):
//   ph0 route to the target (the original walks to their HOME tile; the
//   recode chases their current position — home tiles aren't modeled),
//   ph1 wait for presence, ph2->3 approach, ph3 the resolved roll: v14 =
//   the BRIBER's +0x80 byte + his +0xB2 intimidation;
//     the bribe FAILS iff v14 <= Resistance(TARGET, g) (0x5A4400 on the
//     pair, @0x4DD6E7/0x4DD6F4); a fail files crime(0x11) only when
//     the target's +0x20 channel toward g runs over 200 (0x5A4380
//     @0x4DD85F). On success the cost leaves the treasury into the
//     bribe-pot lane; classes 15/24/25/35 and a non-witness 16 take
//     hostility := low byte of h*80/100 (vt+0x68 = 0x5A2C50) and fear :=
//     f*110/100 (0x5A42E0 clamps); a witness 16 forgets (0x402DAB, below).
//     The briber's +0x80 is his Intelligence byte
//     (AO2 byte 10 / the 0x460640 roll / Hoods.xtx rec+0x01).
//     The vt+0x34 mark and the fail arm's +0x24 += 5 / tip list
//     (file_tipped_crime) are below; the witness forget is 0x4DD6A0's own.
bool OrderSystem::execute_bribe(Slot& s, Entity& e, Order& o,
                                MovementSystem& movement, EntityStore& entities,
                                IRng& rng) {
    if (o.target_place != Order::kTargetEntity)
        return execute_place_target(s, e, o, movement, entities, rng);
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (target_gone(target)) {
        // Target-invalid reports (retail 0x4D0060's default arm:
        // "re-acquire once ... else fail" — no money moved, no favour).
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }

    // The bribe roll (0x4DD6A0, thunk 0x408AE9): true = taken.
    const auto bribe_roll = [&]() -> bool {
        const int g = e.gang;
        const bool gang_ok = g >= 0 && g < kMaxGangs;
        const int v14 = e.intelligence + e.intimidation;   // +0x80 + +0xB2
        const bool receptive = v14 > person_resistance(*target, g);
        if (!receptive) {
            // S40: a filed crime marks the target for the gang (0x4DD6A0
            // @0x4DD8AF: 0x5A4780 on the target after the vt+0x144 filing).
            if (gang_ok &&
                target->attitude_crime[static_cast<std::size_t>(g)] > 200 &&
                world_.justice &&
                world_.justice->file_tipped_crime(static_cast<int>(o.kind),
                                                  entities, s.entity_index, ti1,
                                                  target->fine_col,
                                                  target->fine_row, world_.grid,
                                                  rng) != 0)
                target->tip_marks |=
                    static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return false;
        }
        // Success: spend cost (the live order's +32 = the record's +28; an order minted
        // without a price takes the TARGET's vt+0x64 valueScore toward the gang —
        // 0x5DD7C0 / 0x51B290 / 0x702F30; was the PEOPLE_CASE
        // quote at the neutral midpoint).
        // (lane ORD7): 0x4DD6A0 (@0x4DD6FC-@0x4DD71F) pays it
        // unconditionally, +0x514 -= it and +0x500 += it: no funds test, no -7 here
        // (the booking 0x4917D0 sums it against the cash instead).
        if (world_.gangs && e.gang >= 0 &&
            static_cast<std::size_t>(e.gang) < world_.gangs->size()) {
            const std::int64_t price =
                o.money > 0 ? o.money
                            : value_score_person(*target, ti1, e.gang, world_.justice,
                                                 world_.constants, &entities.all());
            GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
            gd.cash -= price;
            gd.ledger.purchases_paid += price;   // +0x500 bribe-pot lane
        }
        // 0x4DD6A0 L51 (@0x4DD72A) vt+0x34(target, g) = 0x5A3B50 after the payment,
        // ahead of the class switch: person +0x24 |= 0x10000 << g.
        if (gang_ok)
            target->bribed_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
        // The class switch (@0x4DD760): hostility 80% (vt+0x68) / fear
        // 110% (0x5A42E0), or a witness civilian forgets.
        bool witness = false;
        if (target->raw_tag == 16 && world_.justice)
            for (const CrimeEvent& c : world_.justice->crimes())
                if (std::find(c.witnesses.begin(), c.witnesses.end(), ti1) !=
                    c.witnesses.end()) {
                    witness = true;
                    break;
                }
        const std::uint8_t cls = target->raw_tag;
        if (gang_ok && (cls == 15 || cls == 24 || cls == 25 || cls == 35 ||
                        (cls == 16 && !witness))) {
            const auto G = static_cast<std::size_t>(g);
            target->attitude_hostility[G] = static_cast<std::uint8_t>(
                (80 * static_cast<int>(target->attitude_hostility[G]) / 100) & 0xFF);
            person_set_fear(*target, g,
                            110 * static_cast<int>(target->attitude_fear[G]) / 100);
        }
        // (lane gaps1to1): case 0x10 with +0x64 bit 0x10000
        // (@0x4DD7A8-@0x4DD7F4): the first police-docket crime listing him as a witness
        // (city+0x29C, 0x407329 = 0x579470), else the first F.B.I.-docket one (city+0x2A0,
        // 0x403C24 = 0x4F8620); when that crime has a suspect of our faction (0x405FE7 =
        // 0x724D50) he is struck off it alone (0x402DAB = 0x723BB0: value -= value / 5, his
        // witness mark cleared); else nothing. Either way no attitude change, result 1. (Was:
        // struck off every crime whose lead-suspect byte was ours, no value cut.)
        if (witness && world_.justice && gang_ok) {
            auto& crimes = world_.justice->crimes_mutable();
            CrimeEvent* hit = nullptr;
            for (std::uint8_t docket = 0; docket < 2 && !hit; ++docket)
                for (CrimeEvent& c : crimes)
                    if (c.owner == docket &&
                        std::find(c.witnesses.begin(), c.witnesses.end(), ti1) !=
                            c.witnesses.end()) {
                        hit = &c;
                        break;
                    }
            if (hit && crime_has_suspect_of(*hit, g, entities.all()))
                strike_witness_723BB0(*hit, ti1, &entities.all_mutable());
        }
        return true;
    };
    // Stage 2: a class-16 target (0x4D0060 case 0x10, phases 0 / 1).
    if (target->raw_tag == 16) {
        const auto roll = [&]() -> bool {
            const bool taken = bribe_roll();
            // @0x4D06E8-@0x4D0767: a refusal's 13 / 65 sound and Msg_OrderFailed (0x40818E) for
            // a reported order; @0x4D0669: a taking's 49..51.
            if (!taken && e.gang >= 0 && telegram_order_reportable(o))
                telegram_event(TelegramKind::OrderFailed,
                               static_cast<std::uint32_t>(s.entity_index) + 1,
                               static_cast<std::uint8_t>(o.kind));
            return taken;
        };
        return street_record_arm(s, e, o, *target, ti1, true, movement, entities, rng, roll) != 0;
    }

    switch (o.phase()) {
        case 0:
        case 1:
        case 2: {
            // ph0 route / ph1 wait / ph2 approach — collapsed onto the
            // shared pursuit leg (arrival = interior position reached).
            // Round 13: 0x4D0060's walk arm (classes 0xF / 0x18 / 0x19 / 0x23) reads
            // vt+0xD0 at phase 0 (L110) before the walk (L131: vt+0xC8 copies it to the men)
            // and at phase 1 (L284) once it is spent.
            if (exec_gate_applies(e, o) && rest_gate(s) == 0) {
                if (!gate_ph0(s, e, o)) return false;
                gate_copy(s, e, o, target->fine_col, target->fine_row);
            }
            if (!chase_target(s, e, *target, movement, 1) || target->aboard) {
                if (o.phase() == 0) o.set_phase(1);
                return false;
            }
            if (exec_gate_applies(e, o) && (rest_gate(s) == 1 || rest_gate(s) == 2) &&
                !gate_ph1(s, e, o))
                return false;
            o.set_phase(3);
            return false;
        }
        case 3:
            bribe_roll();
            o.set_phase(4);
            return true;
        default:
            return true;   // ph4 = leave/complete
    }
}

// Stage 2 (lane fightgroup): the class-16 target arm of Bribe 0x4D0060 (phase 0
// @0x4D016B-@0x4D0416, phase 1 @0x4D05F9-@0x4D081D) and Intimidate 0x4D1200
// (phase 0 @0x4D1310-@0x4D15D9, phase 1 @0x4D1729-), one shape:
// - phase 0, past vt+0xD0 (0x4C5F70, the squad gathered; else the stand of LABEL_103 / _136):
//   the man's old +0x68's vt+4 (a muster's: 0x522570), a new 0x68 record (0x4025A9 = 0x5212C0,
//   mode 0) as his +0x68, listed on city +0x2A8, 0x5214F0 on the target's Pos (the snap's draws,
//   the serial), the target's 0x5DD870 (he runs to a spot off its ring and stands a Stop of 12000
//   under it), the man's walk to the record's Pos (vt+0x100 = 0x4DD3A0: his and each of his
//   squad's), phase 1. The man is not on the record's list: only the target is.
// - phase 1 (the walk over; vt+0xD0 again): the record done (+0x1C), the target gone or of any
//   state code (+0x24 & 0x38000000): the 74 / 75 bark (Bribe: and Msg_OrderFailed for a reported
//   order, 0x40818E) and the order ends (0x4C5D70). The target's top goal a Stop (goal type 12 on
//   his order's +0x54 stack, 0x563190): `roll` (the caller's 0x4DD6A0 / 0x4DE030 with its barks),
//   on success phase 4, and the done bit. Then, whatever came before, Stop(0, 166, the target) on
//   the man and each of his squad (0x402DB0 -> 0x565790): the next look follows it. The man's is
//   Slot::stop12 (round 9, goal 12).
// REDUCTIONS (named): the squad's walks and Stops are the recode's follow; the barks' ids and their
// CRT rand() are the presentation's (push_feedback).
// Returns 0 = go on (the executor returns false), 1 = the order ends (true).
int OrderSystem::street_record_arm(Slot& s, Entity& e, Order& o, Entity& target, std::uint32_t ti1,
                                   bool report_fail, MovementSystem& movement,
                                   EntityStore& entities, IRng& rng,
                                   const std::function<bool()>& roll) {
    const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1u;
    if (o.phase() == 0) {
        if (!squad_gathered(e)) return 0;
        if (e.marker1 != 0) movement.record_remove(e.marker1, me1);
        else if (world_.meetings) world_.meetings->leave_522570(me1, entities);
        const std::uint32_t r = movement.record_new(MovementSystem::kRecordOrder, target.fine_col,
                                                    target.fine_row, target.sub_x, target.sub_y,
                                                    rng);
        e.marker1 = r;
        movement.record_join_5DD870(entities.all_mutable(), ti1 - 1, r, me1, rng, week_time());
        const auto& ring = movement.records()[r - 1].ring;
        movement.ensure_agent(s.entity_index);
        s.leg_active = movement.order_goto(s.entity_index, ring.col, ring.row);
        if (s.leg_active) movement.set_dest_sub(s.entity_index, ring.sx, ring.sy);
        s.wait_ticks = 0;
        o.set_phase(1);
        return 0;
    }
    if (o.phase() != 1) return 1;
    if (s.leg_active && !movement.goto_done(s.entity_index)) return 0;
    s.leg_active = false;
    // Round 9: the Stop(0, 166, target) is goal 12 (0x5D2740 case 0xC: he faces the
    // target and draws at each animation loop); phase 1 runs again on the update after its pop.
    if (stop12_update(s, e, movement, rng)) return 0;
    if (!squad_gathered(e)) return 0;
    const bool state = !target.alive || target.falling || target.burning || target.custody;
    if (movement.record_done(e.marker1) || state) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);   // the 74 / 75 bark
        if (report_fail && e.gang >= 0 && telegram_order_reportable(o))
            telegram_event(TelegramKind::OrderFailed, me1, static_cast<std::uint8_t>(o.kind));
        return 1;
    }
    bool done = false;
    if (world_.civilians && world_.civilians->stop12_on_top(ti1 - 1)) {
        if (roll()) o.set_phase(4);
        done = true;
    }
    stop12_push(s, 166, ti1);   // 0x4D0060 L543 / 0x4D1200 L729: 0x402DB0(0, 166, order +0x1C)
    // Lane squads r13: then each +0x114 man's own (L552 / L739), in the list's order.
    squad_men_stop12(e, me1, 166, ti1, true, movement, entities);
    return done ? 1 : 0;
}

// Squealers (lane econ2): 0x4DFCB0 (thunk 0x408076) on a class-15 keeper. The strength v40 =
// 8 * the man's +0xAD (Fists) plus, over his +0x114 crew (when it holds two or more: one
// rand(0x272) pivot draw, then a partition and 0x407400 sorts on 0x4E01F0, Fists descending),
// the first three members' Fists << 2, << 1, << 0; then v40 >>= 3. A keeper's defence is the
// default 16. v40 <= 16: refused (the +0x20 > 200 filing and the 0x5A4780 mark, barks 70..73).
// Else the keeper arm (@0x4E0068): his home cell, types 1..10, with no racket or the man's own
// -> vt+0x6C(g, -32), 0x5A2BB0(g, +32), flags |= 0x10, vt+0xB4(command, 0), vt+0xA4(g, 0); a
// rival's racket -> flags |= 4 and, for the local command, vt+0xA4(g, 2). Then sound 3 and
// barks 45..47. 0x4DFCB0 relinks +0x114 in place: even
// a failed attempt changes the order seen by the next caller.
bool OrderSystem::assault_keeper_roll(Slot& s, Entity& e, const Order& o, Cell& keeper,
                                      EntityStore& entities, IRng& rng) {
    const int g = e.gang;
    if (g < 0 || g >= kMaxGangs) return false;
    const auto G = static_cast<std::size_t>(g);
    const auto& all = entities.all();
    std::vector<std::uint32_t> crew =
        crew_list(all, static_cast<std::uint32_t>(s.entity_index) + 1);
    if (crew.size() >= 2) {
        retail_list_sort(crew, [&](std::uint32_t pivot, std::uint32_t man) {
            // 0x4E01F0: Fists descending.
            return static_cast<int>(all[man - 1].skills_aux[1]) - all[pivot - 1].skills_aux[1];
        }, &rng);
        std::uint32_t seq = 0;
        for (const auto id : crew) entities.all_mutable()[id - 1].head_seq = ++seq;
    }
    int v40 = 8 * static_cast<int>(e.skills_aux[1]);
    for (std::size_t k = 0; k < crew.size() && k < 3; ++k)
        v40 += static_cast<int>(all[crew[k] - 1].skills_aux[1]) << (2 - static_cast<int>(k));
    v40 >>= 3;
    if (v40 <= 16) {
        if (keeper.occ_crime[G] > 200 && world_.justice &&
            world_.justice->file_tipped_crime(static_cast<int>(o.kind), entities, s.entity_index,
                                              0, keeper.fine_col, keeper.fine_row, world_.grid,
                                              rng) != 0)
            keeper.occ_tip_marks |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
        return false;
    }
    if (keeper.type >= 1 && keeper.type <= 10) {
        if (keeper.racket_gang < 0 || keeper.racket_gang == g) {
            const int h = static_cast<int>(keeper.occ_hostility[G]) - 32;
            const int f = static_cast<int>(keeper.occ_fear[G]) + 32;
            keeper.occ_hostility[G] = static_cast<std::uint8_t>(h < 0 ? 0 : h);
            keeper.occ_fear[G] = static_cast<std::uint8_t>(f > 255 ? 255 : f);
            keeper.order_flags |= 0x10;
            if (keeper.racket_gang < 0) install_racket(world_, keeper, g, "assaulted");
            set_gang_nibble(keeper, g, 0);
        } else {
            keeper.order_flags |= 4;
            if (gang_is_local(world_, g)) set_gang_nibble(keeper, g, 2);
        }
    }
    push_combat_cue(3, e, s.entity_index, /*bark=*/false);
    return true;
}

// The accountant's Audit (kind 0x24), exec 0x4C0780 (thunk 0x40425F, the
// class-26 executor 0x4BF5D0), read whole (04C/004C0780.txt). Retail's Audit is an errand, not a
// levy settle: nothing in it touches the treasury or the tax books.
// - The order's +8 word is CrimeTime[0x24] (game+0x16F8 + 32 * 0x24), written when the accountant
//   takes the order (0x4C0390 case 0x24, @0x4C053D: `*(a2 + 4) = dword_7C0024[1470 + 8 * kind]`).
// - ph0: the target +28 must be a person of class 31 or 28 (+10), else the fail bit.
//   The dest := his home cell +62 / +63 (subs 48, 0x40253B = 0x606340), converted to the gang's
//   door point when built (0x4080C6 / 0x402CFC = 0x607530) and walked (0x4022CA = 0x4BFE00: the
//   car past 1800 px, else the walk); the dest is restored; phase 1.
// - ph1: 0x4046A6 = 0x609F40(dest, gang) holds -> 0x4041E7 = 0x565120, the walk onto
//   the dest itself (run flag +12 & 0x10), phase 2; else the fail bit.
// - ph2: the dest cell's GetType (vt+0x20, a part answers with its master's) is 3, 9 or
//   2 -> phase 3, the accountant's +0xF4 (this[61]) := the target, and for the local gang
//   (+0x74 == game+0x210) sound 14 at him (0x401F32(x, y, 14, +0x28 & 1)); else the fail bit.
// - ph3: +8 > 0 -> -= the speed byte game+0x16D8; else the fail bit.
// - The fail bit: in phase 3 (the end of the wait) 0x40124E(1, 0) (a Stop goal) and
//   vt+128; in phases 0-2 0x40776B (the next order). Neither path reports (no 0x40818E).
// Named stand-ins: a target that lost his entity reads as null. (The walk-in is the 0x565120
// walk.)
bool OrderSystem::execute_audit(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                EntityStore& entities, IRng& rng) {
    std::uint32_t t1 = 0;
    Entity* target = (o.target_index1 == 0 && o.target_id == 0) ? nullptr
                                                                : find_target(o, entities, &t1);
    switch (o.phase()) {
        case 0:
        case 1: {
            if (o.phase() == 0 && o.door_col == 0xFFFF && !s.leg_active) {
                if (!target || target->kind != EntityKind::Person || !world_.grid ||
                    !world_.civilians)
                    return true;
                const int cls = person_class(*target, t1, world_.gang_command);
                if (cls != 31 && cls != 28) return true;   // the fail bit
                o.dest_col = target->home_col;              // +62 / +63
                o.dest_row = target->home_row;
                o.dest_sub_x = 48;
                o.dest_sub_y = 48;
                o.set_phase(1);
            }
            int leg = business_door_leg(s, e, o, movement, entities, rng, kLegSite);
            if (leg == 0) return false;
            if (leg == -2) {
                // No door point (an unbuilt dest, 0x4080C6 false): the walk goes to the dest
                // itself; the recode stands within 1 cell of it (execute_place_target's
                // stand-off), then the same phase-1 test.
                Entity fake;
                fake.fine_col = o.dest_col;
                fake.fine_row = o.dest_row;
                if (!chase_target(s, e, fake, movement, 1)) return false;
                const int gang = (e.gang >= 0 && e.gang < kMaxGangs) ? e.gang : 15;
                leg = world_.civilians->buy_site_gate(o.dest_col, o.dest_row, gang, movement, rng)
                          ? 1
                          : -1;
            }
            if (leg != 1) return true;   // L60: no site -> the fail bit (no report)
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            o.door_col = 0xFFFF;
            // (lane gaps1to1 r4), 0x4041E7 = 0x565120(his Pos6,
            // the dest +0x14, run, 1) walks him onto the dest itself (the built cell), then
            // vt+0x80 (0x5D7110: he holds the order, rand(0x296)); phase 2 runs once the goal
            // list is empty. (Was the recode's distance wait at 2 px an update.)
            movement.ensure_agent(s.entity_index);
            movement.walk_onto(s.entity_index, o.dest_col, o.dest_row, o.dest_sub_x, o.dest_sub_y);
            (void)rng.next_u32();   // vt+0x80 0x5D7110 L86: rand(0x296)
            o.set_phase(2);
            return false;
        }
        case 2: {
            if (movement.goto_active(s.entity_index)) return false;   // the walk in hand
            const Cell* c = world_.grid ? world_.grid->at(o.dest_col, o.dest_row) : nullptr;
            const Cell* tc = c && world_.civilians ? world_.civilians->type_cell(*c) : nullptr;
            if (!tc || (tc->type != 3 && tc->type != 9 && tc->type != 2)) return true;
            o.set_phase(3);
            e.audit_target1 = target ? t1 : 0;   // this[61] = order+0x1C (the target)
            push_employ_police_bark(s.entity_index, e, 14, 0);   // sound 14, local gang only
            // +8: CrimeTime[0x24] from the post 0x4C0390 (untouched until here).
            s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::Audit, 0));
            return false;
        }
        default:
            // ph3: +8 counts down by the speed; at <= 0 the order ends (Stop(1, 0), vt+128).
            return !waiting(s.wait_ticks);
    }
}

// (2) / (lane econ2): Bribe on a target the recode keeps off the
// entity store - a shop's tag-15 keeper (class 0x0F, the master cell's bytes) or a city+0x44
// newspaper org (class 0x23, World::newspaper_orgs_). 0x4D0060's class 0x0F / 0x18 / 0x19 / 0x23
// arms (004D0060.txt):
// - ph0: the target null -> the done bit (LABEL_125); else the dest := the target's
//   +0x3E / +0x3F (the keeper's shop, the org's own cell), converted to the gang's door point
//   (0x4080C6 / 0x402CFC = 0x607530) and walked (0x401389 = 0x4C5810), phase 1;
// - ph1: 0x4046A6 = 0x609F40 && 0x40764E = 0x4DD1B0 && !0x403F44 = 0x4C6A10 at the
//   dest. Fail: the 4 / 5 bark, Msg_OrderFailed, the done bit. Pass: the Wait arm (bit 0x100),
//   else 0x40573B(10) (the walk-in) and the enter goal vt+0x8C(dest, 11, 3, 0), phase 2;
//   business_door_leg's kLegWalkIn is this approach;
// - ph2: phase 3 and 0x402DFB = 0x665A90 (the entry);
// - ph3: the first call (+8 == CrimeTime[0x11]) rolls 0x408AE9 = 0x4DD6A0; a refusal
//   barks 13 / 65, says Msg_OrderFailed and sets the done bit; an acceptance barks 13 / 49..51;
//   then +8 counts down by the speed and ends the order at <= 0.
// 0x4DD6A0 on these classes (004DD6A0.txt): v14 = the briber's +0x80 + +0xB2; v14 <= the
// target's 0x5A4400(g) refuses (the crime filed when its +0x20 toward g is over 200, vt+0x144,
// then the 0x5A4780 tip mark); else the order's +0x20 price leaves +0x514 for +0x500, vt+0x34(g)
// (0x5A3B50, the bribed bit), hostility := the low byte of h * 80 / 100 (vt+0x68 = 0x5A2C50),
// fear := 0x5A42E0(f * 110 / 100) (clamped). An order with no price takes the target's vt+0x64
// (the keeper's OWNER pair, the org's 0x702F30 REPORTER pair), as the entity arm does.
// Squealers (lane econ2, the player report): Intimidate 0x4D1200, Assault 0x4D6060 and Kill
// 0x4D6E40 run the same class-0x0F machine on a keeper target (their first switch / class arm;
// the book lists the lit cell's occupier, 0x5AB500 0x407A13(vt+0xA8)). Their phase 3:
// - Intimidate (0x4D1200): the first call rolls 0x40195B = 0x4DE030 (resolve_
//   intimidation's keeper arm); refused -> barks 29..31 / 70..73, the done bit; accepted -> barks
//   29..31 / 52..55; then the CrimeTime[0x13] countdown ends it;
// - Assault (0x4D6060): 0x408076 = 0x4DFCB0 on the keeper (result unused), vt+0x144
//   files the crime, phase 4, 0x407D6A = 0x4DE430(100) on the keeper, the done bit;
// - Kill (0x4D6E40 class-15 arm): 0x408C2E = 0x4E0220 (barks 45..47, the keeper's vt+0x30 Die =
//   0x5A3A70 -> vt+8 0x5A3830 -> 0x525710's null arm, the crime, sound 6), then the crime again
//   (the same record) and 0x4DE430(200), the done bit.
// Named reductions: a keeper whose shop lost him (the cell's occupier not class 15) or an org
// off city+0x44 reads as a null target (retail keeps the pointer); the org's dest is the office
// when the patrol has
// no +0x3E / +0x3F cell for it.
bool OrderSystem::execute_place_target(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                       EntityStore& entities, IRng& rng) {
    const int g = e.gang;
    // The target, each call (the recode's stand-in for retail's live pointer).
    Cell* keeper = nullptr;
    NewspaperOrg* org = nullptr;
    int home_col = -1, home_row = -1;
    if (o.target_place == Order::kTargetKeeper) {
        if (world_.grid && o.dest_col != 0xFFFF) {
            Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
            Cell* m = c0;
            if (c0 && (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF))
                m = world_.grid->at_mutable(c0->master_col, c0->master_row);
            if (m && cell_occupier(*m, entities).cls == 15) {
                keeper = m;
                home_col = m->fine_col;
                home_row = m->fine_row;
            }
        }
    } else if (o.target_place == Order::kTargetOrg) {
        if (world_.newspaper_orgs && o.target_org < world_.newspaper_orgs->size() &&
            world_.newspaper_org_home &&
            world_.newspaper_org_home(o.target_org, home_col, home_row))
            org = &(*world_.newspaper_orgs)[o.target_org];
    }
    if (o.kind != OrderKind::BribePerson) org = nullptr;   // the org arm is Bribe's only here
    if ((!keeper && !org) || g < 0 || g >= kMaxGangs) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;   // LABEL_125: the done bit
    }
    switch (o.phase()) {
        case 0:
        case 1: {
            if (o.phase() == 0 && o.door_col == 0xFFFF && !s.leg_active) {
                o.dest_col = static_cast<std::uint16_t>(home_col);   // +0x3E / +0x3F
                o.dest_row = static_cast<std::uint16_t>(home_row);
                o.dest_sub_x = 48;
                o.dest_sub_y = 48;
                o.set_phase(1);
            }
            const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
            if (leg == 0) return false;
            if (leg == -1) {   // the 4 / 5 bark, Msg_OrderFailed (0x40818E), the done bit
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (leg == -2) {
                Entity fake;   // no door: the recode's stand within 1 cell of the dest
                fake.fine_col = o.dest_col;
                fake.fine_row = o.dest_row;
                if (!chase_target(s, e, fake, movement, 1)) return false;
            }
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            o.door_col = 0xFFFF;
            // 0x40573B(10), the walk-in: walk_in_4C56E0, then phase 2
            // once the goal list is empty.
            walk_in_4C56E0(s, o, movement, rng);
            s.scan_count = 0;
            o.set_phase(2);
            return false;
        }
        case 2: {
            if (movement.goto_active(s.entity_index)) return false;   // the walk-in in hand
            o.set_phase(3);   // L307: phase 3, then 0x665A90 (the entry)
            Entity pos;
            pos.fine_col = o.dest_col;
            pos.fine_row = o.dest_row;
            pos.sub_x = o.dest_sub_x;
            pos.sub_y = o.dest_sub_y;
            if (resolve_enter_building(s, e, o, pos, entities, rng)) return true;
            if (!e.alive) return true;
            s.scan_count = 0;
            [[fallthrough]];
        }
        case 3: {
            if (o.kind == OrderKind::AssaultPerson || o.kind == OrderKind::KillPerson) {
                if (!keeper) return true;
                const CellOccupier occ = cell_occupier(*keeper, entities);
                const FireSystem::CascadeVictim cv =
                    cascade_victim_of(keeper, occ, entities, world_);
                if (o.kind == OrderKind::AssaultPerson) {
                    assault_keeper_roll(s, e, o, *keeper, entities, rng);   // 0x4DFCB0
                } else if (world_.grid) {
                    // 0x4E0220: the keeper dies (0x5A3A70 -> 0x5A3830 -> 0x525710's null arm).
                    push_combat_cue(6, e, s.entity_index, /*bark=*/false);
                    vacate_cell(*world_.grid, *keeper);
                }
                if (world_.justice)   // vt+0x144: the order's crime on the keeper
                    world_.justice->file_crime(static_cast<int>(o.kind), entities, s.entity_index,
                                               0, keeper->fine_col, keeper->fine_row,
                                               world_.grid, rng);
                FireSystem::violence_cascade(cascade_context(world_), g,
                                             o.kind == OrderKind::AssaultPerson ? 100 : 200, cv,
                                             (o.flags & kOrderAreaSmall) != 0);
                return true;
            }
            if (o.kind == OrderKind::IntimidatePerson) {
                if (s.scan_count == 0) {
                    s.scan_count = 1;
                    s.wait_ticks =
                        static_cast<std::uint16_t>(crime_time(OrderKind::IntimidatePerson, 0));
                    if (!keeper ||
                        !resolve_intimidation(s, e, o, 15, 0, keeper, entities, rng)) {
                        push_feedback(s.entity_index, o.kind, kRefusalNone);
                        return true;   // refused: the done bit
                    }
                }
                return !waiting(s.wait_ticks);
            }
            if (s.scan_count == 0) {
                s.scan_count = 1;
                s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::BribePerson, 0));
                // 0x4DD6A0.
                const auto G = static_cast<std::size_t>(g);
                std::uint8_t& h = keeper ? keeper->occ_hostility[G] : org->hostility[G];
                std::uint8_t& f = keeper ? keeper->occ_fear[G] : org->fear[G];
                const int res = ((static_cast<int>(h) - static_cast<int>(f) + 256) >> 1) & 0xFF;
                const int v14 = e.intelligence + e.intimidation;   // +0x80 + +0xB2
                if (v14 <= res) {
                    const std::uint8_t crime = keeper ? keeper->occ_crime[G] : org->crime[G];
                    const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                    if (crime > 200 && world_.justice &&
                        world_.justice->file_tipped_crime(static_cast<int>(o.kind), entities,
                                                          s.entity_index, 0, o.dest_col,
                                                          o.dest_row, world_.grid, rng) != 0) {
                        if (keeper) keeper->occ_tip_marks |= bit;
                        else org->tip_marks |= bit;
                    }
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;   // the done bit
                }
                // the order's price, +0x514 -= it, +0x500 += it.
                if (world_.gangs && G < world_.gangs->size()) {
                    std::int64_t price = o.money;
                    if (price <= 0) {
                        if (keeper) {
                            price = value_score_keeper(*keeper, g, world_.constants);
                        } else {
                            price = static_cast<std::int64_t>(
                                        data::constant_or(world_.constants, 116, 2000)) +
                                    static_cast<std::int64_t>(
                                        data::constant_or(world_.constants, 117, 2000)) *
                                        res / 255;   // 0x702F30
                        }
                    }
                    GangDef& gd = (*world_.gangs)[G];
                    gd.cash -= price;
                    gd.ledger.purchases_paid += price;
                }
                const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                if (keeper) keeper->occ_bribed |= bit;   // vt+0x34 = 0x5A3B50 (L41)
                else org->bribed |= bit;
                // vt+0x68 (0x5A2C50, a byte store) and 0x5A42E0 (clamped).
                h = static_cast<std::uint8_t>((80 * static_cast<int>(h) / 100) & 0xFF);
                const int nf = 110 * static_cast<int>(f) / 100;
                f = static_cast<std::uint8_t>(nf > 255 ? 255 : nf);
            }
            return !waiting(s.wait_ticks);   // count down, then the done bit
        }
        default:
            return true;
    }
}

// (U15.7, X5.3): the lawyer's Employ Police
// order on page 0x1A's block area. Retail splits it in two:
// - the order tick 0x75FFF0, run when his goal stack is empty: ph0 sets the
//   dest to 0x760560 (below) and travels (0x75EC00); ph1 enlists the order's
//   +28 officer (0x75D3B0) and each man of his +152 list, then ph := 0.
//   Nothing sets the done bit: the lawyer roams the area until the order is
//   replaced (Crime.xtx row 38: the whole week).
// - the lawyer's own tick 0x75E0E0, while ph0 walks (a goal of type 2 on
//   top): the ring search 0x7607C0 / 0x760690 (employ_police_search) finds
//   an officer, whose consent vt+0x104 (the squad's 0x74A090) refuses when
//   u8 hostility[g] - u8 fear[g] > the lawyer's +0x80. Refused: his
//   hostility rises 16 (vt+0x6C(g, 16)); when his +0x20 channel toward g
//   runs over 200 (0x5A4380) the order's kind byte is set to 17 for a
//   0x7615F0 crime file (+36 += 5, the tip). Accepted: +28 := him, ph1, and
//   the goals 0x565790 (a 160..319 wait, rand(0x1A0)) under 0x407068 (a run
//   to him), so he runs to the officer, waits, and the order tick enlists.
// (lane police2, on the squads): a constable rolls up to his squad
// +0x88 (0x760690) and the squad's +0x98 men are enlisted with the head (0x75FFF0 ph1); the
// consent drops the squad's +0xC0 crime (0x74A090). The +0x94 test precedes
// the squad lookup. See police_consent_head for the two vt+0x104 methods.
// The barks (13,
// 66, 49..51; local gang only) ride take_employ_police_barks (V2.2); the vt+0x5C notify is not modeled. A refusal that files
// the crime marks the officer (0x5A4780, tip_marks).
// CHOICE: an officer gone before the enlist sends the order back to ph0.
bool OrderSystem::execute_employ_police_area(Slot& s, Entity& e, Order& o,
                                             MovementSystem& movement,
                                             EntityStore& entities, IRng& rng) {
    const int g = e.gang;
    if (o.phase() == 0) {
        // (lane police2, round 2): the search runs while a type-2 walk goal is on top
        // (0x75E0E0): the walk to the point, or the walk leg to his car (0x75ED20 pushes
        // the walk over the type-10 goal); never during the ride itself.
        const bool fetch = world_.driving && world_.driving->fetching(s.entity_index);
        if ((s.leg_active && !movement.goto_done(s.entity_index)) || fetch) {
            if ((e.look_tick & 15u) == 0) return true;   // 0x75E163, before spiral / consent
            const std::size_t recipient = employ_police_search(e, g, entities);
            if (recipient == SIZE_MAX) return true;
            const auto head1 = police_consent_head(entities.all_mutable()[recipient],
                                                   static_cast<std::uint32_t>(recipient + 1), g);
            if (!head1 || head1 > entities.size()) return true;
            const std::size_t oi = head1 - 1;
            Entity& off = entities.all_mutable()[oi];
            // (lane police2, round 2): 0x75E0E0 sets up the spiral
            // BEFORE the consent: 0x60BE40 seeds it at the officer's Pos (rand 0x27C), 0x608B00
            // snaps it onto the pavement, 0x60BAB0 yields the lawyer's own point (0x27A / 0x27B).
            MovementSystem::SpotRing spiral;
            MovementSystem::spiral_seed(spiral, off.fine_col, off.fine_row, off.sub_x, off.sub_y,
                                        rng);
            movement.spot_ring_snap(spiral, rng);
            int lc = 0, lr = 0, lsx = 0, lsy = 0;
            movement.spot_ring_next(spiral, rng, lc, lr, lsx, lsy);
            const auto G = static_cast<std::size_t>(g);
            const int block = static_cast<int>(off.attitude_hostility[G]) -
                              static_cast<int>(off.attitude_fear[G]);
            if (block > static_cast<int>(e.intelligence)) {   // 0x74A090 refuses
                person_add_hostility(off, g, 16);
                // V2.2: 0x75E0E0, 0x401F32(13, +0x28 & 1, 66, 0) at the lawyer.
                push_employ_police_bark(s.entity_index, e, 13, 66);
                if (off.attitude_crime[G] > 200 && world_.justice) {
                    world_.justice->file_tipped_crime(
                        static_cast<int>(OrderKind::BribePerson), entities, s.entity_index,
                        static_cast<std::uint32_t>(oi) + 1, off.fine_col, off.fine_row,
                        world_.grid, rng);
                    // Then 0x4062A3 = 0x5A4780 on the officer (ecx = him, 0x75E2DE):
                    // his +0x24 bit 0x100000 << g, the tip mark (S40's tip_marks). Retail
                    // sets it after the 0x7615F0 file with no test of the record.
                    off.tip_marks |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                }
                return true;
            }
            o.target_id = off.id;
            o.target_index1 = static_cast<std::uint32_t>(oi) + 1;
            o.set_phase(1);
            // (lane police2): 0x74A090 accepted drops the squad's +0xC0 crime
            // when it names one of g's men (World::employ_police_drop).
            if (world_.employ_police_drop) world_.employ_police_drop(s.entity_index, oi);
            // (lane police2, round 2): 0x74A090 then gives the squad (`this`,
            // the head) the next spiral point and each man of its +0x98 list that has a goal record
            // (+0x54) the one after: each walks there, waits 12000 and walks back (push_employ_stand).
            {
                const std::uint32_t law1 = static_cast<std::uint32_t>(s.entity_index) + 1;
                int pc = 0, pr = 0, psx = 0, psy = 0;
                movement.spot_ring_next(spiral, rng, pc, pr, psx, psy);
                // Lane squads r17 (0x74A090 L72 / L100): the 12000 wait is
                // Stop(0, 12000, lawyer) = goal 12 (0x5D2740 case 0xC: he faces the lawyer and
                // draws at each loop, pops at count <= 0), as 0x462B10's 300 wait is.
                push_employ_stand(oi, pc, pr, psx, psy, law1, entities, movement, week_time(), true);
                if (world_.police_squad_members)
                    for (const std::uint32_t m1 : world_.police_squad_members(oi)) {
                        if (m1 == 0 || m1 > entities.all().size() || !slot_for(m1 - 1)) continue;
                        movement.spot_ring_next(spiral, rng, pc, pr, psx, psy);
                        push_employ_stand(m1 - 1, pc, pr, psx, psy, law1, entities, movement, week_time(),
                                          true);   // 0x74A090 L100's per-man Stop(0, 12000, lawyer)
                    }
            }
            // V2.2: 0x75E0E0, 0x401F32(13, +0x28 & 1) at the lawyer.
            push_employ_police_bark(s.entity_index, e, 13, 0);
            movement.cancel_goto(s.entity_index);
            // 0x407FD1 (L98) empties the whole goal list: a car goal under the walk leg goes too
            // (its car never got a target, 0x617010 runs at boarding).
            if (fetch) world_.driving->reset_trip(entities, s.entity_index, movement);
            s.leg_active = false;
            // (round 11): 0x75E0E0 L99 0x402DB0(0, 0x408D96(0x1A0)
            // % 160 + 160, the officer) is goal 12 (case 0xC: he faces the officer and draws at
            // each loop); the run to his spiral point is on top of it.
            s.wait_ticks = 0;
            stop12_push(s, static_cast<int>(rng.next_u32() % 160u + 160u),
                        static_cast<std::uint32_t>(oi) + 1);
            s.hold_ticks = 1;   // the run to his spiral point v63 is on top of the wait
            s.chase_col = static_cast<std::uint16_t>(lc);
            s.chase_row = static_cast<std::uint16_t>(lr);
            // 0x75E0E0 empties his goal list (0x407FD1, L98) before
            // it pushes the wait and the run, so no walk resumes under them; the step was the
            // walk goal's own (0x5D2740), and the run starts from where he stands.
            movement.halt_walk(e, s.entity_index, rng);
            return true;
        }
        s.leg_active = false;
        s.hold_ticks = 0;
        // The order tick runs with an empty goal stack: a ride in progress holds it (0x75FFF0 is
        // not reached while goal 10 is on his list).
        if (world_.driving && world_.driving->riding(s.entity_index)) return true;
        int dc = 0, dr = 0;
        if (!employ_police_point(o, rng, dc, dr)) return false;
        // (lane police2, round 2): ph0 travels with 0x75EC00 (T:0x405718), as the
        // kind-41 trip does: his own car slot +0xEC (0x75ED20) when the trip is long, else the walk.
        if (world_.driving &&
            world_.driving->maybe_start_own_car_journey(entities, s.entity_index,
                                                        static_cast<std::uint16_t>(dc),
                                                        static_cast<std::uint16_t>(dr), movement))
            return true;
        movement.ensure_agent(s.entity_index);
        if (movement.order_goto(s.entity_index, dc, dr)) s.leg_active = true;
        return true;
    }
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->alive || !target->on_map() || ti1 == 0) {
        o.set_phase(0);   // CHOICE (above)
        s.hold_ticks = 0;
        s.wait_ticks = 0;
        s.stop12 = false;
        s.leg_active = false;
        return true;
    }
    if (s.hold_ticks != 0) {
        // (lane police2, round 2): 0x75E0E0 L101 0x407068(his Pos, v63): the
        // walk to his own spiral point beside the officer (was: a chase to the officer's cell).
        if (!s.leg_active) {
            movement.ensure_agent(s.entity_index);
            if (s.chase_col != 0xFFFF &&
                movement.order_goto(s.entity_index, s.chase_col, s.chase_row)) {
                s.leg_active = true;
                return true;
            }
            s.hold_ticks = 0;   // no route: the walk goal pops at once
        } else {
            if (!movement.goto_done(s.entity_index)) return true;
            s.leg_active = false;
            s.hold_ticks = 0;
        }
    }
    // The Stop stands out its count (goal 12), then the order tick (0x75FFF0) runs on the update
    // after its pop.
    if (stop12_update(s, e, movement, rng)) return true;
    if (waiting(s.wait_ticks)) return true;   // a pre-round-11 save's plain wait
    // 0x75FFF0 ph1: 0x75D3B0 (T:0x406EB5) on +28, then on each man of his +0x98 list
    // (lane police2: the squad's men), then ph := 0 (the next walk).
    payroll_enlist(e, ti1 - 1, entities);
    if (world_.police_squad_members)
        for (const std::uint32_t m1 : world_.police_squad_members(ti1 - 1))
            if (m1 != 0 && m1 <= entities.all().size()) payroll_enlist(e, m1 - 1, entities);
    if (world_.politics && g >= 0 && g < kMaxGangs)
        world_.politics->employed_police[static_cast<std::size_t>(g)] =
            static_cast<std::int32_t>(e.payroll.size());
    o.set_phase(0);
    // V2.2: 0x75FFF0 ph1, 0x401F32(49 + rand() % 3, +0x28 & 1) at the lawyer.
    push_employ_police_bark(s.entity_index, e, 49, 0);
    s.leg_active = false;
    return true;
}

// (lane police2, round 2): 0x74A090's goals for one man of the consenting
// squad. Goals are a stack whose tail runs first (0x565790 / 0x564060 append at +8), so the pushes
// 0x407068(point -> his Pos), 0x402DB0(0, 12000, lawyer), 0x407068(his Pos -> point) run as: the
// walk to the point, the 12000-tick wait (goal 12, case 0xC of 0x5D2740 since lane squads r17: he
// faces the lawyer and draws at each loop; round 2 had a plain timer), the walk back to where he
// stood; then vt+0x80 and his own order resumes under them. The
// original pushes onto the existing +54 (0x74A090,92-108,
// 0x462B10). This differs from suspending the whole order at 0x4C89F4:
// there is no 0x568F20 to delete the old goals.
void OrderSystem::interrupt_walk(Slot& s, MovementSystem& movement) {
    Order* host = s.q.current_mutable();
    if (!host || host->interrupted) return;
    const auto gen = s.q.generation();
    auto a = std::make_shared<InterruptedWalk>();
    a->chase_col = s.chase_col;
    a->chase_row = s.chase_row;
    a->wait_ticks = s.wait_ticks;
    a->hold_ticks = s.hold_ticks;
    a->copy_col = s.copy_col;
    a->copy_row = s.copy_row;
    a->gather_col = s.gather_col;
    a->gather_row = s.gather_row;
    a->copy_sx = s.copy_sx;
    a->copy_sy = s.copy_sy;
    a->gather_sx = s.gather_sx;
    a->gather_sy = s.gather_sy;
    a->phase = s.phase;
    a->gate_state = s.gate_gen == gen ? s.gate_state : 0;
    a->copy_range = s.copy_range;
    a->stop12_count = s.stop12_count;
    a->stop12_target1 = s.stop12_target1;
    a->copy_target1 = s.copy_target1;
    a->leg_active = s.leg_active;
    a->stop12 = s.stop12 && s.stop12_gen == gen;
    a->stop12_hold = s.stop12_hold;
    a->stop12_crew = s.stop12_crew;
    a->copy_walk = s.copy_walk && s.copy_gen == gen;
    a->gather_stop = s.gather_stop && s.gather_gen == gen;
    a->squad_started = s.squad_gen == gen;
    if (s.leg_active || a->copy_walk || a->gather_stop) {
        if (const auto* live = movement.state_for(s.entity_index)) a->walk = *live;
        a->walk.plan_src = 0;   // who planned it is a note for the tests; a loaded game does not know it
    }
    host->interrupted = std::move(a);
    s.copy_walk = s.gather_stop = s.stop12 = false;
    s.stop12_hold = s.stop12_crew = false;
    s.gate_state = 0;
}

void OrderSystem::resume_walk(Slot& s, MovementSystem& movement) {
    Order* host = s.q.current_mutable();
    if (!host || !host->interrupted) return;
    const auto a = std::move(host->interrupted);
    s.chase_col = a->chase_col;
    s.chase_row = a->chase_row;
    s.wait_ticks = a->wait_ticks;
    s.hold_ticks = a->hold_ticks;
    s.copy_col = a->copy_col;
    s.copy_row = a->copy_row;
    s.gather_col = a->gather_col;
    s.gather_row = a->gather_row;
    s.copy_sx = a->copy_sx;
    s.copy_sy = a->copy_sy;
    s.gather_sx = a->gather_sx;
    s.gather_sy = a->gather_sy;
    s.phase = a->phase;
    s.gate_state = a->gate_state;
    s.copy_range = a->copy_range;
    s.stop12_count = a->stop12_count;
    s.stop12_target1 = a->stop12_target1;
    s.copy_target1 = a->copy_target1;
    s.leg_active = a->leg_active;
    s.stop12 = a->stop12;
    s.stop12_hold = a->stop12_hold;
    s.stop12_crew = a->stop12_crew;
    s.copy_walk = a->copy_walk;
    s.gather_stop = a->gather_stop;
    s.copy_gen = s.gather_gen = s.stop12_gen = s.gate_gen = s.q.generation();
    if (a->squad_started) s.squad_gen = s.q.generation();
    if (!s.leg_active && !s.copy_walk && !s.gather_stop) return;
    auto* live = movement.state_for(s.entity_index);
    if (!live) { s.leg_active = false; return; }
    const auto& old = a->walk;
    live->mode = old.mode;
    live->dx = old.dx;
    live->dy = old.dy;
    live->frame_accum = old.frame_accum;
    live->target_col = old.target_col;
    live->target_row = old.target_row;
    live->dest_col = old.dest_col;
    live->dest_row = old.dest_row;
    live->in_col = old.in_col;
    live->in_row = old.in_row;
    live->repath = old.repath;
    live->plan_src = old.plan_src;
    live->leg_stop = old.leg_stop;
    live->dest_sx = old.dest_sx;
    live->dest_sy = old.dest_sy;
    live->lane_x = old.lane_x;
    live->lane_y = old.lane_y;
    live->lane_stop_x = old.lane_stop_x;
    live->lane_stop_y = old.lane_stop_y;
    live->in_sx = old.in_sx;
    live->in_sy = old.in_sy;
    live->directed = old.directed;
    live->done = old.done;
    live->arrived = old.arrived;
    live->run = old.run;
    live->point_walk = old.point_walk;
    live->lane_indoor = old.lane_indoor;
    live->exiting = old.exiting;
    live->path = old.path;
    live->lane = old.lane;
    live->lane_at = old.lane_at;
}

void OrderSystem::push_employ_stand(std::size_t man, int col, int row, int sx, int sy,
                                    std::uint32_t lawyer1, EntityStore& entities,
                                    MovementSystem& movement, int count, bool goal12) {
    Slot* ms = slot_for(man);
    if (!ms || man >= entities.all().size()) return;
    const Entity& m = entities.all()[man];
    Order back;
    back.kind = OrderKind::GoTo;
    back.flags = kOrderAutoIssued;   // a goal, not an order: no report
    back.dest_col = m.fine_col;
    back.dest_row = m.fine_row;
    back.dest_sub_x = static_cast<std::int8_t>(m.sub_x);
    back.dest_sub_y = static_cast<std::int8_t>(m.sub_y);
    Order wait;
    wait.kind = OrderKind::Stand;
    wait.flags = kOrderAutoIssued | (goal12 ? kOrderStop12Stand : 0u);
    wait.money = count;   // 0x74A090 `push 2EE0h`; 0x462B10's 300
    wait.target_index1 = lawyer1;
    Order there;
    there.kind = OrderKind::GoTo;
    there.flags = kOrderAutoIssued;
    there.dest_col = static_cast<std::uint16_t>(col);
    there.dest_row = static_cast<std::uint16_t>(row);
    there.dest_sub_x = static_cast<std::int8_t>(sx);
    there.dest_sub_y = static_cast<std::int8_t>(sy);
    interrupt_walk(*ms, movement);
    ms->q.preempt(back);
    ms->q.preempt(wait);
    ms->q.preempt(there);
    movement.cancel_goto(man);
    ms->leg_active = false;
    ms->chase_col = 0xFFFF;
    ms->chase_row = 0xFFFF;
    ms->wait_ticks = 0;
    ms->hold_ticks = 0;
    ms->phase = 0;
}

// (round 11): 0x4CF0A0, the accepted targeted offer
// (@0x4CF4A2-@0x4CF4DD): the ring seed 0x404AAC = 0x60BE40 on the recruit's Pos (rand 0x27C), its
// snap 0x40681B = 0x608B00, then `vt+0x100(ring, 1, recruit, 0)` on the recruiter and again on the
// recruit (his this = himself, a4 = himself: the same argument pair). vt+0x100 is 0x4DD3A0 for a
// head: 0x462B10 on himself (a spiral point 0x404656 = 0x60BAB0, the walk from the point to his
// Pos pushed first, Stop(0, 300, a4), the walk to the point pushed over them, vt+0x80), then each
// +0x114 man's vt+0x100 on the same ring. So each walks to his own point, stands 300 facing a4 and
// walks back. REDUCTIONS (named): the walks walk (a3 = 1 is the run); vt+0x80 is its rand(0x296)
// only; the recruiter's own stand goes on after his done order completes (retail pushes the goals
// under a done order, which the empty goal stack then lets pop); a head is a class 28 / 31 (the
// 0x4DD3A0 loop is the +0x114 list of the head classes).
void OrderSystem::recruit_offer_stands(Slot& s, const Entity& e, std::uint32_t ti1,
                                       MovementSystem& movement, EntityStore& entities,
                                       IRng& rng) {
    const auto& all = entities.all();
    if (ti1 == 0 || ti1 > all.size()) return;
    const Entity& rt = all[ti1 - 1];
    MovementSystem::SpotRing ring;
    MovementSystem::spiral_seed(ring, rt.fine_col, rt.fine_row, rt.sub_x, rt.sub_y, rng);
    movement.spot_ring_snap(ring, rng);
    const auto head_men = [&](std::size_t man, const Entity& m) {
        const std::uint32_t m1 = static_cast<std::uint32_t>(man) + 1;
        const int cls = person_class(m, m1, world_.gang_command);
        std::vector<std::uint32_t> men;
        if (cls == 28 || cls == 31) men = crew_list(all, m1);
        return men;
    };
    // One man's 0x462B10: his spot, the goals (the recruiter's deferred), the vt+0x80 draw.
    const auto one = [&](std::size_t man, bool self) {
        int c = 0, r = 0, sx = 0, sy = 0;
        movement.spot_ring_next(ring, rng, c, r, sx, sy);
        if (self) {
            recruit_self_stand_ = {true, c, r, sx, sy, ti1};
        } else {
            const auto face = fix_original_bugs_ && man + 1 == ti1
                ? static_cast<std::uint32_t>(s.entity_index + 1) : ti1;
            push_employ_stand(man, c, r, sx, sy, face, entities, movement, 300, true);
        }
        (void)rng.next_u32();   // vt+0x80 0x5D7110: rand(0x296)
    };
    const std::size_t me = s.entity_index;
    one(me, true);
    for (const std::uint32_t m1 : head_men(me, e))
        if (m1 != 0 && m1 <= all.size() && m1 - 1 != me) one(m1 - 1, false);
    one(ti1 - 1, false);
    for (const std::uint32_t m1 : head_men(ti1 - 1, rt))
        if (m1 != 0 && m1 <= all.size() && m1 != ti1) one(m1 - 1, false);
}

// The Employ Police barks play only when the lawyer's
// gang (+0x74) is the local gang (city+0x210, the human); the consumer resolves the voice
// (+0x28 bit 0) and rolls the enlist's CRT rand() % 3.
void OrderSystem::push_employ_police_bark(std::size_t lawyer, const Entity& e,
                                          std::uint8_t first, std::uint8_t second) {
    if (!world_.gangs || e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        !(*world_.gangs)[static_cast<std::size_t>(e.gang)].human)
        return;
    if (employ_police_barks_.size() < 64)
        employ_police_barks_.push_back({static_cast<std::uint32_t>(lawyer), first, second});
}

// r15: 0x4C8BB0's `*(u16*)(a2 + 4) = dword_7C0024[1470 + 8 * kind]` (048/004C8BB0.txt
// cases 7 / 8 -> LABEL_93, 0xC, 0xF, 0x11, 0x12,
// 0x13, 0x15, 0x19, 0x1B, 0x1C, 0x1E):
// the hand writes crime.txt row +0 (CrimeRow::order_time) of the kind into the order's +8 (the
// record is a2 - 4: a2 + 12 is the kind byte). Cases 2 / 6 / 9 write 0 (LABEL_30). Every other
// case leaves the constructor's word (0 here). The 0x4C0390 post (kind 0x24, L96) keeps its own.
std::int16_t OrderSystem::hand_timer(OrderKind k) const {
    switch (k) {
        case OrderKind::CollectProtection:   // 7
        case OrderKind::DeliverMoney:        // 8: the Donate countdown (stock 166)
        case OrderKind::Explore:             // 0xC
        case OrderKind::Recruit:             // 0xF
        case OrderKind::BribePerson:         // 0x11
        case OrderKind::ExtortBusiness:      // 0x12
        case OrderKind::IntimidatePerson:    // 0x13
        case OrderKind::Raid:                // 0x15
        case OrderKind::BombBusiness:        // 0x19
        case OrderKind::SmashUpBusiness:     // 0x1B
        case OrderKind::TorchBusiness:       // 0x1C
        case OrderKind::GuardPosition:       // 0x1E
            return static_cast<std::int16_t>(crime_time(k, k == OrderKind::DeliverMoney ? 166 : 0));
        default:
            return 0;
    }
}

// r15 (0x4CE040 phase 3): bark 19 for the local gang's man on the countdown's first
// tick; the consumer plays 19 in his voice and 63 in the target's (0x401F32's 5th / 6th args).
void OrderSystem::push_donate_bark(std::size_t man, const Entity& e, std::uint32_t target1) {
    if (!world_.gangs || e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        !(*world_.gangs)[static_cast<std::size_t>(e.gang)].human)
        return;
    if (employ_police_barks_.size() < 64) {
        EmployPoliceBark b;
        b.entity_index = static_cast<std::uint32_t>(man);
        b.kind = 4;
        b.target1 = target1;
        employ_police_barks_.push_back(b);
    }
}

// The bomb / torch / smash throw arms' hold (0x4D2950, 0x4D3AB0,
// 0x4D3290): for the local gang (+0x74 == city+0x210) bark `(rand() & 1) + 2` at the
// man before the Stop(0, 166); the consumer rolls the CRT rand().
void OrderSystem::push_throw_hold_bark(std::size_t man, const Entity& e) {
    if (!world_.gangs || e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        !(*world_.gangs)[static_cast<std::size_t>(e.gang)].human)
        return;
    if (employ_police_barks_.size() < 64) {
        EmployPoliceBark b;
        b.entity_index = static_cast<std::uint32_t>(man);
        b.kind = 3;
        employ_police_barks_.push_back(b);
    }
}

void OrderSystem::push_bribe_bark(std::size_t lawyer, bool accepted, std::uint32_t target1,
                                  bool target_female) {
    if (lawyer >= world_.store->all().size() || !world_.gangs) return;
    const Entity& e = world_.store->all()[lawyer];
    if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        !(*world_.gangs)[static_cast<std::size_t>(e.gang)].human)
        return;
    if (employ_police_barks_.size() < 64)
        employ_police_barks_.push_back({static_cast<std::uint32_t>(lawyer), 13, 0,
                                        static_cast<std::uint8_t>(accepted ? 1 : 2), target1,
                                        target_female});
}

// 0x760560 (thunk 0x403E36): rand(15) % W, rand(15) % H until a set block,
// then (5 * bx + rand(15) % 5, 5 * by + rand(15) % 5) until 0x606700(1) holds:
// a type-0 cell, shape <= 0x36, the pavement bit. Retail's inner loop has no
// bound (a block with no pavement hangs it); the recode bounds both loops.
bool OrderSystem::employ_police_point(const Order& o, IRng& rng, int& oc,
                                      int& orow) const {
    if (o.area.empty() || o.area.count() == 0 || !world_.grid) return false;
    const auto pavement = [&](int x, int y) {
        const Cell* c = world_.grid->at(static_cast<std::uint32_t>(x),
                                        static_cast<std::uint32_t>(y));
        return c != nullptr && c->type == 0 && c->shape <= 0x36u && (c->attr & 1u) != 0;
    };
    for (int tries = 0; tries < 8192; ++tries) {
        const int bx = static_cast<int>(rng.next_u32() % o.area.w);
        const int by = static_cast<int>(rng.next_u32() % o.area.h);
        if (!o.area.test(bx, by)) continue;
        for (int k = 0; k < 64; ++k) {
            const int x = 5 * bx + static_cast<int>(rng.next_u32() % 5u);
            const int y = 5 * by + static_cast<int>(rng.next_u32() % 5u);
            if (!pavement(x, y)) continue;
            oc = x;
            orow = y;
            return true;
        }
    }
    return false;
}

// 0x7607C0: the lawyer's own cell, then for v = 1..9 the columns x -+ v
// (y from -v to v, the left cell before the right) and the rows y -+ v
// (x from 1 - v to v - 1, the top before the bottom); the first cell whose
// 0x760690 names someone wins. 0x760690 skips a building cell (vt+32) and
// walks the cell's occupants in order: the first tag-17 man (retail: his
// squad +0x88) or tag-18 man not on g's payroll (0x51B2C0), not 0x51B610,
// not dead or held (+0x24 & 0x38000000), and in line of sight (0x609200).
std::size_t OrderSystem::employ_police_search(const Entity& e, int g,
                                              const EntityStore& entities) const {
    if (g < 0 || g >= kMaxGangs || !world_.grid) return SIZE_MAX;
    const auto& all = entities.all();
    std::vector<std::pair<std::uint32_t, std::size_t>> firsts;   // cell key -> man
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.custody ||
            p.arrested)
            continue;
        if (p.raw_tag != 17 && p.raw_tag != 18) continue;
        if (std::abs(static_cast<int>(p.fine_col) - e.fine_col) > 9 ||
            std::abs(static_cast<int>(p.fine_row) - e.fine_row) > 9)
            continue;
        if (on_payroll_of(p, g) || police_offer_blocked(p, g)) continue;
        const std::uint32_t key =
            (static_cast<std::uint32_t>(p.fine_row) << 16) | p.fine_col;
        bool seen = false;
        for (const auto& f : firsts)
            if (f.first == key) seen = true;
        if (seen || !los_between(e, p)) continue;
        // (lane police2): a class-17 man answers with his squad +0x88
        // (`return *(v6 + 136)`, the head, untested); none (0) makes the cell a miss.
        std::size_t who = i;
        if (p.raw_tag == 17)
            who = p.squad_index1 != 0 && p.squad_index1 <= all.size() ? p.squad_index1 - 1
                                                                       : SIZE_MAX;
        firsts.push_back({key, who});
    }
    if (firsts.empty()) return SIZE_MAX;
    const auto visit = [&](int x, int y) -> std::size_t {
        if (x < 0 || y < 0) return SIZE_MAX;
        const Cell* c = world_.grid->at(static_cast<std::uint32_t>(x),
                                        static_cast<std::uint32_t>(y));
        if (c == nullptr || c->type != 0) return SIZE_MAX;
        const std::uint32_t key = (static_cast<std::uint32_t>(y) << 16) |
                                  static_cast<std::uint32_t>(x);
        for (const auto& f : firsts)
            if (f.first == key) return f.second;   // SIZE_MAX: a squadless constable's miss
        return SIZE_MAX;
    };
    const int x0 = e.fine_col, y0 = e.fine_row;
    std::size_t hit = visit(x0, y0);
    for (int v = 1; v < 10 && hit == SIZE_MAX; ++v) {
        for (int dy = -v; dy <= v && hit == SIZE_MAX; ++dy) {
            hit = visit(x0 - v, y0 + dy);
            if (hit == SIZE_MAX) hit = visit(x0 + v, y0 + dy);
        }
        for (int dx = 1 - v; dx < v && hit == SIZE_MAX; ++dx) {
            hit = visit(x0 + dx, y0 - v);
            if (hit == SIZE_MAX) hit = visit(x0 + dx, y0 + v);
        }
    }
    return hit;
}

// Intimidate (0x13, exec 0x4D1200 + roll 0x4DE030
// corrected). The exec branches on the order's target slot (+0x1C
// @0x4D1233):
//   PERSON target: ph0 split-up + escort attach (ph3 shortcut when
//     adjacent) + the 0x4DD1B0 danger check (a known hostile
//     made man at the goal cell ends the order unless AGGRESSIVE bit1 or a
//     tier-2 kind), ph1/ph2 approach, ph3 the roll against the person
//     (@0x4D1A1C) with the squad's summed intimidation.
//   SITE target (no person: the order names an area of cells): the area
//     machine: each building of the area in turn (0x4D8950), the roll
//     against the cell's occupier (vt+0xA8 @0x4D1E81, the roll @0x4D1E94) -
//     the only road to the class-15 keeper arm (a shop's keeper is a CELL
//     occupier in the recode, never an entity). A cell outside types 1..10
//     or without an occupier takes no roll (LABEL_152); no candidate left
//     ends the order.
// A SUCCESSFUL roll waits out the ph3 countdown before ph4 — the
// word +8 starts at CrimeTime[0x13] (the roll runs on its first tick,
// @0x4D1A0C) and counts down by the game speed (@0x4D1F9B); a resisted roll
// ends at once.
bool OrderSystem::execute_intimidate(Slot& s, Entity& e, Order& o,
                                     MovementSystem& movement,
                                     EntityStore& entities, IRng& rng) {
    if (o.phase() == 4) return !waiting(s.wait_ticks);   // wait
    const auto post_success_wait = [&]() {
        s.wait_ticks = static_cast<std::uint16_t>(
            crime_time(OrderKind::IntimidatePerson, 0));
        o.set_phase(4);
        return s.wait_ticks == 0;
    };
    if (o.target_index1 == 0 && o.target_id == 0 && o.dest_col != 0xFFFF) {
        // The site arm (0x4D1200, the order with no target +0x1C)
        // is an area machine, as the Extort's:
        // - phase 0 moves +0x14 to 0x403143 = 0x4D8950 (the nearest candidate of the order's
        //   area in growing rings around the man; 0x4D8EA0 case 0x13: a type 3 / 9 cell with a
        //   door whose flag word has none of 4, 2, 0x10). None (0x609130: his own position
        //   comes back): phase 3 and the done bit, no report. Else it converts the point with
        //   0x607530 and calls 0x4C5810 (business_door_leg), phase 1;
        // - phase 1 tests 0x609F40 && 0x4DD1B0 && !0x403F44 (0x4C6A10 at the dest). Fail: the
        //   4 / 5 bark, the cell at his own position (types 1..11) flags |= 2, and phase 0 (no
        //   Msg_OrderFailed, no done bit). Pass: the enter goal vt+0x8C(dest, 11, 3, 0),
        //   phase 2, then phase 3 (0x665A90);
        // - phase 3 counts +8 (CrimeTime[0x13] from the template) down by the game speed,
        //   then rolls 0x4DE030 on the dest cell's occupier (vt+0xA8, types 1..10; none: no
        //   roll) and, whatever the roll, goes back to phase 0 with +8 reloaded (LABEL_152):
        //   the next building of the area.
        // The old port took 0x4D8950 as the order's one cell and ended after one roll.
        // REDUCTIONS: the enter goal is a set-down on the dest cell (the bomb plant's); a dest
        // with no door keeps the recode's route (a stand within 2 cells).
        if (o.phase() == 3) {
            if (waiting(s.wait_ticks)) return false;
            Cell* m = nullptr;
            if (world_.grid) {
                Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
                m = c0;
                if (c0 && (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF))
                    m = world_.grid->at_mutable(c0->master_col, c0->master_row);
            }
            if (m && m->type >= 1 && m->type <= 10) {
                const CellOccupier occ = cell_occupier(*m, entities);
                bool rolled = true, ok = false;
                if (occ.cls == 15)
                    ok = resolve_intimidation(s, e, o, 15, 0, m, entities, rng);
                else if (occ.cls == 28)   // the stationed front himself
                    ok = resolve_intimidation(s, e, o, 28, m->runner_entity, nullptr, entities,
                                              rng);
                else if (occ.cls == 30)   // the gang host (GangCommand)
                    ok = resolve_intimidation(s, e, o, 30, 0, nullptr, entities, rng);
                else
                    rolled = false;
                // 0x4DE030's resist arm files Msg_OrderFailed (0x40818E, a gang order with
                // flags & 0xA0) while the order goes on.
                if (rolled && !ok && e.gang >= 0 && telegram_order_reportable(o))
                    telegram_event(TelegramKind::OrderFailed,
                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                   static_cast<std::uint8_t>(o.kind));
            }
            o.set_phase(0);   // LABEL_152
            o.door_col = 0xFFFF;
            return false;
        }
        if (o.phase() != 0) return true;   // 0x4D1200's default arm: the done bit
        if (o.door_col == 0xFFFF && !s.leg_active) {
            seed_area(o);
            std::uint16_t nc = 0, nr = 0;
            if (!nearest_area_cell(e, o, nc, nr, &movement, &rng)) return true;   // ph3 + the done bit
            o.dest_col = nc;
            o.dest_row = nr;
            o.dest_sub_x = 48;   // 0x4D8950's point is a 0x606340 Pos6: subs (48, 48)
            o.dest_sub_y = 48;
        }
        const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
        if (leg == 0) return false;
        if (leg == -1) {
            // The 4 / 5 bark; the cell he stands on (types 1..11) flags |= 2; phase 0.
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            if (world_.grid) {
                Cell* hc = world_.grid->at_mutable(e.fine_col, e.fine_row);
                if (hc && (hc->master_col != 0xFFFF || hc->master_row != 0xFFFF))
                    hc = world_.grid->at_mutable(hc->master_col, hc->master_row);
                if (hc && hc->type >= 1 && hc->type <= 11) hc->order_flags |= 2;
            }
            o.door_col = 0xFFFF;
            return false;
        }
        const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                                  std::abs(static_cast<int>(o.dest_row) - e.fine_row));
        if (leg == -2 && here > 2) {
            Entity fake;   // the destination as a pseudo-target for the chase
            fake.fine_col = o.dest_col;
            fake.fine_row = o.dest_row;
            chase_target(s, e, fake, movement, 2);
            return false;
        }
        // The enter goal (vt+0x8C(dest, 11, 3, 0)), phase 2, then phase 3 with the countdown.
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        if (leg == 1) {
            e.fine_col = o.dest_col;   // step inside the premises
            e.fine_row = o.dest_row;
        }
        o.door_col = 0xFFFF;
        s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::IntimidatePerson, 0));
        o.set_phase(3);
        return false;
    }

    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (target_gone(target)) {
        // Target-invalid reports (the retail default arm's
        // refusal handling — the roll never happened).
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }

    // Stage 2: a class-16 target (0x4D1200 case 0x10, phases 0 / 1): the 0x68 record
    // replaces the escort hold below (D12's stand-in for this class). A taking's 52..55 bark
    // and a refusal's 70..73 are the presentation's; the record failing (74 / 75) files nothing
    // (LABEL_155 straight to 0x4C5D70).
    if (target->raw_tag == 16) {
        const auto roll = [&]() -> bool {
            return resolve_intimidation(s, e, o, target->raw_tag, ti1, nullptr, entities, rng);
        };
        return street_record_arm(s, e, o, *target, ti1, false, movement, entities, rng, roll) !=
               0;
    }

    switch (o.phase()) {
        case 0: {
            // The 0x4DD1B0 danger check at the goal cell (the
            // person-target arm @0x4D1CB7: `0x4046A6(gang) && 0x40764E(dest)`)
            // replaces the invented "target tag 28/31 -> superior crew"
            // retreat. Danger ends the order (flags |= 1) with the 4/5 bark
            // for the player's gang — no Msg_OrderFailed and no refusal
            // reason (the old NotEnoughPeople push was the recode's).
            // Round 13: 0x4D1200's second machine reads vt+0xD0 at phase 0 (L332)
            // before the danger check and the walk (L350: vt+0xC8 copies it), and at phase 1
            // (L516) once it is spent.
            if (exec_gate_applies(e, o) && rest_gate(s) == 0 && !gate_ph0(s, e, o))
                return false;
            if (!squad_proceeds(e, o, target->fine_col, target->fine_row,
                                entities))
                return true;
            const int range = std::max(
                std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                std::abs(static_cast<int>(target->fine_row) - e.fine_row));
            if (range > 1) gate_copy(s, e, o, target->fine_col, target->fine_row);
            o.set_phase(range <= 1 && !target->aboard ? 3 : 1);
            return false;
        }
        case 1:
        case 2: {
            if (!chase_target(s, e, *target, movement, 1) || target->aboard) return false;
            if (exec_gate_applies(e, o) && (rest_gate(s) == 1 || rest_gate(s) == 2) &&
                !gate_ph1(s, e, o))
                return false;
            // Escort-controller hold during the interaction (0x5212C0).
            movement.cancel_goto(ti1 - 1);
            movement.hold(ti1 - 1);
            o.set_phase(3);
            return false;
        }
        case 3: {
            movement.set_controlled(ti1 - 1, false);
            if (resolve_intimidation(s, e, o, target->raw_tag, ti1, nullptr,
                                     entities, rng))
                return post_success_wait();
            o.set_phase(4);
            return true;
        }
        default:
            return true;
    }
}

// The intimidate roll 0x4DE030: resist iff Resistance(victim, g)
// (0x5A4400 = (hostility - fear + 256) >> 1 with ecx = the VICTIM @0x4DE0EF;
// had read it as a "skill(gangSlot)" of the actor) >= the
// squad's intimidation sum (+0xB2) + 120 (@0x4DE0FA..0x4DE107
// the actor plus his live squad members, squad_intimidation()).
//   resist (result 0): the crime files only when the victim's +0x20 channel
//     toward the gang runs over 200 (0x5A4380 @0x4DE2FE..0x4DE305), and the
//     failure report.
//   otherwise the victim class byte (+0x0A, jump table @0x4DE122):
//     15 keeper (his shop cell, types 1..10): racket owner none or OURS ->
//        hostility -32 (vt+0x6C @0x4DE22C) / fear +32 (0x5A2BB0 @0x4DE234)
//        and the racket-owner setter (cell vt+0xB4 @0x4DE25A: our racket on
//        an unprotected shop - had "set fear flags"); a rival's
//        racket -> no attitude or racket change; result 1 either way.
//     16 civilian: a witness (person +0x64 bit 0x10000, set by 0x723AC0) ->
//        the first police-docket (city+0x29C, 0x579470) then FBI-docket
//        (city+0x2A0, 0x4F8620) crime whose witness list holds the ACTOR
//        (`push edi` @0x4DE287/@0x4DE29D - retail keys the lookup on the
//        intimidator, not on the target) loses the TARGET from its witness
//        list (0x723BB0: case value -= value/5); not a witness -> fear +10
//        (0x5A2BB0 @0x4DE2CE); result 1.
//     24/25/35: fear +10 (@0x4DE2E7); result 1.
//     default (police, officials, gang ranks, the gang host): result 0.
// A person victim rolls its own 0x5A4400 resistance (Entity::
// attitude_*), files on its +0x20 channel (attitude_crime) and books the
// +10 fear (0x5A2BB0). The keeper's +0x20 channel is
// Cell::occ_crime on his master cell. Recode reduction: the witness flag reads as
// "listed in some crime's witnesses". The cell flag-word writes (|4 on a fail,
// |0x10 on the keeper success) and the human's cell mark (vt+0xA4, the gang
// nibble) are ported below (Y3; closed: the old
// "unmodeled" note was stale). Both failure arms report (the exec's rand%4+70
// fail bark plays on either; the 0x40818E Msg_OrderFailed wire is the
// resist arm's).
bool OrderSystem::resolve_intimidation(Slot& s, Entity& e, const Order& o,
                                       int cls, std::uint32_t person_index1,
                                       Cell* keeper, EntityStore& entities,
                                       IRng& rng) {
    const int g = e.gang;
    const bool gang_ok = g >= 0 && g < kMaxGangs;
    auto& vall = entities.all_mutable();
    Entity* victim = (!keeper && person_index1 != 0 && person_index1 <= vall.size())
                         ? &vall[person_index1 - 1]
                         : nullptr;
    const int resistance = keeper   ? occupier_resistance(*keeper, g)
                           : victim ? person_resistance(*victim, g)
                                    : 128;
    // v24 = self[+0xB2] + Σ member[+0xB2] over the squad.
    const int squad = squad_intimidation(e, entities);
    if (resistance >= squad + 120) {
        const int channel =
            !gang_ok ? 0
            : keeper ? keeper->occ_crime[static_cast<std::size_t>(g)]   // 0x4DE030 L64: +0x20
            : victim ? victim->attitude_crime[static_cast<std::size_t>(g)]
                     : 0;
        if (channel > 200 && world_.justice) {
            // A person victim files at his feet naming him (the bribe-fail
            // precedent); the keeper arm at the keeper's cell.
            const std::uint32_t vi1 = keeper ? 0 : person_index1;
            const std::uint16_t col = keeper ? keeper->fine_col : victim->fine_col;
            const std::uint16_t row = keeper ? keeper->fine_row : victim->fine_row;
            // S40: a filed crime marks the victim for the gang (0x4DE030 @0x4DE340:
            // 0x5A4780 on the victim after the vt+0x144 filing) - the keeper's mark
            // on its cell, a person's on him.
            if (world_.justice->file_tipped_crime(static_cast<int>(o.kind), entities,
                                                  s.entity_index, vi1, col, row,
                                                  world_.grid, rng) != 0) {
                const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                if (keeper) keeper->occ_tip_marks |= bit;
                else victim->tip_marks |= bit;
            }
        }
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        // A resisting keeper's shop (types 1..10) flags |= 4
        // (@0x4DE0F8 arm).
        if (cls == 15 && keeper && keeper->type >= 1 && keeper->type <= 10) {
            keeper->order_flags |= 4;
            // Y3: the human's resisted man marks the shop 2.
            if (gang_is_local(world_, g)) set_gang_nibble(*keeper, g, 2);
        }
        return false;   // result 0
    }
    switch (cls) {
        case 15: {
            if (!keeper || !gang_ok) return true;
            if (keeper->racket_gang >= 0 && keeper->racket_gang != g) {
                keeper->order_flags |= 4;
                // Y3: the human's man on a rival's racket marks the shop 2.
                if (gang_is_local(world_, g)) set_gang_nibble(*keeper, g, 2);
                return true;   // a rival's racket: no effect (result 1)
            }
            keeper->order_flags |= 0x10;
            const auto G = static_cast<std::size_t>(g);
            const int h = static_cast<int>(keeper->occ_hostility[G]) - 32;
            const int f = static_cast<int>(keeper->occ_fear[G]) + 32;
            keeper->occ_hostility[G] = static_cast<std::uint8_t>(h < 0 ? 0 : h);
            keeper->occ_fear[G] = static_cast<std::uint8_t>(f > 255 ? 255 : f);
            // Re-installing our own racket is a net no-op of the setter.
            if (keeper->racket_gang < 0)
                install_racket(world_, *keeper, g, "intimidated");
            set_gang_nibble(*keeper, g, 0);   // Y3: L137, vt+0xA4(g, 0) for any gang
            return true;
        }
        case 16: {
            if (!world_.justice || person_index1 == 0) return true;
            auto& crimes = world_.justice->crimes_mutable();
            const auto lists = [](const CrimeEvent& c, std::uint32_t idx1) {
                return std::find(c.witnesses.begin(), c.witnesses.end(),
                                 idx1) != c.witnesses.end();
            };
            bool witness = false;
            for (const CrimeEvent& c : crimes)
                if (lists(c, person_index1)) {
                    witness = true;
                    break;
                }
            if (!witness) {   // fear +10 (0x5A2BB0 @0x4DE2CE)
                if (victim) person_add_fear(*victim, g, 10);
                return true;
            }
            // The program looks for a case that lists the man who threatens (`push edi` @0x4DE287), so
            // it finds none and the witness stays. The bribe's twin 0x4DD7A8 looks for the witness, in a case
            // against the briber's gang.
            const auto actor1 = static_cast<std::uint32_t>(s.entity_index) + 1;
            CrimeEvent* hit = nullptr;
            for (std::uint8_t docket = 0; docket < 2 && !hit; ++docket)
                for (CrimeEvent& c : crimes)
                    if (c.owner == docket &&
                        (fix_original_bugs_ ? lists(c, person_index1) && crime_has_suspect_of(c, g, vall)
                                            : lists(c, actor1))) {
                        hit = &c;
                        break;
                    }
            if (!hit) return true;
            // 0x723BB0 (strike_witness_723BB0: the value cut and the witness mark cleared).
            (void)strike_witness_723BB0(*hit, person_index1, &entities.all_mutable());
            return true;
        }
        case 24:
        case 25:
        case 35:
            if (victim) person_add_fear(*victim, g, 10);   // @0x4DE2E7
            return true;   // result 1
        default:
            // The victim's home cell (+0x3E/+0x3F, types 1..10)
            // flags |= 4.
            if (victim && victim->has_home && world_.grid) {
                Cell* hc = world_.grid->at_mutable(victim->home_col, victim->home_row);
                if (hc && (hc->master_col != 0xFFFF || hc->master_row != 0xFFFF))
                    hc = world_.grid->at_mutable(hc->master_col, hc->master_row);
                if (hc && hc->type >= 1 && hc->type <= 10) hc->order_flags |= 4;
            }
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return false;   // result 0
    }
}

// Collect protection (0x07, exec 0x4CD730): ph0 routes to a stand
// position beside the order's cell (0x4D8950's nearest standable ring; the
// shared chase stands within 2), ph1/ph2 the walk goal + the 0x665A90 entry,
// and ph3's FIRST tick (its timer still equal to CrimeTime[7] @0x4CD985)
// serves EVERY racket cell of the block's inner 3x3 in ONE pass from the
// stand — types 3/9 (@0x4CD9FB/0x4CDA06), masters, racketed by us and not
// run by us; then the timer counts CrimeTime[7] (Crime.xtx row 7, stock
// 166 — reloaded @0x4CDD26) down by the game speed (@0x4CDD4E) and the
// order ends (ph0 at the stand -> ph4 done). The old port walked to every
// racket cell and paused Stop(160) at each — no 0x40124E(0,160) exists in
// this exec. Per cell: a class-15 keeper at resistance < 180 (@0x4CDA9C)
// pays the demand + backlog lanes (0x626EE0 modes 1/2 @0x4CDABF/0x4CDACE)
// or, short, books the backlog and squeals; any other counter takes the
// else arm (+16 on a live occupier). One collector line per sweep
// (@0x4CDD07): the paid voice unless some till came up short.
// The stand is 0x607530's door point (S34, gang_door), and 0x4D8950's own-Pos return
// with no candidate is ported: ph0 with no kind-7 candidate takes phase 4 and the done
// bit no serve, no bark, no Msg_OrderFailed (0x4CD730 holds no 0x40818E). ph1 runs
// 0x609F40 (the site gate, its rand(0x13) draws) and fails back to phase 0 (the
// 0x411E80 OR is already set), then the 0x100 hold (0x4DC130), then phase 2 (0x665A90 at the dest);
// ph1 has no 0x4DD1B0 - the reveal rides ph3's per-keeper test (L182). Gap: the vt+0xD0 gather
// (L94) is the.  the cell flag
// word is live (paid |= 1 @0x4CDBC6, short or refused |= 8; a served cell
// is skipped), the keeper arm needs the 0x4DD1B0 check, and the order works
// its area: ph0 takes the nearest 0x4D8EA0 kind-7 candidate, the wait
// returns to ph0 and the order ends when none is left.
bool OrderSystem::execute_collect(Slot& s, Entity& e, Order& o,
                                  MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    if (!world_.grid || e.gang < 0 || e.gang >= kMaxGangs || o.dest_col == 0xFFFF)
        return true;
    // The exec steps once per person update (OrderSystem::tick's
    // person-update gate), so ph3's CrimeTime[7] timer is 166 updates, 332 ticks at speed
    // 1, the unit the tour planner prices it in (0x5679E0 case 7: CrimeTime[7] + 400 a
    // block, 48 a fine cell on foot, against city+0x86E8 = 12,000 = the week).
    // Bit 31 of the sweep scratch marks "a sweep of this order
    // already ran" (the area loop's later passes end silently).
    constexpr std::uint32_t kSweptOnce = 0x80000000u;
    // S34: after a dwell (kSweptOnce) ph3 leaves the walk out of the shop in the
    // wait word for ph1 (see ph3's end).
    std::uint16_t walk_out = 0;
    if (o.phase() == 0) {   // fresh sweep: clear stale slot scratch
        if (s.served_mask & kSweptOnce) walk_out = s.wait_ticks;
        s.served_mask &= kSweptOnce;
        s.wait_ticks = 0;
        s.scan_count = 0;
        // ph0 takes the nearest area candidate (0x4D8950 over
        // 0x4D8EA0 kind 7: a block of blob A, type 3/9, our racket, a
        // class-15 keeper, flags & (1|8|2) clear) as the sweep's cell.
        seed_area(o);
        std::uint16_t nc = 0, nr = 0;
        if (!o.area.empty() && nearest_area_cell(e, o, nc, nr, &movement, &rng)) {
            o.dest_col = nc;
            o.dest_row = nr;
        } else {
            // No candidate on any pass (0x4D8950 returns his own Pos, 0x4CD730
            // -> phase 4 -> the done bit): ends unserved and unreported.
            s.served_mask = 0;
            return true;
        }
    }
    std::uint32_t bx = o.dest_col / 5u, by = o.dest_row / 5u;

    // The serviceable set: inner-3x3 masters racketed by my gang (§4 sweep).
    const auto cell_at = [&](int sub) -> Cell* {
        return world_.grid->at_mutable(bx * 5 + static_cast<std::uint32_t>(sub / 5),
                                       by * 5 + static_cast<std::uint32_t>(sub % 5));
    };
    const auto serviceable = [&](int sub) -> Cell* {
        if ((s.served_mask >> sub) & 1u) return nullptr;
        Cell* c = cell_at(sub);
        if (!c || !c->is_business()) return nullptr;
        if (c->order_flags & 1) return nullptr;   // Served this week
        if (c->type != 3 && c->type != 9) return nullptr;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) return nullptr;
        if (c->racket_gang != e.gang) return nullptr;
        if (c->runner_gang == e.gang) return nullptr;   // never mulct our own
        const int a = sub / 5, b = sub % 5;
        if (a < 1 || a > 3 || b < 1 || b > 3) return nullptr;
        return c;
    };
    int next_sub = -1;
    for (int sub = 0; sub < 25 && next_sub < 0; ++sub)
        if (serviceable(sub)) next_sub = sub;

    // One counter of the ph3 pass; returns false when the till came up
    // short (the v38 speech flag).
    const auto serve = [&](Cell* c) -> bool {
        const CellOccupier occ = cell_occupier(*c, entities);
        const int res = (static_cast<int>(c->occ_hostility[e.gang]) -
                         static_cast<int>(c->occ_fear[e.gang]) + 256) >> 1;
        // (lane ORD7): 0x4CD730 @0x4CDABF calls vt+0x114 = 0x626EE0 mode 1, which pays
        // the cell's stored DEMAND word +0x4E (this[39]) - written by the extort, Adjust
        // Protection 0x4C9820 and the stock load - not a recomputed fee. Level 0 pays $0.
        const int demand = static_cast<int>(c->biz_prot_demand);
        // The keeper arm also needs the 0x4DD1B0 check at the shop
        // (@0x4CDAAB); paid -> flags |= 1 (@0x4CDBC6), short -> |= 8, the
        // else arm -> |= 8 (the human status marker vt+0xA4 is unmodeled).
        // (L182): `occ class 15 && 0x5A4400(g) < 180 && 0x4DD1B0(cell)` - the reveal
        // rider (vt+0x94, the 28 / 30 mark) runs for every such keeper before the gate's own
        // result is read, whether or not the squad proceeds.
        if (occ.cls == 15 && res < 180) reveal_arrival(e, c->fine_col, c->fine_row);
        if (occ.cls == 15 && res < 180 &&
            squad_proceeds(e, o, c->fine_col, c->fine_row, entities)) {
            bool refused = false;
            long long take = 0;
            if (c->biz_till >= demand) {
                c->biz_till -= demand;
                e.till += demand;
                take += demand;
            } else {
                c->biz_backlog = static_cast<std::uint16_t>(
                    std::min<int>(65535, c->biz_backlog + demand));
                refused = true;
            }
            if (!refused && c->biz_backlog > 0 &&
                c->biz_till >= c->biz_backlog) {
                c->biz_till -= c->biz_backlog;
                e.till += c->biz_backlog;
                take += c->biz_backlog;
                c->biz_backlog = 0;
            }
            if (world_.telemetry) {
                if (refused)
                    world_.telemetry->count_collect_refusal();
                else
                    world_.telemetry->count_collect_serve(take);
            }
            if (refused) mark_local_refusal(world_, *c, e.gang);   // Y3: 0x4CD730
            else if (gang_is_local(world_, e.gang))
                set_gang_nibble(*c, e.gang, 0);   // Y3: 0x4CD730
            if (refused) {
                // The till-short arm (v21 < 0, 0x4CD730 ~l.191-213:
                // cell flags |= 8 + the human marker) books NO attitude -
                // the +16 (occupier vt+0x6C @0x4CDBEE) is the else arm's
                // alone; it only squeals: the crime files when the
                // keeper's +0x20 channel runs over 200 (0x4CD730 L202 @0x4CDB45;
                // Cell::occ_crime).
                c->order_flags |= 8;
                // S40: a filed crime marks the keeper for the gang (0x4CD730
                // @0x4CDB88: 0x5A4780 on the occupier after the filing).
                if (c->occ_crime[e.gang] > 200 && world_.justice &&
                    world_.justice->file_tipped_crime(
                        static_cast<int>(o.kind), entities, s.entity_index,
                        0, c->fine_col, c->fine_row, world_.grid, rng) != 0)
                    c->occ_tip_marks |=
                        static_cast<std::uint8_t>(1u << static_cast<unsigned>(e.gang));
                return false;
            }
            c->order_flags |= 1;
            return true;
        }
        c->order_flags |= 8;
        mark_local_refusal(world_, *c, e.gang);   // Y3: 0x4CD730
        // The else arm (a hot keeper at resistance >= 180, or a counter
        // without a class-15 keeper): refused outright, unserved; a live
        // occupier takes vt+0x6C(gang, 16) @0x4CDBEE — the keeper's
        // channel, the tag-30 gang host's OWN raw add on its book (the
        // GangCommand reading). Vt+0x6C is thunk 0x401942 =
        // 0x5A2B10 in every occupier class's vtable (0x780118 / 0x77EF60 /
        // 0x77E848 / 0x781878 / 0x77EC80 / 0x782568 / 0x781428 / 0x7803C0), and
        // @0x4CDBEC `mov ecx, edi` is the occupier ITSELF, so a stationed
        // tag-28 front's person +0x18[g] takes the +16 as well (no class, alive
        // or gang test on the add). vt+0x58 (0x61FBE0) already kept an
        // occupier of the collecting gang out of this cell (serviceable).
        if (occ.cls == 15) {
            const int h = static_cast<int>(c->occ_hostility[e.gang]) + 16;
            c->occ_hostility[e.gang] =
                static_cast<std::uint8_t>(h > 255 ? 255 : h);
        } else if (occ.cls == 28 && c->runner_entity > 0 &&
                   c->runner_entity <= entities.size() &&
                   entities.all()[c->runner_entity - 1].gang != e.gang) {
            person_add_hostility(entities.all_mutable()[c->runner_entity - 1],
                                 e.gang, 16);
        } else if (occ.cls == 30 && world_.gangs) {
            gang_hostility_raw_add(*world_.gangs, occ.gang, e.gang, 16,
                                   "collector refused");
        }
        return true;   // the else arm leaves the speech flag alone
    };

    switch (o.phase()) {
        case 0: {
            if (next_sub < 0) {
                // The candidate itself is serviceable, so this is the no-candidate end
                // (0x4CD730): silent, the order is done. (Retail files no failure line.)
                s.served_mask = 0;
                return true;
            }
            // S34 (C16.3 / S34): ph0 walks to the block's door. A
            // building target (0x6064C0) moves R+0x14 to its door point
            // (0x607530 = CivilianDirector::gang_door: the first side with a door
            // onto pavement, the point just outside it); 0x4C5810 pushes the walk
            // (a GoTo leg, 0x568870 / 0x564060) and R+0x14 goes back to the
            // business cell. The exec is idle while the walk runs (Person_Tick
            // 0x4C3DD0 calls it on an empty goal stack only). A target that is no
            // building is walked to itself. Recode reduction: with no door point
            // the walk takes the door cell every approach leg walks to
            // (door_distance). The old leg stopped within 2 cells of the target.
            int dc = o.dest_col, dr = o.dest_row, dsx = 48, dsy = 48;
            const Cell* tc = world_.grid->at(o.dest_col, o.dest_row);
            const bool building = tc && tc->type >= 1 && tc->type <= 13;
            if (building) {
                CivilianDirector::DoorPoint d;
                if (world_.civilians &&
                    world_.civilians->gang_door(o.dest_col, o.dest_row, e.gang, movement, rng, d)) {
                    dc = d.col;
                    dr = d.row;
                    dsx = d.sub_x;
                    dsy = d.sub_y;
                } else if (door_distance(movement, o.dest_col, o.dest_row, &dc, &dr) < 0) {
                    dc = o.dest_col;
                    dr = o.dest_row;
                }
            }
            s.chase_col = static_cast<std::uint16_t>(dc);
            s.chase_row = static_cast<std::uint16_t>(dr);
            o.dest_sub_x = static_cast<std::int8_t>(dsx);   // the door point's subs
            o.dest_sub_y = static_cast<std::int8_t>(dsy);
            s.leg_active = false;
            s.scan_count = 0;          // ph1: the walk not yet issued
            s.wait_ticks = walk_out;   // ph1 first walks him out of the last shop
            o.set_phase(1);
            return false;
        }
        case 1: {
            // S34: retail's walk starts on the last business cell (C16: the
            // runner walks back out through its door), the walk's
            // own start arm (MovementSystem). A tour with no cell left ends at ph0 inside.
            if (waiting(s.wait_ticks)) return false;
            // Round 12: 0x4CD730 L67 (phase 0) reads vt+0xD0 before the walk L80, whose
            // 0x4C5810 copies it to the men; L94 (phase 1) once it is spent, before 0x609F40.
            if (s.scan_count == 0) {
                if (!gate_ph0(s, e, o)) return false;   // LABEL_10: Stop(1, 0)
                s.scan_count = 1;
                if (e.fine_col != s.chase_col || e.fine_row != s.chase_row) {
                    movement.ensure_agent(s.entity_index);
                    if (movement.order_goto(s.entity_index, s.chase_col, s.chase_row)) {
                        movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
                        s.leg_active = true;
                        gate_copy(s, e, o, s.chase_col, s.chase_row);
                    }
                    return false;
                }
            }
            // ph1: the walk is spent. 0x609F40 (thunk 0x4046A6): the door was
            // reached; then 0x4C56E0(0) walks him onto the business cell R+0x14
            // and ph2. A walk that gave up does not end the order: the
            // arrival test failing sends 0x4CD730 back to phase 0 (
            // 0x405420 -> 0x411E80 on order+0x28 is a no-op, the bit was already
            // set) and ph0 picks again with 0x4D8950's spiral from where he
            // stands; no done bit, no Msg_OrderFailed.
            if (s.leg_active && !movement.goto_done(s.entity_index)) return false;
            if (!gate_ph1(s, e, o)) return false;
            if (s.leg_active && !movement.goto_arrived(s.entity_index)) {
                s.leg_active = false;
                o.set_phase(0);
                return false;
            }
            s.leg_active = false;
            movement.cancel_goto(s.entity_index);
            // 0x609F40 (L99), the site gate; failing sends the exec back to phase 0
            // (L103; the 0x411E80 call is a no-op OR, a bit 0x4D8EA0 case 7 already required)
            // and the next ph0 picks again. No flag, no bark. ph1 holds no 0x4DD1B0: the reveal
            // is ph3's per-keeper rider (L182).
            if (world_.civilians &&
                !world_.civilians->buy_site_gate(o.dest_col, o.dest_row, e.gang, movement, rng)) {
                s.scan_count = 0;
                s.wait_ticks = 0;
                o.set_phase(0);
                return false;
            }
            // the order's bit 8 (the card's Wait, kOrderNoDistract) cleared, then
            // 0x4DC130 holds him at the shop; the order resumes in phase 1 once released.
            if (o.flags & kOrderNoDistract) {
                o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderNoDistract);
                Order hold;
                hold.kind = OrderKind::GuardPosition;
                hold.flags = kOrderAutoIssued;
                hold.dest_col = e.fine_col;
                hold.dest_row = e.fine_row;
                if (telegram_order_reportable(o))
                    telegram_event(TelegramKind::OrderWaiting,
                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                   static_cast<std::uint8_t>(o.kind));
                s.q.preempt(hold);
                return false;
            }
            // 0x4C56E0(0): the walk onto the business cell.
            walk_in_4C56E0(s, o, movement, rng);
            s.wait_ticks = 0;
            o.set_phase(2);
            return false;
        }
        case 2:
            // ph2: one person update once the walk-in is spent (-> ph3, then
            // 0x665A90 on the target cell: no goal, C16's 809 of 809 calls).
            if (movement.goto_active(s.entity_index)) return false;
            // ph2 -> ph3 and 0x402DFB = 0x665A90(this, dest), the entry
            // resolver on the booked cell (REDUCTION as Extort's: the recode's walkers stand at
            // the door, the order position is the target the port reads).
            {
                Entity shop_pos;
                shop_pos.fine_col = o.dest_col;
                shop_pos.fine_row = o.dest_row;
                shop_pos.sub_x = o.dest_sub_x;
                shop_pos.sub_y = o.dest_sub_y;
                if (resolve_enter_building(s, e, o, shop_pos, entities, rng)) return true;
                if (!e.alive) return true;
            }
            s.scan_count = 0;   // ph3's first call serves
            o.set_phase(3);
            return false;
        case 3: {
            if (s.scan_count == 0) {
                // The one-pass serve (ph3's first tick), from the stand.
                bool all_paid = true;   // v38
                Cell* voiced = nullptr;
                for (int sub = 0; sub < 25; ++sub) {
                    Cell* c = serviceable(sub);
                    if (!c) continue;
                    if (!serve(c)) all_paid = false;
                    s.served_mask |= 1u << sub;
                    if (!voiced) voiced = c;
                }
                // One collector line per sweep (@0x4CDD07: OkWeak paid /
                // NotPaying when a till came up short), carried on the
                // exchange lane at the first counter served.
                if (voiced)
                    push_exchange(static_cast<std::uint32_t>(s.entity_index),
                                  o.kind, !all_paid, voiced->fine_col,
                                  voiced->fine_row);
                s.scan_count = 1;
                s.wait_ticks = static_cast<std::uint16_t>(
                    crime_time(OrderKind::CollectProtection, 166));
            }
            if (waiting(s.wait_ticks)) return false;
            // The CrimeTime[7] wait ran out -> ph0, the next
            // area candidate (none left -> done). S34: the wait word carries
            // the walk out of this shop to ph1 (the walk-in's distance).
            // He stands on the shop; ph1's walk starts with the leg out
            // through its door (0x564060's start arm), so no walk-out wait is kept.
            s.served_mask = kSweptOnce;
            s.scan_count = 0;
            s.wait_ticks = 0;
            o.set_phase(0);
            return false;
        }
        default:
            s.served_mask = 0;
            s.scan_count = 0;
            return true;
    }
}

// Watch/scout (0x0C kind 12 — goal dispatcher case 12 ->
// PersonGoal_WatchScoutStep 0x4CE760, Round-3): the scout
// works the destination BLOCK cell-by-cell behind a per-order visited
// plane (retail: the BitGrid inline at order+0x38 — per-ORDER bookkeeping,
// NOT gang grid D; recode: Slot::served_mask over the 25 block sub-cells,
// the same serialized executor scratch the collect sweep uses, so a
// mid-scout save round-trips through GOCS v13 unchanged). Per step:
//   Corrects (which read case 3 alone): ph0 takes the nearest
//   candidate (0x4D8950 over 0x4D8EA0: type 1..11, unknown to my gang, flags & 2
//   clear), routes to it, ph1 runs the door and danger checks (fail: flags |= 2,
//   next), ph2 enters, ph3 waits the CrimeTime[0xC] word (city+0x16F8 + 32 * kind)
//   and reveals:
//     * the walker's OWN cell, types 1..11;
//     * rival-HQ front-door spot check (0x4C63E0, called ONLY from this step):
//       the current block's centre master must be a TYPE-2 Building, the walker
//       must stand at its authored ANCHOR/front-door cell (the +0x56 tile record:
//       +86 == *a2 && +88 == a2[1], an exact match), and the gate is authored
//       PROMINENCE (+0x44) + stealth (+0xB0 "streetwise") > 60. Recode
//       adaptation: retail walkers stand ON the cell they entered (ph2's
//       vt+0x8C); the recode's cell-level walkability keeps scouts on pavement,
//       so the walker's position is the cell he came to (the order's position,
//       as case 2's reveal takes it). The old Chebyshev <= 1 widening of
//       the walker's own cell named an HQ to a scout who only worked a building
//       beside its front.
// The order completes when no candidate is left. The one draw is
// 0x609CF0's rand(0x13) % 4 in the candidate search (area_candidate case 0xC).
namespace {
constexpr std::uint16_t kWatchStepTicks = 120;
}  // namespace

bool OrderSystem::execute_explore(Slot& s, Entity& e, Order& o,
                                  MovementSystem& movement, EntityStore& entities,
                                  IRng& rng) {
    if (!world_.grid || e.gang < 0 || e.gang >= kMaxGangs || o.dest_col == 0xFFFF)
        return true;
    seed_area(o);
    // The block-centre HQ of the block of the cell the walker came to.
    const auto block_hq = [&]() -> Cell* {
        const std::uint32_t cc = (o.dest_col / 5u) * 5u + 2u;
        const std::uint32_t cr = (o.dest_row / 5u) * 5u + 2u;
        Cell* bc = world_.grid->at_mutable(cc, cr);
        if (bc && (bc->master_col != 0xFFFF || bc->master_row != 0xFFFF))
            bc = world_.grid->at_mutable(bc->master_col, bc->master_row);
        if (bc && (bc->type == 2 || bc->type == 4) && bc->premises &&
            bc->premises->tile_col != 0xFFFF)
            return bc;
        return nullptr;
    };
    // The reveal pair of one expired dwell (0x4CE760 case 3).
    const auto watch_reveals = [&]() {
        // Own cell (GetType(cellAt(pos)) in 1..11) with the
        // occupier-identity rider (a scouted building names its installed runner
        // to the scout's gang). Retail shows nothing on a reveal.
        if (world_.grid)
            mark_occupier_identity(
                reveal_cell_to_gang(*world_.grid, e.fine_col, e.fine_row, e.gang), e.gang);
        // Rival-HQ front-door check (0x4C63E0): the walker stands on the HQ's
        // front cell itself (+0x56 / +0x58 == his position, the cell he came to).
        Cell* bc = block_hq();
        if (!bc) return;
        if (o.dest_col == bc->premises->tile_col && o.dest_row == bc->premises->tile_row) {
            if (static_cast<int>(bc->premises->suspicion) +
                    static_cast<int>(e.stealth) > 60) {
                bc->known_mask |= static_cast<std::uint8_t>(
                    1u << static_cast<unsigned>(e.gang));
            } else if (bc->premises->owner_gang >= 0) {
                // Retail's visited plane (order+0x38, 0x405420 at the end of case
                // 3) stops him re-walking to this door for the rest of the order.
                s.served_mask |= 1u << static_cast<unsigned>(bc->premises->owner_gang & (kMaxGangs - 1));
            }
        }
    };
    switch (o.phase()) {
        case 0:
            s.served_mask = 0;   // fresh plane (order+0x38 ctor)
            s.wait_ticks = 0;
            s.leg_active = false;
            o.set_phase(1);
            return false;
        case 1: {
            // Indoor scouts step out via the pavement ring first (the civilian
            // director's exit model, same snippet as the walk-family executor:
            // chase_target cannot path from an unwalkable start cell).
            // S39: unless the door scan finds the building's door,
            // which the walk's plan leaves by (MovementSystem::door_start).
            if (!movement.walkable(e.fine_col, e.fine_row) &&
                !movement.door_start(e.fine_col, e.fine_row)) {
                bool out = false;
                for (int radius = 1; radius <= 2 && !out; ++radius) {
                    for (int dy = -radius; dy <= radius && !out; ++dy) {
                        for (int dx = -radius; dx <= radius && !out; ++dx) {
                            const int mm = std::max(dx < 0 ? -dx : dx,
                                                    dy < 0 ? -dy : dy);
                            if (mm != radius) continue;
                            if (!movement.walkable(e.fine_col + dx,
                                                   e.fine_row + dy))
                                continue;
                            e.fine_col =
                                static_cast<std::uint16_t>(e.fine_col + dx);
                            e.fine_row =
                                static_cast<std::uint16_t>(e.fine_row + dy);
                            e.sub_x = 48;
                            e.sub_y = 48;
                            out = true;
                        }
                    }
                }
                if (!out) {
                    // A scout sealed at the start reveals NOTHING:
                    // report instead of claiming completion (retail's exec
                    // re-plans forever and never completes; the failure line is
                    // the recode's honest non-wedge wire).
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
            }
            // ph0: dest := the nearest candidate (0x4D8950 over 0x4D8EA0 kind 0xC:
            // an unknown building of the area); none -> ph4, done.
            // The search passes the scout's movement and the exec's rng, so
            // case 0xC's 0x609CF0 takes its rand(0x13) % 4 on every cell past its front gate.
            std::uint16_t nc = 0, nr = 0;
            explore_skip_ = s.served_mask;
            const bool found = nearest_area_cell(e, o, nc, nr, &movement, &rng);
            explore_skip_ = 0;
            if (!found) {
                s.served_mask = 0;
                return true;
            }
            // 0x609F40: the door of a block-centre type-2 building is its front
            // tile (+0x56 / +0x58). A walker never stands in the HQ itself, so
            // only the check can name it.
            const Cell* tgt = world_.grid->at(nc, nr);
            if (tgt && (tgt->master_col != 0xFFFF || tgt->master_row != 0xFFFF))
                tgt = world_.grid->at(tgt->master_col, tgt->master_row);
            if (tgt && (tgt->type == 2 || tgt->type == 4) && tgt->premises &&
                tgt->premises->tile_col != 0xFFFF) {
                nc = tgt->premises->tile_col;
                nr = tgt->premises->tile_row;
            }
            o.dest_col = nc;
            o.dest_row = nr;
            s.leg_active = false;
            o.set_phase(2);
            return false;
        }
        case 2: {
            if (!travel_leg(s, e, o.dest_col, o.dest_row, movement, entities, rng))
                return false;
            // 0x4CE760 phase 1 tests no distance (the walk being spent is the arrival):
            // L88 0x609F40(gang) && 0x4DD1B0(dest). Fail: the cell at the man's OWN
            // position (this+4 / +6, L133), moved to its master, of type 1..11 gets
            // vt+0x88 | 2, and the search goes on. Retail's scout left outside on a
            // type-0 cell flags nothing and the next search takes the same building again (an
            // order that does not end, as retail; no guard). The 4 / 5 bark waits for
            // the..523 bark model.
            const bool site = !world_.civilians ||
                              world_.civilians->buy_site_gate(o.dest_col, o.dest_row, e.gang,
                                                              movement, rng);
            if (!site || !squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) {
                Cell* own = world_.grid->at_mutable(e.fine_col, e.fine_row);
                if (own && (own->master_col != 0xFFFF || own->master_row != 0xFFFF))
                    own = world_.grid->at_mutable(own->master_col, own->master_row);
                if (own && own->type >= 1 && own->type <= 11) own->order_flags |= 2;
                o.set_phase(1);
                return false;
            }
            // The recode cannot stand in a building, so the walker's own cell of
            // case 3 is the one he came to.
            if (world_.grid)
                mark_occupier_identity(
                    reveal_cell_to_gang(*world_.grid, o.dest_col, o.dest_row, e.gang), e.gang);
            s.wait_ticks = static_cast<std::uint16_t>(
                crime_time(OrderKind::Explore, kWatchStepTicks));   // goal+8 reload
            o.set_phase(3);
            return false;
        }
        case 3:
            if (waiting(s.wait_ticks)) return false;
            watch_reveals();
            sim_log("knownness: scout g%d watch-step at %u,%u (stealth %u)",
                    e.gang, static_cast<unsigned>(e.fine_col),
                    static_cast<unsigned>(e.fine_row),
                    static_cast<unsigned>(e.stealth));
            o.set_phase(1);
            return false;
        default:
            s.served_mask = 0;
            return true;
    }
}

// Executor travel leg toward a (possibly sealed) building cell — the
// dispatch's shared walk/drive pattern (pavement-anchor resolve, indoor
// step-out, the ai_Person_BeginTravel 0x4BFE00 driving hook, then the walk).
// Returns TRUE when movement for this leg is over — standing within 1 cell
// (arrived) or the leg cannot progress (sealed target/start, no route, walk
// gave up); callers re-check the distance and fail honestly. FALSE = still
// walking or riding.
bool OrderSystem::travel_leg(Slot& s, Entity& e, std::uint16_t dc,
                             std::uint16_t dr, MovementSystem& movement,
                             EntityStore& entities, IRng& rng) {
    const int here = std::max(std::abs(static_cast<int>(dc) - e.fine_col),
                              std::abs(static_cast<int>(dr) - e.fine_row));
    // Round 12: this is the execs' 0x4C5810 (Explore 0x4CE760 L56 / L69 / L83, Extort
    // 0x4D0B10 L72 / L85 / L99, Recruit's no-target spot 0x4CF0A0 L416 / L440 - no phase-0
    // gate there). The phase-0 gate before the car decision and the walk, the copy after
    // either, the phase-1 gate once the walk is spent.
    const Order* go = s.q.current();
    const bool gate = go && exec_gate_applies(e, *go);
    const bool gate0 = gate && go->kind != OrderKind::Recruit;
    if (here <= 1) {
        if (gate && !gate_ph1(s, e, *go)) return false;
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        // (0x4DD1B0): a completed leg into the destination reveals
        // it to the walker's gang.
        reveal_arrival(e, dc, dr);
        return true;
    }
    // Built destinations are unwalkable: aim at the nearest pavement anchor.
    std::uint16_t wc = dc, wr = dr;
    if (!movement.walkable(dc, dr)) {
        bool found = false;
        for (int radius = 1; radius <= 2 && !found; ++radius)
            for (int dy = -radius; dy <= radius && !found; ++dy)
                for (int dx = -radius; dx <= radius && !found; ++dx) {
                    const int m = std::max(dx < 0 ? -dx : dx,
                                           dy < 0 ? -dy : dy);
                    if (m != radius) continue;
                    if (movement.walkable(dc + dx, dr + dy)) {
                        wc = static_cast<std::uint16_t>(dc + dx);
                        wr = static_cast<std::uint16_t>(dr + dy);
                        found = true;
                    }
                }
        if (!found) return true;   // sealed destination: give up
    }
    // Travel-mode decision (0x4BFE00): far legs ride a gang car; the walk
    // resumes from the parked position when the journey ends.
    if (gate0 && !s.leg_active && rest_gate(s) == 0 &&
        !(world_.driving && world_.driving->riding(s.entity_index)) && !gate_ph0(s, e, *go))
        return false;   // LABEL: Stop(1, 0), the order kept in its phase
    if (!s.leg_active && world_.driving) {
        if (world_.driving->riding(s.entity_index) &&
            !world_.driving->cancel_stale_fetch(s.entity_index, wc, wr,
                                                entities, movement))
            return false;   // committed ride / this leg's own fetch
        if (world_.driving->maybe_start_journey(entities, s.entity_index,
                                                wc, wr, movement)) {
            if (gate) gate_copy(s, e, *go, wc, wr, true);
            return false;
        }
    }
    if (!s.leg_active) {
        // Indoor start: step out via the pavement ring first (the civilian
        // director's exit model — same as the dispatch's business family).
        // S39: a building whose door the scan finds is left by that
        // door: the walk's plan sets him down at the door point (0x564060 -> 0x6071E0,
        // MovementSystem::door_start); the ring stays for a building with none.
        // (gaps1to1 r4 / r5): the door arm is walked (0x564060 L74's
        // 0x565120 to the door point, MovementSystem's exiting leg), no set-down. The ring
        // set-down for a building with no door is a REDUCTION (named): 0x564060 finds no door on
        // the start or its master (v7 = 0) and routes from inside the building, which
        // the recode's planner cannot (a capture of such a walker settles where he goes).
        if (!movement.walkable(e.fine_col, e.fine_row) &&
            !movement.door_start(e.fine_col, e.fine_row)) {
            bool out = false;
            for (int radius = 1; radius <= 2 && !out; ++radius)
                for (int dy = -radius; dy <= radius && !out; ++dy)
                    for (int dx = -radius; dx <= radius && !out; ++dx) {
                        const int mm = std::max(dx < 0 ? -dx : dx,
                                                dy < 0 ? -dy : dy);
                        if (mm != radius) continue;
                        if (!movement.walkable(e.fine_col + dx,
                                               e.fine_row + dy))
                            continue;
                        e.fine_col =
                            static_cast<std::uint16_t>(e.fine_col + dx);
                        e.fine_row =
                            static_cast<std::uint16_t>(e.fine_row + dy);
                        e.sub_x = 48;
                        e.sub_y = 48;
                        out = true;
                    }
            if (!out) return true;   // sealed start: give up
        }
        movement.ensure_agent(s.entity_index);
        // S39: the walk (0x4C5810 / 0x568870 -> 0x407068 = 0x564060) ends at a built
        // destination's door point when the scan finds it (walk_to_door); the car's
        // decision above keeps the ring anchor (CHOICE).
        int gc = wc, gr = wr;
        walk_to_door(movement, dc, dr, gc, gr);
        if (!movement.order_goto(s.entity_index, gc, gr))
            return true;   // no agent/route: give up
        // (lane gaps1to1 r5): this walk is the walk arm of 0x4C5810 (
        // 0x401B5E, vt+0xC8, vt+0x80) in Explore 0x4CE760 L69, Recruit 0x4CF0A0 L426, Extort
        // 0x4D0B10 L85 and Export 0x4CB340 L172: the head holds the order with the walk on top,
        // so his vt+0x80 follows the copies (0x4C5810).
        s.leg_active = true;
        if (gate) gate_copy(s, e, *go, gc, gr);
        if (!movement.goto_done(s.entity_index) || walk_parents(s.entity_index)[0])
            (void)rng.next_u32();
        return false;
    }
    if (movement.goto_done(s.entity_index)) {
        if (gate && !gate_ph1(s, e, *go)) return false;   // the walk stays spent
        s.leg_active = false;
        if (movement.goto_arrived(s.entity_index)) reveal_arrival(e, wc, wr);
        return true;   // arrived — or the walk gave up; caller re-checks
    }
    return false;
}

// Recruit (0x0F, exec 0x4CF0A0 — the / adjudication; the prior
// "CombatAtDestination" port is dead, the retail body holds no combat).
// Retail machine: with a person target (OTGT+24/+28), tail the target and
// make the OFFER — refusal gate `fear_of_gang (content_get_gang_fear
// 0x5A2AB0) + (gang member ? loyalty(+0x9C) : 0) >= recruiter(+0x80)/2 +
// 128`, NoRecruit barks (67/68) + Msg_OrderFailed on refusal; acceptance
// (OkNormal 49-51) pool-inserts (gang+0x27C with the 5->2 MRU trim) and
// re-factions the target. Destination form (case 3): at the staged
// building, offer to up to FIVE tag-26/27/29 civilians (faction 15) — a
// hire writes MY faction into their +0x84, moves them off the city
// "up for recruitment" list (+0x124) into my pool, and bumps the order's
// hired counter; case 4 (@0x4CFF84-@0x4CFFBD) then waits +8 := CrimeTime[15]
// (city+0x16F8 + 32 * kind) down by the tickScale byte +0x16D8, clears the
// dest's bit in the order's area (0x40200E = 0x411EC0 on +0x28) and goes back
// to phase 0, whose 0x4D8950 takes the next area cell or ends the order: the
// area arm below. (lane gaps1to1):
// no "forever" loop - every live order is seeded an area at issue (seed_area),
// so the one-sweep arm at the end is a fixture path (no recruit list / no
// area). Every gang's hires go on its
// +0x27C list (S23 the AI's, for the weekly hire; the human's, for his
// hire screen); the join arms below are for a gang past slot 3 only. The
// +0x80 recruiter byte is his Intelligence. The targeted poach's
// refusal reads the target's own +0x18 hostility (below); the join
// (no list, fixtures) debits the +0x518 AI budget like ai_recruit.
// The join stands in for the pool insert AND the
// weekly hire 0x6D7080 makes from that pool, and every such hire goes
// through the register 0x6D8D10: gang into +0x84 (L26), the 0x460A20 quote
// (L32, thunk 0x404A16) and +0x7E := +0x9A (L34). So the join stamps the
// register's pair, demand = the quote and wage = demand, for a free man and
// a poached one alike. (It drew 24 + 8 * rand(4) for a wage-0 man and kept
// the demand at 0: the first weekly reset 0x460300 raised the
// demand to the quote, and the man, paid a quarter to two thirds of it,
// lost 8 to 32 loyalty a week and walked out with his till.) Not stamped here: the
// register's home and gun stock add.
static void stamp_hire_register(Entity& t, int wage_percent) {
    t.age_base = 100;   // S25: L33 (@0x6D8D8B) +0x9D := 100; the joins stamp joined_week
    t.wage_demand = static_cast<std::uint16_t>(wage_quote(t, wage_percent));
    t.wage = t.wage_demand;
}

bool OrderSystem::execute_recruit(Slot& s, Entity& e, Order& o,
                                  MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    if (e.gang < 0 || !world_.gangs ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size()) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    const int my_gang = e.gang;
    const int gate = static_cast<int>(e.intelligence) / 2 + 128;   // +0x80
    // S23: an AI gang's accepted man goes on its +0x27C list, the people
    // up for recruitment (0x4CF0A0; his faction bits L862), and joins
    // only when the weekly hire 0x6D7080 takes him (World::ai_recruit), which culls the list
    // and hires under its cap and three clauses. The Recruit order is the list's only
    // writer. 0x4CF0A0 has no human arm, so the human's man
    // goes on the human's list too and waits for the hire screen (cmd 15 / 16 / 26 / 47,
    // World::hire_listed) or the next Begin, which frees him (0x6D6860 @0x6D6A28). The
    // recode joined him at once.
    std::vector<std::uint32_t>* list =
        (world_.recruit_lists && my_gang >= 0 && my_gang < kMaxGangs)
            ? &(*world_.recruit_lists)[static_cast<std::size_t>(my_gang)]
            : nullptr;
    // His faction bits are the recruiter's once listed, so no other gang's sweep (faction
    // 15 only, L602) and no second offer of mine takes him.
    // S26: a man the sweep accepts leaves the city's reserve city+0x124 (0x4CF0A0;
    // the AI's listing and the human's join). The person arm does not touch it.
    const auto unreserve = [&](std::uint32_t i1) {
        if (!world_.reserve_list || i1 == 0) return;
        auto& r = *world_.reserve_list;
        r.erase(std::remove(r.begin(), r.end(), i1), r.end());
    };
    const auto listed = [&](std::uint32_t i1) {
        if (!world_.recruit_lists) return false;
        for (const auto& l : all_gangs(*world_.recruit_lists))
            if (std::find(l.begin(), l.end(), i1) != l.end()) return true;
        return false;
    };

    // ---- targeted poach (retail phase 0/1 with a person target) ----------
    if (o.target_index1 != 0 || o.target_id != 0) {
        std::uint32_t ti1 = 0;
        Entity* t = find_target(o, entities, &ti1);
        if (target_gone(t) || t->arrested || t->gang == my_gang) {
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        if (!chase_target(s, e, *t, movement, 1, true)) return false;   // pursuit
        if (t->aboard) return false;
        // 0x4CF0A0: Block = employer (+0x74) ? target +0x9C (loyalty) : 0;
        // refuse iff Block + 0x403468(my gang) >= recruiter +0x80 / 2 + 128, where 0x403468 =
        // 0x5A2AB0 runs on the TARGET (@0x4CF1C7-@0x4CF1D5): g < 4 ? target +0x18 + g : 0, his
        // own hostility toward my gang, not the cell's fear byte the recode read before.
        const bool employed = t->gang >= 0 && !t->no_employer;
        const int block = employed ? t->loyalty : 0;
        const int host = (my_gang >= 0 && my_gang < kMaxGangs)
                             ? t->attitude_hostility[static_cast<std::size_t>(my_gang)]
                             : 0;
        if (block + host >= gate) {
            // The offer refused (NoRecruit pair + Msg_OrderFailed arm). CHOICE: the recode's
            // refusal bark rides push_feedback, so the 0x40818E gate (gang != 15, flags & 0xA0)
            // is not applied here (it would also drop the always-local NoRecruit bark).
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        // The accepted offer, 0x4CF0A0 `+0x84 |= 0x100000;
        // &= ~0x200000`: he stays on his old gang's lists and walks out at its next reset
        // (World::run_weekly_crew_morale), and that release reads him as settled again
        // (L106 sets the bit first). No gang, employer or class test at
        // @0x4CF482-@0x4CF49D, so a free man takes the bit too; the rollover's resets clear it
        // (World::run_weekly_crew_morale, 0x460300 L209) before any hire can read it.
        // 0x4CF0A0 logs the man taken (0x438580) before the bit is set.
        log_dead(*t, ti1, true);
        t->leaving = true;
        t->settled = false;
        // GAPBOOK: the order is done in phase 2 (0x800); its record waits in the
        // head's +0x258 book for the rollover's report walk (0x49B700 case 0xF -> 0x4D0010).
        if (world_.recruit_wage_reports && my_gang >= 0 && my_gang < kMaxGangs && ti1 != 0)
            (*world_.recruit_wage_reports)[static_cast<std::size_t>(my_gang)].push_back(ti1);
        if (list) {   // S23, the list (once)
            if (ti1 != 0 && !listed(ti1)) list->push_back(ti1);
            sim_log("recruit: g%d listed tag-%u at (%u,%u)", my_gang, t->raw_tag,
                    t->fine_col, t->fine_row);
            recruit_offer_stands(s, e, ti1, movement, entities, rng);
            return true;
        }
        t->gang = my_gang;
        // The human's join stands for the old gang's reset release and the hire
        // at once (the reduction above), so the walk-out bit is spent here; `settled`
        // stays clear (L350; no hire path writes it) until his first reset with us.
        t->leaving = false;
        if (world_.week) t->joined_week = *world_.week + 1;
        stamp_hire_register(*t, world_.wage_percent);   // 0x6D8D10
        gd.ledger.ai_budget -= t->wage;
        sim_log("recruit: g%d poached tag-%u at (%u,%u) wage %u", my_gang,
                t->raw_tag, t->fine_col, t->fine_row, t->wage);
        recruit_offer_stands(s, e, ti1, movement, entities, rng);
        return true;
    }

    // ---- destination sweep ------------------------------------------------
    // The offer at a spot (retail ph3, up to five of the building's tag-26/27/29 free men);
    // returns how many took it.
    // S25: ph3 (0x4CF0A0, 0x4CFA01..) sweeps the occupant chain of the building
    // 0x402851 finds at the order's cell (vt+0x20 type 1..10, chain head +0x20, next
    // +0x14), not the cells around it: the recode's building is the cell's master. For each
    // tag-26 / 27 / 29 man with bits 15 the offer is refused when
    //  - his own attitude byte 0x5A2AB0(recruiter's gang) (+0x18 + g, the hostility the
    //    recode keeps) exceeds the recruiter's Intelligence +0x80 / 2 + 128;
    //  - he is a tag 29 whose vt+0x110 (top) exceeds (Constants[135] 40 + Intelligence) / 4
    //    (dword_902908);
    //  - otherwise his vt+0x10C (mean) exceeds 0x6D8B80(gang) + Constants[136] 36
    //    (dword_902728) or his top exceeds 0x6D8B80(gang) + Constants[137] 45 (dword_902AA8,).
    // The 3 x 3 cells and the cell's occupier fear the recode read instead listed men of
    // the businesses next door (an L5 hood beside an L6 cell, the 26 / 27s beside a hood
    // cell) and none of these refusals. The chain is walked newest placement first (EntityStore::chain_sort).
    const int k_int_add = static_cast<int>(
        data::constant_or(world_.constants, data::GameConstants::kRecruitIntelligenceAdd, 40));
    const int k_mean_add = static_cast<int>(
        data::constant_or(world_.constants, data::GameConstants::kRecruitSizeAddAvg, 36));
    const int k_top_add = static_cast<int>(
        data::constant_or(world_.constants, data::GameConstants::kRecruitSizeAddHigh, 45));
    const auto building_of = [&](int c, int r) -> long long {
        const Cell* cell = world_.grid ? world_.grid->at(static_cast<std::uint32_t>(c),
                                                         static_cast<std::uint32_t>(r))
                                       : nullptr;
        if (cell && (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF)) {
            c = cell->master_col;
            r = cell->master_row;
        }
        // A municipal building has no master word: its cells of one sub-kind in the block
        // are the one object (0x5C4A60's sibling rule).
        if (cell && cell->type == 8)
            return (1LL << 40) |
                   (static_cast<long long>(world_.grid->cell_index_of(*cell) / 25) << 8) |
                   static_cast<long long>(cell->civic_kind);
        return (static_cast<long long>(r) << 16) | static_cast<long long>(c);
    };
    const auto sweep = [&](std::uint16_t gc, std::uint16_t gr) {
        const long long site = building_of(gc, gr);
        const int strength = gang_list_strength_of(entities.all(), my_gang);
        int hired = 0;
        // no building there (vt+0x20 outside 1..10) and the sweep finds nobody.
        const Cell* spot = world_.grid ? world_.grid->at(gc, gr) : nullptr;
        if (spot && (spot->type < 1 || spot->type > 10)) return 0;
        auto& all = entities.all_mutable();
        // 0x4CF0A0 ph3 lists the first five of the dest cell's occupant chain
        // (f.570 @0x4CFA1A first, f.871 @0x4CFE51 `next && Block < 5`): newest placement first.
        std::vector<std::size_t> chain;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map())
                chain.push_back(i);
        entities.chain_sort(chain);
        for (const std::size_t i : chain) {
            if (hired >= 5) break;
            Entity& t = all[i];
            if (t.kind != EntityKind::Person || !t.alive || !t.on_map())
                continue;
            if (t.gang >= 0 || t.arrested || t.custody) continue;
            if (t.raw_tag != 26 && t.raw_tag != 27 && t.raw_tag != 29)
                continue;
            if (building_of(t.fine_col, t.fine_row) != site) continue;
            const auto i1 = static_cast<std::uint32_t>(i) + 1;
            if (listed(i1)) continue;              // S23: faction no longer 15
            const int host =
                (my_gang >= 0 && my_gang < kMaxGangs)
                    ? t.attitude_hostility[static_cast<std::size_t>(my_gang)]
                    : 0;
            if (host > gate) continue;             // L598: the offer refused
            const int top = person_stat_top(t);
            if (t.raw_tag == 29 && top > (k_int_add + static_cast<int>(e.intelligence)) / 4)
                continue;
            if (person_stat_mean(t) > strength + k_mean_add || top > strength + k_top_add)
                continue;
            if (list) {
                // S23, appended to my list; no wage and no budget read
                // here (0x6D7080's hire debits +0x518, L292).
                list->push_back(i1);
                unreserve(i1);
                ++hired;
                sim_log("recruit: g%d listed tag-%u at (%u,%u)", my_gang, t.raw_tag,
                        t.fine_col, t.fine_row);
                continue;
            }
            if (gd.ledger.ai_budget <= 0) break;   // hire budget spent
            unreserve(i1);
            t.gang = my_gang;
            if (world_.week) t.joined_week = *world_.week + 1;
            stamp_hire_register(t, world_.wage_percent);   // 0x6D8D10
            gd.ledger.ai_budget -= t.wage;
            ++hired;
            sim_log("recruit: g%d hired tag-%u at (%u,%u) wage %u",
                    my_gang, t.raw_tag, t.fine_col, t.fine_row, t.wage);
        }
        return hired;
    };
    // S24 (main, priority: the player report "sent out to
    // recruit at lots of places each week, no recruits"): the area form, every order with no
    // person (task 30's batch, ai_recruit_batch, the one-cell areas seed_area gives the
    // book's bookings). 0x4CF0A0's no-target arm:
    // - ph0: 0x4D8950 the nearest kind-15 cell of the area; none -> phase 5 and the
    //   done bit, no message; else the dest converted by 0x607530 when built and
    //   0x4C5810 (car or walk), phase 1.
    // - ph1, once the walk is spent - no distance is tested (0x564060's
    //   failure is dropped, the legs that were planned run, then the goal stack empties):
    //   0x609F40 (L461), a type 1..10 building, its occupier null / not class
    //   28-30 / of this gang, 0x4DD1B0 (L476). Any fail: the dest bit cleared
    //   and phase 0 with no wait. Pass: phase 2.
    // - ph2: phase 3, 0x665A90 the entry. ph3: the sweep (<= 5
    //   hires, the S25 gates), then phase 4 with +8 := CrimeTime[15]. ph4: the
    //   wait, then 0x411EC0 clears the dest bit (@0x4CFF97-@0x4CFF9A) and phase 0.
    // The arm never pushes Msg_OrderFailed. Remaining differences include the
    // 4 / 5 and OkNormal / NoRecruit barks
    // (L881, L899: the..523 bark model).
    if (list && !o.area.empty() && area_cell_kind(o)) {
        const auto next_site = [&]() {
            o.area.clear_bit(o.dest_col, o.dest_row);
            o.door_col = 0xFFFF;
            s.leg_active = false;
            o.set_phase(0);
            return false;
        };
        switch (o.phase()) {
            case 0: {
                std::uint16_t nc = 0, nr = 0;
                if (!nearest_area_cell(e, o, nc, nr, &movement, &rng)) {
                    o.set_phase(5);
                    return true;   // no candidate left, done, no message
                }
                o.dest_col = nc;
                o.dest_row = nr;
                o.door_col = 0xFFFF;   // a new site: 0x607530 converts it again
                s.leg_active = false;
                o.set_phase(1);
                // 0x4C5810 pushes the trip in phase 0. Leave the arrival
                // tests to the next person update even on a zero-length leg.
                (void)business_door_leg(s, e, o, movement, entities, rng, kLegSite, true);
                return false;
            }
            case 1: {
                // 0x4CF0A0 tests the site once, checks the occupier,
                // then tests danger. The entry route rolls its own door point.
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegSite);
                if (leg == 0) return false;          // travelling
                if (leg < 0) return next_site();     // -1 gate fail / -2 no building door
                const Cell* bc = world_.grid ? world_.grid->at(o.dest_col, o.dest_row) : nullptr;
                const Cell* bm = bc;
                if (bc && (bc->master_col != 0xFFFF || bc->master_row != 0xFFFF))
                    bm = world_.grid->at(bc->master_col, bc->master_row);
                if (!bm || bm->type < 1 || bm->type > 10) return next_site();
                const CellOccupier occ = cell_occupier(*bm, entities);
                if ((occ.cls == 28 || occ.cls == 30) && occ.gang != my_gang)
                    return next_site();
                if (!squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) return next_site();
                reveal_arrival(e, o.dest_col, o.dest_row);
                walk_in_crew_4C56E0(s, o, movement, entities, rng, 1);
                o.set_phase(2);
                return false;
            }
            case 2: {
                if (movement.goto_active(s.entity_index)) return false;
                o.set_phase(3);
                Entity shop_pos;
                shop_pos.fine_col = o.dest_col;
                shop_pos.fine_row = o.dest_row;
                shop_pos.sub_x = o.dest_sub_x;
                shop_pos.sub_y = o.dest_sub_y;
                if (resolve_enter_building(s, e, o, shop_pos, entities, rng)) return true;
                if (!e.alive) return true;
                return false;
            }
            case 3:
                (void)sweep(o.dest_col, o.dest_row);
                s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::Recruit, 166));
                o.set_phase(4);
                return false;
            case 4:
                if (waiting(s.wait_ticks)) return false;
                return next_site();   // ph4: L585 clears the dest bit, phase 0
            default:
                return true;
        }
    }
    const std::uint16_t gc = o.dest_col != 0xFFFF ? o.dest_col : s.anchor_col;
    const std::uint16_t gr = o.dest_row != 0xFFFF ? o.dest_row : s.anchor_row;
    switch (o.phase()) {
        case 0:
            if (!travel_leg(s, e, gc, gr, movement, entities, rng)) return false;
            if (!leg_reached(movement, s.entity_index, e, gc, gr, 1)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // spot unreachable: Msg_OrderFailed wire
            }
            o.set_phase(1);
            return false;
        default: {
            const int hired = sweep(gc, gr);
            // (the roll-anywhere "local pool" fallback that minted
            // hoods at ANY destination is retired — the free agents exist
            // only where the weekly supply 0x661160 stations them: gyms /
            // pool halls / docks / the Employment Exchange for hoods, the
            // Courthouse and law firms for lawyers, accountancies.)
            if (hired == 0) {
                // NoRecruit refusal pair; the plain order-failed report
                // (fixture path: no area, see the header).
                push_feedback(s.entity_index, o.kind, kRefusalNone);
            }
            return true;
        }
    }
}

// Export goods (0x1F, exec 0x4CB340). Retail's order carries nothing.
// The goods left the warehouse tile at the team commit (0x48FF60's export pass, 0x41D830
// family: the crates went on the gang ledger's delivery items with their trucks, bound for
// the nearer of the station and the docks), and the order only drives such a truck:
//   ph0: the tile (+0x14, 0x664D50) must be kind 6 (vt+0x20), else the failure bark and
//        Msg_OrderFailed; the man walks to it (0x401389), phase 1;
//   ph1: bark 20; kind 6 again, then 0x41FBD0 on the gang's ledger (city + 0x84A4 + 0x8C g):
//        every item whose `from` is the tile writes its `to` over +0x14 while no truck has been
//        found, the first live truck is taken (a later match's truck gets 0x618C50); the truck
//        goes in the man's car slot +0x154 (@0x4CB54B) with +0x54 |= 4 (@0x4CB551) and he drives
//        it to +0x14 (vt+0xE8 = 0x4C5940 @0x4CB558: the walk to the van, the car goal on it,
//        0x617010 errand 4 pops the van's wait node and drives it to its +0x12C), phase 2;
//   ph2 (when the car goal and the walk after it, 0x4C3DD0, are done): +0x54 &= ~4
//        (@0x4CB620), 0x618C50 (@0x4CB631, the route head popped), then 0x41FD70(truck)
//        (@0x4CB665): each item of that truck is counted (0x41E140) - booked: the truck is
//        released (item truck := 0, back on city+0x23C); refused: the item turns back (from / to
//        swapped, a stop near the old `from`); an item whose truck has no kind-3 head gets a
//        vt+0x38 step. The result is 0 when an item still names the truck: the failure bark and
//        the report; else bark 21. Either way the order is done. Phase 2 reads no position.
// While he drives, the van is stepped by 0x41DFA0 alone (it is on no list): its mounted arrival
// tells him (code 6, he gets out) and queues the kind-3 node; a 0x41DFA0 count before phase 2
// releases the van and calls him too (0x618BF0).
// The rollover's depot pass counts every item still on the ledger (0x41E260 head), so goods
// whose Export never ran are booked there all the same.
// CHOICE (named): no live truck at the tile: retail writes through a NULL truck (crash; OpenGOC
// GD1); here the order fails. The result compares game ids (+0x80, 0x610F50's serial): the same truck.
// (lane trucks r2, reproduced): the van goes into the man's car slot +0x154 (Entity::car_slot1)
// at @0x4CB54B and phase 2 reads it back from there (@0x4CB620 / @0x4CB63C); nothing restores his team
// car. Until the next deal (0x49C530) his travels 0x4C5810 board that slot: by then the van is a city
// van on +0x23C, which DrivingSystem::maybe_start_journey takes as retail does (class 12, no gang).
bool OrderSystem::execute_export(Slot& s, Entity& e, Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities, IRng& rng) {
    (void)rng;
    if (!world_.grid || !world_.gangs || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        o.dest_col == 0xFFFF) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    const auto kind6 = [&]() {
        const Cell* c = world_.grid->at(o.dest_col, o.dest_row);
        return c && c->type == 6;
    };
    auto& all = entities.all_mutable();
    switch (o.phase()) {
        case 0:
            if (!kind6()) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (!travel_leg(s, e, o.dest_col, o.dest_row, movement, entities, rng)) return false;
            if (!leg_reached(movement, s.entity_index, e, o.dest_col, o.dest_row, 1)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // the warehouse is out of reach
            }
            o.set_phase(1);
            return false;
        case 1: {
            if (!kind6()) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            // 0x41FBD0 (thunk 0x403A94) on the tile, out = &order +0x14.
            std::uint32_t truck1 = 0;
            const std::uint16_t tc = o.dest_col, tr = o.dest_row;
            for (SupplyContract& c : gd.depot.contracts) {
                if ((c.from_col & 0xFF) != (tc & 0xFF) || (c.from_row & 0xFF) != (tr & 0xFF))
                    continue;
                if (truck1 != 0) continue;   // 0x618C50 on its truck: nothing to pop
                truck1 = c.released ? 0 : c.truck1;
                if (fix_original_bugs_ && truck1 && truck1 <= all.size()) {
                    // . Leave the pickup address intact until the van is free.
                    const auto driver = all[truck1 - 1].driver_index1;
                    if (driver && driver != s.entity_index + 1) return false;
                }
                o.dest_col = c.col;
                o.dest_row = c.row;
            }
            if (truck1 == 0 || truck1 > all.size()) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // CHOICE: retail crashes here (GD1)
            }
            e.car_slot1 = truck1;   // @0x4CB54B mov [esi+154h], eax (never put back)
            sim_log("export: g%d takes truck %u at (%u,%u) for (%u,%u)", e.gang, truck1, tc, tr,
                    o.dest_col, o.dest_row);
            // +0x54 |= 4 and vt+0xE8 = 0x4C5940 (World::export_board_4C5940).
            if (world_.export_board) world_.export_board(s.entity_index, truck1, o.dest_col, o.dest_row);
            s.leg_active = false;
            o.set_phase(2);
            return false;
        }
        case 2: {
            // The car goal 0x4C5940 pushed, then the walk 0x4C3DD0 gives him at its end
            // (OrderSystem::adopt_post_ride_walk), sit above the order: it waits for both.
            if (world_.driving && world_.driving->riding(s.entity_index)) return false;
            if (s.leg_active) {
                if (!movement.goto_done(s.entity_index)) return false;
                s.leg_active = false;
            }
            const std::uint32_t car1 = e.car_slot1;   // @0x4CB620 mov eax, [esi+154h]
            if (fix_original_bugs_) e.car_slot1 = 0;   // Retire the temporary van slot
            // +0x54 &= ~4, 0x618C50 + 0x41FD70(truck) on the gang's ledger.
            bool still = false;
            if (car1 != 0 && world_.export_unload) {
                still = world_.export_unload(e.gang, car1);
            } else {
                for (SupplyContract& c : gd.depot.contracts) {   // no World (an OrderSystem rig)
                    if (c.released || c.truck1 != car1 || car1 == 0) continue;
                    if (goods_count(gd, static_cast<std::size_t>(e.gang), c, world_.grid,
                                    world_.econ)) {
                        c.released = true;
                    } else {
                        std::swap(c.from_col, c.col);
                        std::swap(c.from_row, c.row);
                    }
                }
                for (const SupplyContract& c : gd.depot.contracts)
                    if (!c.released && c.truck1 == car1 && car1 != 0) still = true;
            }
            sim_log("export: g%d unload of truck %u at (%u,%u): %s", e.gang, car1, o.dest_col,
                    o.dest_row, still ? "turned back" : "released");
            if (still || car1 == 0) push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        default:
            return true;
    }
}

// Buy premises (0x06 -> 0x4CC8F0 settle): treasury pays Order.money; the
// buyer person becomes the stationed runner (cell attach vtbl+0xAC). Closed
// premises: the GANG owns the shell, the buyer leaves (spec §1.1).
//
// The acceptance set is the SHARED settlement contract
// core::buy_target_class (city_grid.h) — the same predicate the stage gate
// runs, so a booked order always resolves here. Every refusal arm now
// reports: plain-fail feedback -> the tick watch's Msg_OrderFailed telegram
// ("%s order failed." 0x481290 — the retail failure surface; the gang-run
// case is retail's exec-level Msg_OrderFailed at 0x4CC470 ln 150-173, the
// funds/wrong-state cases are the sweep's fail-code report to the gang sink
// 0x6D9CA0). NOTHING returns silently any more.
void OrderSystem::settle_buy(std::size_t buyer_index, EntityStore& entities,
                             const Order& o) {
    if (!world_.grid || !world_.gangs) return;
    Entity& e = entities.all_mutable()[buyer_index];
    if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size())
        return;
    const auto fail = [&](const char* why) {
        sim_log("buy: g%d FAILED at (%u,%u) - %s", e.gang, o.dest_col,
                o.dest_row, why);
        push_feedback(static_cast<std::uint32_t>(buyer_index), o.kind,
                      kRefusalNone);
    };
    Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = world_.grid->at_mutable(c->master_col, c->master_row);
    if (!c) {
        fail("no cell");
        return;
    }
    const BuyTarget bt =
        buy_target_class(*world_.grid, o.dest_col, o.dest_row);
    if (bt == BuyTarget::No) {
        // 0x4CC8F0: a gang-run site (vt+0x68 != 15) returns 0 -> the
        // failure report. Any other cell the acceptance set does not name (L78 switch
        // default: types 5 / 8 / 10, a non-vacant ownerless 2 / 4, a church or orphanage)
        // returns 1 with nothing transferred or charged: a success that does nothing.
        if (c->runner_gang >= 0) fail("already gang-run");
        else sim_log("buy: g%d no-op at (%u,%u) - 0x4CC8F0 default arm", e.gang,
                     o.dest_col, o.dest_row);
        return;
    }
    // 0x4CC8F0's default arm a non-vacant Lot, types 2 / 4 / 5 / 8 / 10 /
    // 11, a church or orphanage, no cell: return 1, a success report with no store, no charge
    // and no news.
    if (bt == BuyTarget::Inert) {
        sim_log("buy: g%d (%u,%u) inert (0x4CC8F0 default arm)", e.gang, o.dest_col, o.dest_row);
        return;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    // Price: the booked Order.money when the card carried one, else the
    // retail quote for the branch (Property_QuoteOrderPrice 0x5271C0:
    // type-7 charity (band+15)*SetupCost/15, type-6 warehouse band arm;
    // business keeps the recode's standing 500 floor).
    // S21: an AI card pays its own word and nothing else. 0x4CC8F0 charges
    // a2+0x1C and the debrief 0x49B700 case 6 gates it on the
    // treasury reaching that word; task 6 / task 3 leave it 0 (0x566900 L28), so
    // the AI takes the shop for nothing. The quote fallback stays for the book's cards.
    const bool ai_card = (o.flags & kOrderAutoIssued) != 0;
    std::int32_t price = o.money;
    if (price <= 0 && !ai_card) {
        switch (bt) {
            case BuyTarget::Kitchen:
                price = world_.economy
                            ? world_.economy->quote_order_money(
                                  7, 0, c->land_value)
                            : 120;
                break;
            case BuyTarget::Warehouse:
                price = world_.economy
                            ? world_.economy->quote_order_money(
                                  6, 0, c->land_value)
                            : 1700;
                break;
            case BuyTarget::Lot:   // vt+0xE0 on a lot: 0x527530, 6 * ELC[band] / 5
                price = world_.economy ? world_.economy->quote_empty_land(c->land_value) : 48;
                break;
            default:
                price = 500;
                break;
        }
    }
    if (price < 0 || (price == 0 && !ai_card)) {
        fail("no price quote");
        return;
    }
    if (gd.cash < price) {   // sweep funds gate (0x49B700 ln 157-162)
        fail("not enough money");
        return;
    }
    gd.cash -= price;
    gd.ledger.setup_paid += price;   // +0x508 lane (0x4CC8F0)
    // A vacant cell (vt+0xDC, 0x4CC8F0 L78) takes the vacant arm: the
    // raze 0x557AF0, then vt+0xD8(1) and the command's install on the cell at the master's
    // position (World::buy_vacant). The occupied arms (types 3 / 9 / 6 / 7) install the man.
    // Reduction: without the World hooks the shell is hosted in place, as before.
    if (bt == BuyTarget::ClosedShell && world_.biz_ops) {
        const std::uint16_t mc = c->fine_col, mr = c->fine_row;
        world_.biz_ops->buy_vacant(mc, mr, e.gang);
        sim_log("buy: g%d bought vacant (%u,%u) for $%d", e.gang, mc, mr, price);
        return;
    }
    set_gang_host(*world_.grid, *c, e.gang);   // S36: the 0x525710 install arm's claim step
    // Installing our unit as the occupier reveals the cell to the
    // owning gang (the 28/31 install arm @00525F97).
    c->known_mask |=
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(e.gang & (kMaxGangs - 1)));
    // (1): 0x4CC8F0 (disasm 0x4CCB22-0x4CCB48) — buying a
    // Newspaper (kind 139, vt+0x12C == 0x8B) wins over the city+0x44 org
    // whose office (+0xCC/+0xCE) is this master cell: setHostility(g,
    // (u8)hostility(g) >> 1) and fear(g) -= 64 (clamped at 0). The key
    // compares org+0xCC/+0xCE with the master's +4/+5 fine col/row (§3 —
    // settled): stock offices are authored stale; only Scene3 x2 /
    // Scene10 x1 match, as in retail; a generated city's offices are the
    // step-18 scan (World::load_generated) and all match.
    if (c->biz_kind == 139 && world_.newspaper_orgs) {
        const int g = e.gang & (kMaxGangs - 1);
        const ReporterPatrol* rp = world_.reporters;
        for (std::size_t oi = 0; oi < world_.newspaper_orgs->size(); ++oi) {
            NewspaperOrg& org = (*world_.newspaper_orgs)[oi];
            // The same list 0x660B70 culls (the Buy settles in the report walk too).
            if (rp && world_.grid && oi < rp->orgs().size() &&
                !ReporterPatrol::org_survives(rp->orgs()[oi], *world_.grid))
                continue;
            if (org.office_col != static_cast<std::int16_t>(c->fine_col) ||
                org.office_row != static_cast<std::int16_t>(c->fine_row))
                continue;
            const auto gi = static_cast<std::size_t>(g);
            org.hostility[gi] = static_cast<std::uint8_t>(org.hostility[gi] >> 1);
            const int f = static_cast<int>(org.fear[gi]) - 64;
            org.fear[gi] = static_cast<std::uint8_t>(f < 0 ? 0 : f);
            break;
        }
    }
    if (bt == BuyTarget::ClosedShell || bt == BuyTarget::Lot) {
        // Closed shell: gang-owned, no stationed runner; buyer walks away
        // (0x4CC8F0 ln 319-329 attaches the GANG object).
        c->runner_entity = 0;
    } else {
        unpost_displaced(entities.all_mutable(), c->runner_entity,
                         static_cast<std::uint32_t>(buyer_index) + 1,
                         world_.gangs);
        c->runner_entity = static_cast<std::uint32_t>(buyer_index) + 1;
        if (world_.runner_installed) world_.runner_installed();
        e.post_cleared = false;   // 0x4CC8F0 L276 / 0x525710 L649
        e.buy_posted = false;     // runner_entity now carries the post
        // The install (0x4CC8F0 0x525710 @) makes the cell his
        // home (+0x3E / +0x3F := the cell's +4 / +5), so his weekly 0x4C3AA0 banks to it.
        e.home_col = static_cast<std::uint8_t>(c->fine_col);
        e.home_row = static_cast<std::uint8_t>(c->fine_row);
        e.has_home = true;
    }
    sim_log("buy: g%d bought %s (%u,%u) for $%d%s", e.gang,
            bt == BuyTarget::Lot         ? "lot"
            : bt == BuyTarget::Kitchen   ? "soup kitchen"
            : bt == BuyTarget::Warehouse ? "warehouse"
            : bt == BuyTarget::ClosedShell ? "closed shell"
                                           : "business",
            c->fine_col, c->fine_row, price,
            bt == BuyTarget::ClosedShell ? " (no runner)" : "");
    // Only the business arm (types 3 / 9) books the news (0x4CC8F0 @0x4CCA6A -> 0x439050).
    if (bt == BuyTarget::Business) book_lot_news(13, *c, e.gang);
}

// (V4.1, C24.1): the rollover's settle of the AI Buys. Retail runs
// it inside each lieutenant's weekly 0x48E140, whose first call vt+0x160 = 0x49B700 walks
// (1) the members +0x1C0, each one's vt+0x160 = 0x4C7DE0 reporting his current order: case 6
// (@0x4C7EDB) settles through 0x4CC8F0 (thunk 0x408A44) when the order stands at phase 4 and
// the treasury +0x514 covers the order's +0x1C (else LABEL_7: the failed report);
// (2) the +0x258 book, whose case 6 (@0x49B8B5, ecx = the lieutenant) takes the same gate.
//The book is then emptied (0x48E140), and a man's own weekly
// 0x4C3AA0 deletes his order after the report.
// 0x49B700 walks +0x1C0 in append order before +0x258.
// L79 reports the lieutenant himself. A record's lieutenant is the
// buyer's +0xC0 (own_team_link: a buyer on no team books nothing, as
// 0x4C5D70 @0x4C5E7C skips the hand-off); a record whose lieutenant is gone is dropped (his
// weekly no longer runs). The settle is settle_buy (its funds gate is the +0x514 >= +0x1C test).
// The human's Buys take the same walk (C24.4 saw g0's 0x48E140); his men's
// weekly delete follows it (World::delete_human_week_orders).
// Retail +0xC0 is the man's own team link (SELLBOSS): the
// class-31 lieutenant books on himself, a team man on his lieutenant (the team join 0x48DE90 /
// 0x6DF710 write it; the recode's crew_leader_index1, which it keeps 0 for a lieutenant), and a
// man on no team, the command included, has none - as drop_weapon_stock reads it (0x6F8D70).
std::uint32_t OrderSystem::own_team_link(std::uint32_t index1) const {
    if (!world_.store) return 0;
    const auto& all = world_.store->all();
    if (index1 == 0 || index1 > all.size()) return 0;
    const Entity& e = all[index1 - 1];
    if (e.kind != EntityKind::Person) return 0;
    if (person_class(e, index1, world_.gang_command) == 31) return index1;
    return e.crew_leader_index1 <= all.size() ? e.crew_leader_index1 : 0;
}

// 0x4C5D70 @0x4C5E74-@0x4C5E83 `mov ecx, [esi+0C0h]; test ecx, ecx; jz`
// then 0x402040 (-> 0x495770, ecx = the +0xC0) with the order: the record waits on that
// lieutenant's +0x258 book for the rollover's 0x49B700 walk; with no +0xC0 nothing is booked
// and the order is still ended (vt+0x88 / the next order). Was: the crew head, else the
// buyer himself, so a man on no team still had his Buy / Donate settled.
// The same branch's flag gate, 0x4C5D70: `0x20 && (!0x80 || 0x8000)` before
// the +0xC0 test (handback_at_order_end). A Buy / Donate with no schedule bit books nothing.
bool OrderSystem::book_at_order_end(std::uint32_t self1, const Order& o, const char* what) {
    if (!handback_at_order_end(o.flags)) {
        sim_log("%s book: #%u's order has flags %#x: no 0x495770 (0x4C5D70 L62-L76)", what,
                self1, static_cast<unsigned>(o.flags));
        return false;
    }
    return book_on_team(self1, o, what);
}

void OrderSystem::order_end_handback(std::size_t person, OrderKind kind, std::uint32_t flags) {
    if (handback_at_order_end(flags)) order_target_handback(person, kind);
}

bool OrderSystem::book_on_team(std::uint32_t self1, const Order& o, const char* what) {
    const std::uint32_t link = own_team_link(self1);
    if (link == 0) {
        sim_log("%s book: buyer #%u has no team link (+0xC0): not booked (0x4C5D70 @0x4C5E7C)",
                what, self1);
        return false;
    }
    BuyBookEntry b;
    b.settler_index1 = link;
    b.buyer_index1 = self1;
    b.order = o;
    buy_book_.push_back(b);
    return true;
}

void OrderSystem::settle_week_buys(EntityStore& entities, const std::vector<std::size_t>& visit) {
    auto& all = entities.all_mutable();
    // +0x1C0 order is local to a team. Preserve the gang's outer list
    // order, using the same fallback as run_weekly_takings_reports for
    // detached rows that only the entity store still represents.
    std::vector<Slot*> walk;
    std::vector<std::vector<std::size_t>> members(all.size());
    std::vector<bool> seen(all.size());
    const auto append = [&](Slot* s) {
        if (!s || s->entity_index >= all.size() || seen[s->entity_index]) return;
        seen[s->entity_index] = true;
        const auto leader = all[s->entity_index].crew_leader_index1;
        if (leader && leader <= all.size() && leader != s->entity_index + 1)
            members[leader - 1].push_back(walk.size());
        walk.push_back(s);
    };
    for (const auto i : visit) append(slot_for(i));
    for (Slot& s : slots_) append(&s);
    for (const auto& positions : members) {
        if (positions.size() < 2) continue;
        std::vector<Slot*> team;
        for (const auto pos : positions) team.push_back(walk[pos]);
        std::stable_sort(team.begin(), team.end(), [&](const Slot* a, const Slot* b) {
            return all[a->entity_index].team_head_seq < all[b->entity_index].team_head_seq;
        });
        for (std::size_t k = 0; k < positions.size(); ++k) walk[positions[k]] = team[k];
    }
    const auto funded = [&](const Entity& e, const Order& o) {   // +0x514 >= +0x1C
        return world_.gangs && static_cast<std::size_t>(e.gang) < world_.gangs->size() &&
               (*world_.gangs)[static_cast<std::size_t>(e.gang)].cash >= o.money;
    };
    // The settle's answer (v4 / v10 / v11): false once it reported a failure for the man.
    const auto went_well = [&](std::size_t man, std::size_t mark) {
        for (std::size_t f = mark; f < feedback_.size(); ++f)
            if (feedback_[f].entity_index == man && feedback_[f].reason == kRefusalNone) return false;
        return true;
    };
    // 0x402EBE = 0x6D9CA0: the page of Last Week's Orders, for a reported order.
    const auto file = [&](std::size_t reporter, const Order& o, std::uint8_t code) {
        if ((o.flags & kOrderReport) != 0)
            log_order_result(reporter, all[reporter], o.kind, o.dest_col, o.dest_row, code, {},
                             o.target_index1, &o.area, o.serial, true, order_terms(o));
    };
    const auto report_current = [&](Slot& s) {
        const Entity& e = all[s.entity_index];
        if (e.kind != EntityKind::Person || !e.alive || e.gang < 0) return;
        Order* o = s.q.current_mutable();
        if (!o) return;
        const Order settled = *o;
        const std::uint8_t v2 =
            e.arrested ? std::uint8_t{kResultArrested} : std::uint8_t{kResultOutOfTime};
        const std::size_t mark = feedback_.size();
        std::uint8_t code = v2;
        if (o->kind == OrderKind::BuyPremises && o->phase() == 4) {
            const bool funds = funded(e, settled);
            settle_buy(s.entity_index, entities, settled);
            if (funds)
                code = went_well(s.entity_index, mark) ? std::uint8_t{kResultCompleted}
                                                       : std::uint8_t{kResultFailed};
        } else if (o->kind == OrderKind::RunBusiness && o->phase() == 2 &&
                   (o->flags & kOrderDone) != 0) {
            settle_run(s.entity_index, entities, settled);   // 0x4C7DE0 case 2
            code = kResultCompleted;   // whatever 0x4CC360 did
        } else if (o->kind == OrderKind::SetUpBusiness && o->phase() == 2 &&
                   (o->flags & kOrderDone) != 0) {
            // 0x4C7DE0 case 9 (@0x4C7F3A): phase 2 and +0x514 >= +0x1C settle, else
            // LABEL_7, the plain failed report (0x402EBE with v2, no -7 voice).
            if (funded(e, settled)) {
                settle_setup(s.entity_index, entities, settled);
                if (went_well(s.entity_index, mark)) code = kResultCompleted;
            } else {
                sim_log("setup: g%d FAILED at (%u,%u) - treasury short at the rollover",
                        e.gang, settled.dest_col, settled.dest_row);
                push_feedback(static_cast<std::uint32_t>(s.entity_index), settled.kind,
                              kRefusalNone);
            }
        } else {
            return;
        }
        file(s.entity_index, settled, code);
        s.q.complete_current();   // 0x4C3AA0: the reported order is deleted
        s.leg_active = false;
        s.wait_ticks = 0;
    };
    // 0x48E140 -> 0x49B700: 0x401325 (0x4C7DE0)
    // reports the head himself after his men, BEFORE his +0x258 book.
    // Do not defer this team's book until every gang has reported.
    std::vector<BuyBookEntry> book;
    book.swap(buy_book_);
    for (Slot* slot : walk) {
        report_current(*slot);
        if (book.empty()) continue;
        const auto index = slot->entity_index;
        const auto& l = all[index];
        if (l.kind != EntityKind::Person || !l.alive || l.gang < 0) continue;
        for (const auto& b : book) {
            if (b.settler_index1 != index + 1) continue;
            if (b.order.kind == OrderKind::DeliverMoney) {
                if (b.order.phase() == 3) settle_deliver(all[index], entities, b.order);
                file(index, b.order, b.order.phase() == 3 ? std::uint8_t{kResultCompleted}
                                                          : std::uint8_t{kResultFailed});
            } else if (b.order.phase() == 4) {
                const bool funds = funded(l, b.order);
                const std::size_t mark = feedback_.size();
                settle_buy(index, entities, b.order);
                file(index, b.order, funds && went_well(index, mark) ? std::uint8_t{kResultCompleted}
                                                                     : std::uint8_t{kResultFailed});
            } else {
                file(index, b.order, kResultFailed);
            }
        }
    }
}

// Run business (0x02 -> 0x4CC360): manager swap on an ALREADY gang-run cell.
// The wrong-state arms (not a business any more / not our cell)
// report — retail 0x4CC070 carries the 0x40818E Msg_OrderFailed wire; the
// recode completed them as plain success with no manager installed.
void OrderSystem::settle_run(std::size_t runner_index, EntityStore& entities,
                             const Order& o) {
    if (!world_.grid) return;
    Entity& e = entities.all_mutable()[runner_index];
    const auto fail = [&](const char* why) {
        sim_log("run: g%d FAILED at (%u,%u) - %s", e.gang, o.dest_col,
                o.dest_row, why);
        push_feedback(static_cast<std::uint32_t>(runner_index), o.kind,
                      kRefusalNone);
    };
    Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = world_.grid->at_mutable(c->master_col, c->master_row);
    // 0x4CC360 installs the man (vt+0xAC) on any type 1..11 cell owned by his gang
    // (vt+0x58) whose occupier is class 28 or 30: a premises its gang owns and a warehouse /
    // soup kitchen it runs as well as a business (Assets' 0x4B5AF0 lists premises sites).
    // Reduced: a held Lot (type 1) or a type-4 / 5 / 8 / 10 / 11 cell is still refused.
    const bool premises_ours = c && c->premises && c->premises->ill_type <= 14 &&
                               c->premises->owner_gang == e.gang;
    if (!c || (!c->is_business() && c->type != 6 && c->type != 7 && !premises_ours)) {
        fail("not a business");
        return;
    }
    if (c->runner_gang != e.gang && !premises_ours) {   // only cells we already run
        e.post_cleared = true;   // 0x4CC360 L68, a cell his gang does not own
        fail("not our business");
        return;
    }
    // 0x4CC360 (@0x4CC3CC-@0x4CC44E) reads the owned cell's
    // occupier (vt+0xA8) and its class byte +0xA: 28 -> his +0x150 bit 0 clears and the man is
    // installed; 30 (the command: a runner-less gang cell, or the boss) -> installed; any other
    // class (a class-31 lieutenant) -> the man's +0x150 &= ~1 and NO install. The caller's
    // report is the plain success (0x49B700 case 2 / 0x4C7DE0 case 2: 0x402EBE(.., 1, ..)), so
    // the order ends quietly. CHOICE (kept): a raw-29 hood stands for the class-28
    // record, so he is swapped like one. A dead occupier's link is the recode's stale link: not
    // read as an occupier (CHOICE; retail's teardown of a dead man's cell is not ported here).
    if (c->runner_entity != 0 && c->runner_entity <= entities.all().size()) {
        const Entity& occ = entities.all()[c->runner_entity - 1];
        if (occ.kind == EntityKind::Person && occ.alive) {
            const int oc = person_class(occ, c->runner_entity, world_.gang_command);
            if (oc != 28 && oc != 29 && oc != kClassCommand) {
                e.post_cleared = true;   // 0x4CC360 @0x4CC44A-@0x4CC44E: +0x150 &= ~1
                sim_log("run: g%d (%u,%u) not taken - the occupier is class %d (0x4CC360)",
                        e.gang, o.dest_col, o.dest_row, oc);
                return;
            }
        }
    }
    unpost_displaced(entities.all_mutable(), c->runner_entity,
                     static_cast<std::uint32_t>(runner_index) + 1,
                     world_.gangs);
    const bool new_occupier = c->runner_entity != static_cast<std::uint32_t>(runner_index) + 1;
    c->runner_entity = static_cast<std::uint32_t>(runner_index) + 1;
    if (world_.runner_installed) world_.runner_installed();
    // 0x4CC360's vt+0xAC(man) = 0x525710's class-28 arm: the cell leaves the
    // old occupier's command list and joins his command's (the same object returns at once).
    // (lane simrest): the whole 0x525710 runs, not only the list move: the
    // nibbles and +0x3C, vt+0x9C (L575), the class-28 install arm (his
    // known bit, the block-centre reveal, the claim step, the racket follow-up) and the tail
    // vt+0xD8(0) / vt+0xBC(0) (@0x5261F2 / @0x526201). set_gang_host is that install.
    if (new_occupier && world_.grid) set_gang_host(*world_.grid, *c, e.gang);
    e.post_cleared = false;   // 0x4CC360 L42 (Run) / 0x525710 L649
    // The install's home bytes (0x525710 @): the cell, as at the Buy.
    e.home_col = static_cast<std::uint8_t>(c->fine_col);
    e.home_row = static_cast<std::uint8_t>(c->fine_row);
    e.has_home = true;
}

// Deliver/donate money (0x08 -> 0x4CE3A0 settle): treasury -> donations.
// (lane ORD7): 0x4CE3A0 (phase 3) touches no gang member. After the cash
// (+0x514 -= +28, +0x504 += it) it calms, for the donor g (+0x84 & 0x1F):
//  - the police chief, city[167] +0x48: hostility = 95 * get / 100 (0x5A2AB0 get /
//    vt+0x68 set);
//  - the mayor org, city[169] +0x48, when there is one: the same 95%;
//  - every newspaper org on city +0x44 and every person on its +0x7C staff list: 90%
//  - the 11 x 11 block window round the target: block land value +16 (cap 255),
//    and in each block's inner 3x3 (block +0x18, rows step 5) every cell of type 1..10
//    (vt+0x20; a part forwards it and the occupier vt+0xA8 to its master, 0x6B79A0 /
//    0x6B7880, so a business is visited once per inner cell it covers) whose occupier is
//    class 15 takes vt+0x6C(g, -30), class 24 takes vt+0x6C(g, -40) (0x5A2B10, saturating).
// Was: own members' suspicion x0.95, the judges' / attorneys' official_favor x0.90, all 25
// cells, any business not racketed by the donor, no chief, no press, no priests.
void OrderSystem::settle_deliver(Entity& e, EntityStore& entities,
                                 const Order& o) {
    if (!world_.gangs || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size())
        return;
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    // S30: an unset amount takes the quote both of retail's producers stamp (the order
    // page 0x5B8920 and the AI's Donate task 0x4B35F0 L48): 0x4038DC = 0x55EC80,
    // Economy::quote_corner_lot on the target cell's block land value (was a flat $500).
    std::int32_t amount = o.money;
    if (amount <= 0) {
        const Cell* dc = world_.grid ? world_.grid->at(o.dest_col, o.dest_row) : nullptr;
        amount = Economy::quote_corner_lot(dc ? dc->land_value : 0);
    }
    gd.cash -= amount;   // no funds check: donations may run the till negative
    // (the type-12 press record 0x438F60 is the exec's, at phase 3.)
    // +0x504 lane (donations book with protection/election spend — 05 §8.0;
    // rebooked from the invented purchases lane).
    gd.ledger.protection_paid += amount;
    const auto pct = [](std::uint8_t& b, int p) {
        b = static_cast<std::uint8_t>(static_cast<int>(b) * p / 100);
    };
    const auto add_sat = [](std::uint8_t& b, int d) {   // 0x5A2B10
        const int v = static_cast<int>(b) + d;
        b = static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
    };
    if (e.gang >= kMaxGangs) return;
    const auto dg = static_cast<std::size_t>(e.gang);
    if (world_.chief) pct(world_.chief->a[dg], 95);    // chief +0x48's hostility (+0x18)
    if (world_.mayor) pct(world_.mayor->hostility[dg], 95);
    // (0x4CE3A0): the city+0x44 list in order, each org's byte scaled 90 *
    // 0x5A2AB0 / 100 and then every entry of its +0x7C list the same way. The +0x7C staff ARE
    // the press walkers (0x6EFA50 @0x6EFB13-@0x6EFB19 appends each to org+0x7C; 0x6EF380
    // reads them from the file) - not a stand-in. The report walk runs after the
    // rollover's cull 0x660B70 (0x65FA00 L456), so an org the cull removes
    // (its cell no longer a type-3 kind-0x8B master) and its walkers take nothing: the same
    // test is applied here, the recode's sweep runs after the settle. No alive test: retail
    // calls vt+0x68 on every object still on the list.
    if (world_.newspaper_orgs) {
        const ReporterPatrol* rp = world_.reporters;
        for (std::size_t oi = 0; oi < world_.newspaper_orgs->size(); ++oi) {
            if (rp && world_.grid && oi < rp->orgs().size() &&
                !ReporterPatrol::org_survives(rp->orgs()[oi], *world_.grid))
                continue;
            pct((*world_.newspaper_orgs)[oi].hostility[dg], 90);
            if (!rp) continue;
            auto& all = entities.all_mutable();
            for (const ReporterPatrol::Walker& w : rp->walkers())
                if (w.org == oi && w.entity_index < all.size())
                    pct(all[w.entity_index].attitude_hostility[dg], 90);
        }
    }
    if (!world_.grid) return;
    const int bx0 = o.dest_col / 5, by0 = o.dest_row / 5;
    for (int by = by0 - 5; by <= by0 + 5; ++by) {
        for (int bx = bx0 - 5; bx <= bx0 + 5; ++bx) {
            if (bx < 0 || by < 0 ||
                bx >= static_cast<int>(world_.grid->width()) ||
                by >= static_cast<int>(world_.grid->height()))
                continue;
            // Block +0x68 land value: the recode keeps a copy on each of the block's cells.
            for (int sc = 0; sc < 5; ++sc)
                for (int sr = 0; sr < 5; ++sr) {
                    Cell* c = world_.grid->at_mutable(
                        static_cast<std::uint32_t>(bx * 5 + sc),
                        static_cast<std::uint32_t>(by * 5 + sr));
                    if (!c) continue;
                    const int lv = c->land_value + 16;
                    c->land_value = static_cast<std::uint8_t>(lv > 255 ? 255 : lv);
                }
            for (int sr = 1; sr <= 3; ++sr)
                for (int sc = 1; sc <= 3; ++sc) {
                    Cell* c = world_.grid->at_mutable(
                        static_cast<std::uint32_t>(bx * 5 + sc),
                        static_cast<std::uint32_t>(by * 5 + sr));
                    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                        c = world_.grid->at_mutable(c->master_col, c->master_row);
                    if (!c || c->type < 1 || c->type > 10) continue;
                    if (cell_occupier(*c, entities).cls == 15) {
                        add_sat(c->occ_hostility[dg], -30);
                        continue;
                    }
                    // Class 24: the recode keeps no priest occupier pointer on a cell; the
                    // priest whose Pos6 (+0x70 / +0x72) cell is this master stands for it.
                    for (Entity& p : entities.all_mutable()) {
                        if (p.kind != EntityKind::Building || p.raw_tag != 24 || !p.alive ||
                            p.anchor_col < 0 || p.anchor_row < 0)
                            continue;
                        const Cell* pc = world_.grid->at(static_cast<std::uint32_t>(p.anchor_col),
                                                         static_cast<std::uint32_t>(p.anchor_row));
                        if (pc && (pc->master_col != 0xFFFF || pc->master_row != 0xFFFF))
                            pc = world_.grid->at(pc->master_col, pc->master_row);
                        if (pc == c) {
                            add_sat(p.attitude_hostility[dg], -40);
                            break;
                        }
                    }
                }
        }
    }
}

// Set up business (0x09 -> 0x4CD2E0): mode 2 = illegal convert (premises
// install), mode 3 = legal build on a Lot; treasury-gated on Order.money.
// Every failure arm reports — retail 0x4CCEF0 carries the 0x40818E
// Msg_OrderFailed wire and the funds gate is the -7 refusal voice class;
// the recode completed a failed build as plain success (the "(void)ok"
// silent-partial the probe hunted).
void OrderSystem::settle_setup(std::size_t builder_index,
                               EntityStore& entities, const Order& o) {
    Entity& e = entities.all_mutable()[builder_index];
    if (!world_.biz_ops || !world_.gangs || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size()) {
        push_feedback(static_cast<std::uint32_t>(builder_index), o.kind,
                      kRefusalNone);
        return;
    }
    // (lane ORD7): the funds gate is the rollover report's (0x4C7DE0 case 9 /
    // 0x49B700 case 9, +0x514 >= +0x1C, settle_week_buys); 0x4CD2E0 itself has none.
    bool ok = false;
    if (o.setup_mode == 2) {
        // (2): 0x4CD2E0 case 2 hands the record's mode / kind to
        // 0x556110, which takes the Lot at the destination only (0 = fail),
        // and copies the front (+70) into the new premises cell.
        ok = world_.biz_ops->install_illegal(o.dest_col, o.dest_row, o.bkind, e.gang,
                                             o.money, o.front_col, o.front_row,
                                             builder_index);
    } else if (o.setup_mode == 6 || o.setup_mode == 7) {
        // S40: 0x556110 cases 6 / 7 take the kind inside its group
        // (case 6 reads only the first warehouse row; case 7 the charity row
        // grp5start + kind).
        ok = world_.biz_ops->build_civic(o.setup_mode, o.dest_col, o.dest_row, o.bkind,
                                         e.gang, o.money);
    } else if (o.setup_mode != 3) {
        // S40: 0x556110 switches on modes 2..7 only (@0x5561BD `sub eax, 2`, six
        // cases; 4 / 5 and anything past 7, mode 9 included, take the default arm,
        // return 0), so 0x4CD2E0 fails the settle (`if (!v7) return 0`).
        ok = false;
    } else {
        // Mode 3 (0x556110 case 3): the kind is the Economics row itself (U9,
        // modes 6 / 7 count inside their group and settle above).
        ok = world_.biz_ops->build_legal(o.dest_col, o.dest_row, o.bkind, e.gang, o.money);
    }
    if (!ok) {
        sim_log("setup: g%d FAILED at (%u,%u) - site refused the build",
                e.gang, o.dest_col, o.dest_row);
        push_feedback(static_cast<std::uint32_t>(builder_index), o.kind,
                      kRefusalNone);
    } else if (world_.grid) {
        // 0x439260.
        if (const Cell* sc = world_.grid->at(o.dest_col, o.dest_row))
            book_lot_news(14, *sc, e.gang);
    }
}

// The shared filter of the 0x439050 / 0x439260 producers: a type-3
// cell of kind (vt+0x12C, +0x54) {0x1F, 0x43, 0x44, 0x4F, 0x66, 0x67, 0x6E,
// 0x8B, 0x8E}, or a type-7 cell whose 0x55EBD0 sub-kind is 0.
void OrderSystem::book_lot_news(std::uint8_t type, const Cell& c, int gang) {
    bool keep = false;
    if (c.type == 3) {
        switch (c.biz_kind) {
            case 0x1F: case 0x43: case 0x44: case 0x4F: case 0x66:
            case 0x67: case 0x6E: case 0x8B: case 0x8E:
                keep = true;
                break;
            default:
                break;
        }
    } else if (c.type == 7 && world_.grid) {
        keep = world_.grid->charity_subkind(c.fine_col, c.fine_row) == 0;
    }
    if (!keep) return;
    NewsEvent ev;
    ev.type = type;
    ev.col = c.fine_col;
    ev.row = c.fine_row;
    ev.gang = static_cast<std::uint8_t>(gang);
    book_news_event(ev);
}

// (The single-shot collect_block_sweep was superseded by execute_collect —
// the 0x4CD730 phase machine walks the block cell by cell with Stop(160)
// pauses instead of draining the whole 3x3 at arrival.)

// Adjust protection (0x05, the lieutenant self-command 0x4C9820): instant.
// Stamps the per-gang block level byte over the order's area and re-stamps
// the racket demand (Protection x level / 2) on our racketed cells there.
// The area is the order's blob A, as retail walks it
// (04C/004C9820.txt: every city block, the ones set in the blob by
// 0x401CC1, block +121 + gang := the level). The recode ignored the blob and
// stamped the 3 x 3 blocks round dest / 5 with no test for an unset
// destination: the job card issues the order as retail does, destination
// unset and the picked blocks in the area, so 0xFFFF / 5 named block 13107,
// nothing was stamped and the order reported completed. An order that names
// one cell and no area has the 0x5B8DC0 one-block record of that cell
// (seed_area, at assign), and stamps that block.
// The demand (0x4C9820): the walk
// visits the block's cells at columns 1..3 x rows 0..3 only (block +20, three
// steps of 20 bytes over four cell pointers; corrects X1's row-major
// reading, the array is column-major, see below); a type 3 / 9 cell
// whose occupier (vt+0xA8) is a class-15 keeper and whose racket (vt+0xB0) is
// the order-giver's employer (+0x74) gets vt+0x138 := 50 * Protection
// (Economics +58) * level / 100, a SET (a lower level lowers it). The recode
// walked all 25 cells of ours, keeper or not, and only raised the demand. The
// occupier and racket ride the footprint master in the recode, so a cell is
// read through it (struck_business_master, as Bomb / Torch read theirs).
// The per-cell racket_level copy of the block byte (no retail counterpart:
// 0x4C9820 writes none) is still stamped on all of the block's cells of ours. It
// has no sim reader any more (the drift and the Extort demand read the block byte live, the
// weekly re-accrual is gone); it stays only as the cosmetic "(level N)" of the business
// popup (world_queries.cpp, the) so that line keeps following an Adjust.
void OrderSystem::apply_protection_level(Entity& e, const Order& o) {
    if (!world_.grid || e.gang < 0 || e.gang >= kMaxGangs) return;
    const int level = o.money >= 0 && o.money <= 4 ? o.money : 2;
    const int bw = static_cast<int>(world_.grid->width());
    const int bh = static_cast<int>(world_.grid->height());
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            if (!o.area.test(bx, by)) continue;
            auto* tiers = world_.grid->block_prot_levels_mutable(
                static_cast<std::uint32_t>(bx), static_cast<std::uint32_t>(by));
            if (tiers)
                (*tiers)[static_cast<std::size_t>(e.gang)] =
                    static_cast<std::uint8_t>(level);
            for (int sc = 0; sc < 5; ++sc)
                for (int sr = 0; sr < 5; ++sr) {
                    Cell* c = world_.grid->at_mutable(
                        static_cast<std::uint32_t>(bx * 5 + sc),
                        static_cast<std::uint32_t>(by * 5 + sr));
                    if (!c || c->racket_gang != e.gang) continue;
                    c->racket_level = static_cast<std::uint8_t>(level);
                }
            // The window is columns 1..3 x rows 0..3, column outer / row inner:
            // 0x4C9820 starts at block+20 (ptr index 5) and walks 4 pointers per step, three
            // steps of 20 bytes, and 0x664D50 indexes the block's array [(y%5) + 5*(x%5)]
            // (column-major), so a step of 4 bytes is the next ROW. (X1 read it row-major.)
            for (int col = 1; col <= 3; ++col)
                for (int row = 0; row <= 3; ++row) {
                    Cell* m = struck_business_master(
                        *world_.grid, static_cast<std::uint16_t>(bx * 5 + col),
                        static_cast<std::uint16_t>(by * 5 + row));
                    if (!m || m->racket_gang != e.gang) continue;
                    if (world_.store && cell_occupier(*m, *world_.store).cls != 15)
                        continue;
                    int protection = 20;
                    if (world_.econ && m->biz_kind < world_.econ->records.size())
                        protection = world_.econ->records[m->biz_kind].protection;
                    m->biz_prot_demand =
                        static_cast<std::uint32_t>(50 * protection * level / 100);
                }
        }
    }
}

// ---- crew and group squad orders -------
// byte_79D538[kind], the order's squad tier: the PickMember
// tier of the 0x48FF60 assembly and the 0x4DD1B0 override (tier 2 = no
// danger check).
int OrderSystem::order_tier(OrderKind k) {
    switch (static_cast<int>(k)) {
        case 0x07: case 0x11: case 0x12: case 0x13: case 0x16: case 0x1E:
            return 1;
        case 0x0E: case 0x14: case 0x15: case 0x17: case 0x18: case 0x19:
        case 0x1A: case 0x1B: case 0x1C: case 0x1F:
            return 2;
        default:
            return 0;
    }
}

// 0x4DE030 v24 = self[+0xB2] + Σ member[+0xB2] (the live members of the
// +0x114 list; @0x4DE0FA..0x4DE107).
int OrderSystem::squad_intimidation(const Entity& actor,
                                    const EntityStore& entities) {
    int v = actor.intimidation;
    const auto& all = entities.all();
    for (const std::uint32_t m1 : actor.squad)
        if (m1 > 0 && m1 <= all.size() && all[m1 - 1].alive)
            v += all[m1 - 1].intimidation;
    return v;
}

// 0x4C5F70 (gangster vt+0xD0; 04C/004C5F70.txt): 1 iff every +0x114 man is parked. A man with
// no order (+0x54), or an order of kind 4, passes (L33); any other order needs a top goal
// (0x4033EB, L35) that is a Stop with the wait byte +10 set (case 1), a Tail over
// one (case 6), a goal 0xC, or a goal 0xD with +8 == 0 and +12 == 7; a man with no top goal
// fails (LABEL_17). No life test.
// Step 1 (teamsched round 9): the gate reads the recode's goal state. The
// wait-byte Stop on top of a non-kind-4 order is, in the recode:
//  - a meeting walker whose walk is spent (kOrderMeetStop without kOrderMeetWalk; 0x4C3DD0
//    case 1's 0x565C30(1, 0) under 0x568870's walk);
//  - a posted Buy (phase 4, the done bit: 0x4CC470 @0x4CC8A4's 0x565C30(1, 0)) or a posted Run
//    Business / Set Up (phase 2, the done bit: 0x4CC070 LABEL_29 / 0x4CCEF0).
// Anything else on a non-kind-4 order fails: a walk on top (the squad copy's leg), a timed Stop
// (+10 = 0: the vacant Buy's 0x565C30(0, 500), the lead stop 0x565C30(0, n)) and an order
// with no goal. Goal 0xD is the bout record. REDUCTIONS (named): the Tail-over-Stop (case 6) and
// goal 0xC on a non-kind-4 order (the raid crew's 0x565790(0, 12000) hold, held by its escort
// here) have no recode member state and fail; the kidnap-captive clause is
// not modelled (the abduction record holds the captive). Was: kind 4 only.
bool OrderSystem::squad_gathered(const Entity& leader) const {
    for (const std::uint32_t m1 : leader.squad) {
        const Slot* ms = m1 > 0 ? slot_for(m1 - 1) : nullptr;
        if (!ms || !ms->q.has_current()) continue;
        const Order& o = *ms->q.current();
        if (o.kind == OrderKind::Stand) continue;
        // Case 0xD: a man whose fight is over (+8 == 0, +12 == 7) is parked, whether he stands or
        // lies beaten; one who still fights is not.
        if (const BoutRecord* r = bout_of(m1 - 1); r && r->top_is_13()) {
            if (r->opp1 == 0 && r->phase == 7) continue;
            return false;
        }
        if (ms->lead_stop != 0) return false;   // 0x565C30(0, n) on top: +10 = 0
        if ((o.flags & kOrderMeetStop) != 0 && (o.flags & kOrderMeetWalk) == 0) continue;
        const bool posted = (o.flags & kOrderDone) != 0 &&
                            ((o.kind == OrderKind::BuyPremises && o.phase() == 4) ||
                             ((o.kind == OrderKind::RunBusiness ||
                               o.kind == OrderKind::SetUpBusiness) &&
                              o.phase() == 2));
        if (posted && ms->wait_ticks == 0) continue;
        return false;
    }
    return true;
}

// 0x48FF60 member loop (@0x491305) + the 0x4D7B90 clone: each member joins
// the leader's +0x114 list, names him at +0xBC, and takes a copy of the
// leader's current order, which it runs goals-only (0x6F22D0, never the
// kind exec). A member already in a squad, the leader himself and dead or
// off-map persons are skipped (a short pool leaves the squad short —
// @0x4909F7, nothing aborts).
void OrderSystem::form_squad(std::size_t leader_index,
                             const std::vector<std::uint32_t>& members1,
                             EntityStore& entities) {
    auto& all = entities.all_mutable();
    if (leader_index >= all.size()) return;
    Slot* ls = slot_for(leader_index);
    if (!ls) return;
    const auto l1 = static_cast<std::uint32_t>(leader_index) + 1;
    for (const std::uint32_t m1 : members1) {
        if (m1 == 0 || m1 > all.size() || m1 == l1) continue;
        Entity& m = all[m1 - 1];
        Entity& L = all[leader_index];
        if (m.kind != EntityKind::Person || !m.on_map() || m.squad_leader1 != 0 ||
            !m.squad.empty() || !slot_for(m1 - 1))
            continue;
        if (std::find(L.squad.begin(), L.squad.end(), m1) != L.squad.end())
            continue;
        L.squad.push_back(m1);
        m.squad_leader1 = l1;
        link_head(all, m1 - 1, l1);   // @0x491362 writes +0xBC (the tail of his +0x114, 0x40385F)
    }
    all[leader_index].squad_released = false;
    ls->squad_gen = ls->q.generation();
    clone_to_squad(leader_index, entities);
}

// 0x4D7B90 (gangster vt+0xC8): every member gets a copy of the leader's
// current order (0x568CF0) re-rooted at its own position (0x565F00). The
// copy is auto-issued (no member report: the exec-begin Msg_OrderStarting
// rides the leader's exec only).
void OrderSystem::clone_to_squad(std::size_t leader_index,
                                 EntityStore& entities) {
    auto& all = entities.all_mutable();
    const Slot* ls = slot_for(leader_index);
    if (!ls || !ls->q.has_current() || leader_index >= all.size()) return;
    Order c = *ls->q.current();
    c.flags = static_cast<std::uint32_t>(
        (c.flags | kOrderAutoIssued | kOrderNoDistract) & ~(kOrderMeetStop | kOrderMeetWalk));
    c.set_phase(0);
    for (const std::uint32_t m1 : all[leader_index].squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& man = all[m1 - 1];
        // 0x4D7B90 L26 guards the order copy itself as well as the draws.
        if (!man.alive || man.custody || man.burning || man.falling) continue;
        // (the queue only; clear() would take him out of the squad.)
        // (lane DSP1): the copy goes over his own booked orders (a team row
        // man's records, booking.cpp dispatch_team_orders), which wait under it; an older
        // squad copy is replaced.
        if (Slot* ms = slot_for(m1 - 1)) {
            // 0x4D7B90 -> 0x568CF0. The held goals are replaced,
            // including a walk to a car and its goal 10. Scheduled records stay queued.
            const Entity& member = all[m1 - 1];
            if (live_store() == &entities && world_.driving && world_.boarding_movement &&
                member.alive && !member.custody && !member.burning && !member.falling) {
                IRng* stream = draw_rng_ ? draw_rng_ : world_.boarding_rng;
                if (stream)
                    world_.driving->copy_member_ride(entities, leader_index, m1 - 1,
                                                     *world_.boarding_movement, *stream);
                else if (!world_.driving->riding(leader_index))
                    world_.driving->end_ride(entities, m1 - 1, *world_.boarding_movement);
            }
            // P6: a man standing on a meeting's Stop (0x4C3DD0 case 1)
            // holds that record at +0x54; 0x4D7B90 copies the leader's order INTO his +0x54
            // (@0x4D7BD2: a new 0x70 only when he has none; 0x40145B = 0x568CF0 over it), so
            // the wait is overwritten, not queued; his pending stays as it was.
            if (ms->q.has_current() && (ms->q.current()->flags & kOrderMeetStop) != 0)
                ms->q.delete_current();
            // 0x568CF0 destroys the man's own goals first, goal 13 too: a man left lying
            // or standing after his fight (0x6F22D0 case 0xD) gets up with his leader's order.
            if (live_store() == &entities && world_.boarding_movement)
                bout_erase(m1 - 1, *world_.boarding_movement);
            drop_squad_copy(*ms);
            if (ms->q.has_current())
                ms->q.preempt(c);
            else
                ms->q.assign(c);
        }
        // Empty list (0x4C8A70): 0x6F65C0 returns without a
        // draw. The walk and pursuit copies draw at their own push below.
    }
}

OrderSystem::GatherView OrderSystem::gather_view(std::size_t entity_index) const {
    GatherView v;
    const Slot* s = slot_for(entity_index);
    if (!s) return v;
    const std::uint32_t gen = s->q.generation();
    if (s->gate_state != 0 && s->gate_gen == gen) v.gate_state = s->gate_state;
    if (s->copy_walk && s->copy_gen == gen) {
        v.copy_walk = true;
        v.copy_col = s->copy_col;
        v.copy_row = s->copy_row;
        v.copy_target1 = s->copy_target1;
    }
    if (s->gather_stop && s->gather_gen == gen) {
        v.gather_stop = true;
        v.gather_col = s->gather_col;
        v.gather_row = s->gather_row;
    }
    return v;
}

// Steps 2-4 (teamsched round 11; " round 11" has the
// per-exec map). The walk-family execs read the gate 0x4C5F70 (vt+0xD0) themselves: phase 0
// before the walk (0x4CB870 L212, 0x4CC070 L143, 0x4CC470 L55, 0x4CE040 L49, 0x4CCEF0 L186,
// 0x4CEB50 L83, 0x4CED60 L67), phase 1 before the arrival work (0x4CB870 L99, 0x4CC070 L63,
// 0x4CC470 L72, 0x4CE040 L66, 0x4CCEF0 L75, 0x4CEB50 L52, 0x4CED60 L58); a closed gate is
// LABEL_39's Stop(1, 0) and vt+0x80, the order staying in its phase. They share the recode's
// walk-family arm. The other execs keep hold_for_squad (REDUCTION, named).
// Round 12: the other execs read it too, each at the sites of " round 11"
// (gate_ph0 / gate_copy / gate_ph1 below, called from each exec). Round 13: Bribe, Intimidate,
// Kidnap and Export are on it too (hold_for_squad's hold, squad_released's gate and the old
// member walk are retired).
bool OrderSystem::exec_gate_kind(OrderKind k) {
    switch (k) {
        case OrderKind::GoTo: case OrderKind::RunBusiness: case OrderKind::BuyPremises:
        case OrderKind::DeliverMoney: case OrderKind::SetUpBusiness:
        case OrderKind::WorkAtBusiness: case OrderKind::ReturnToBase:
        case OrderKind::GuardLocation: case OrderKind::CollectProtection:
        case OrderKind::Explore: case OrderKind::Patrol: case OrderKind::Recruit:
        case OrderKind::ExtortBusiness: case OrderKind::Raid: case OrderKind::Ambush:
        case OrderKind::AssaultPerson: case OrderKind::BombBusiness:
        case OrderKind::KillPerson: case OrderKind::SmashUpBusiness:
        case OrderKind::TorchBusiness: case OrderKind::TailPerson:
        // Round 13: Bribe 0x4D0060, Intimidate 0x4D1200, Kidnap 0x4D45B0 and Export 0x4CB340
        // (the last copies the walk only: it reads no vt+0xD0, see gate_ph0 / gate_ph1).
        case OrderKind::BribePerson: case OrderKind::IntimidatePerson:
        case OrderKind::Kidnap: case OrderKind::ExportGoods:
            return true;
        default:
            return false;
    }
}

// The phase-0 site: vt+0xD0 before the exec's walk (0x4CBD00 L154, 0x4CD730 L67, 0x4CE760 L56,
// 0x4CEF70 L53, 0x4D0B10 L72, 0x4D2250 L79, 0x4D2840 L56, 0x4D6060 L120 / L252, 0x4D2950 L79 /
// L315, 0x4D6E40 L84 / L241, 0x4D3290 L78 / L283, 0x4D3AB0 L83 / L357, 0x4D4460 L36). Read only
// while no walk of this phase is out (a ride's walk after the car is the same walk).
bool OrderSystem::gate_ph0(Slot& s, const Entity& e, const Order& o) const {
    if (!exec_gate_applies(e, o) || o.kind == OrderKind::ExportGoods) return true;
    const std::uint8_t g = rest_gate(s);
    if (g == 1 || g == 4 || g == 5) return true;   // 5: a person arm past its phase 1
    return squad_gathered(e);
}

// The phase-1 site: vt+0xD0 once the walk is spent, before the arrival work (0x4CBD00 L79,
// 0x4CD730 L94, 0x4CE760 L83, 0x4CF0A0 L450, 0x4D0B10 L99, 0x4D2250 L94, 0x4D6060 L139 / L357,
// 0x4D2950 L88 / L354, 0x4D6E40 L103 / L330, 0x4D3290 L87 / L330, 0x4D3AB0 L92 / L403). Closed:
// the walk stays spent (state 2) and the exec is asked again at the next update; open: the
// phase's walk is over (state 0), so a later walk of the order reads phase 0 again.
bool OrderSystem::gate_ph1(Slot& s, const Entity& e, const Order& o) {
    if (!exec_gate_applies(e, o) || o.kind == OrderKind::ExportGoods) return true;
    if (!squad_gathered(e)) {
        s.gate_state = 2;
        s.gate_gen = s.q.generation();
        return false;
    }
    s.gate_state = 0;
    return true;
}

// 0x4C5810's vt+0xC8 after the walk (or 0x4D7B90 straight after a pursuit push: 0x4D4460 L69,
// 0x4D6060 L326, 0x4D6E40 L278): the order and its goals copied to each +0x114 man.
void OrderSystem::gate_copy(Slot& s, const Entity& e, const Order& o, int col, int row, bool ride,
                            std::uint32_t target1, int range) {
    if (!exec_gate_applies(e, o)) return;
    const std::uint8_t g = rest_gate(s);
    // 0x4C5810 returns directly from vt+0xE8. The actual
    // pedestrian list is copied after disembarkation (0x4C3DD0).
    if (g != 0 && !(g == 4 && !ride)) return;
    s.gate_state = ride ? 4 : 1;
    s.gate_gen = s.q.generation();
    if (ride) {
        // 0x4C5940 empties each man's goals (0x407FD1) before his goal 10: one who lies or
        // stands after his fight (goal 13) gets up and comes along.
        if (live_store() && world_.boarding_movement)
            for (const std::uint32_t m1 : e.squad)
                if (m1 != 0) bout_erase(m1 - 1, *world_.boarding_movement);
        return;
    }
    if (EntityStore* store = live_store())
        clone_walk_to_squad(s.entity_index, col, row, *store, target1, range);
}

// 0x4C5810 (T:0x401389, the exec's walk): 0x401B5E pushes the walk on the leader's goals, then
// vt+0xC8 = 0x4D7B90 copies his order into each +0x114 man's +0x54 with 0x568CF0, which copies
// the goal list too, and 0x4081BB = 0x565F00 re-roots the copied route at the man (vt+0x80).
// Each man walks to the leader's walk end; his goals spent, 0x6F22D0 parks him (squad_park).
void OrderSystem::clone_walk_to_squad(std::size_t leader_index, int col, int row,
                                      EntityStore& entities, std::uint32_t target1, int range) {
    const auto& all = entities.all();
    const Slot* ls = slot_for(leader_index);
    if (!ls || !ls->q.has_current() || leader_index >= all.size()) return;
    const OrderKind k = ls->q.current()->kind;
    std::optional<CivilianRouteArms> arms;
    if (copy_movement_ && world_.civilians) arms.emplace(*world_.civilians, *copy_movement_);
    const auto* scan = arms ? &*arms : nullptr;
    std::vector<MovementSystem::WorldGoal> goals;
    const bool pushed = !target1 && draw_rng_ && copy_movement_ && ls->leg_active &&
                        copy_movement_->pushed_goals(leader_index, all[leader_index],
                                                    *draw_rng_, scan, goals);
    if (pushed) copy_movement_->set_goals(leader_index, all[leader_index], goals, false);
    clone_to_squad(leader_index, entities);
    for (const std::uint32_t m1 : all[leader_index].squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& man = all[m1 - 1];
        if (!man.alive || man.custody || man.burning || man.falling) continue;
        Slot* ms = slot_for(m1 - 1);
        if (!ms || !ms->q.has_current() || ms->q.current()->kind != k ||
            (ms->q.current()->flags & kOrderAutoIssued) == 0)
            continue;
        ms->copy_walk = true;
        ms->copy_col = static_cast<std::uint16_t>(col);
        ms->copy_row = static_cast<std::uint16_t>(row);
        const auto& original = *ls->q.current();
        const bool converted = col == original.door_col && row == original.door_row;
        ms->copy_sx = converted ? original.door_sx : original.dest_sub_x;
        ms->copy_sy = converted ? original.door_sy : original.dest_sub_y;
        ms->copy_gen = ms->q.generation();
        ms->copy_target1 = target1;
        ms->copy_range = static_cast<std::uint8_t>(range);
        // 0x4D7B90: copy the order, re-root via 0x565F00,
        // then vt+0x80, before the next man. A pursuit has goal 6 even
        // before its first child walk (0x5DF4C0 L76).
        bool top = target1 != 0;
        if (pushed) {
            top = copy_movement_->copy_goals(m1 - 1, man, *draw_rng_, scan, goals,
                                             copy_movement_->running(leader_index));
            ms->leg_active = top;
            if (!top) ms->copy_walk = false;
        }
        if (draw_rng_ && top) (void)draw_rng_->next_u32();   // 0x5D7110 L86
    }
}

// 0x6F22D0 @0x6F61E8-@0x6F6256: a man whose order has no goals left and who has a gang (+0x74),
// a head (+0xBC) or +0xC0 gets Stop(1, 0) on the list, the order's kind byte := 4, vt+0x80.
// 0x4C5F70 L33 passes him (kind 4). The recode's kind 4 is the parking Stand over his own booked
// orders, the copy dropped.
void OrderSystem::squad_park(Slot& s, MovementSystem& movement) {
    movement.cancel_goto(s.entity_index);
    Order park;
    park.kind = OrderKind::Stand;
    park.flags = kOrderAutoIssued | kOrderNoDistract;
    drop_squad_copy(s);
    s.q.preempt(park);
    s.copy_walk = false;
}

// GuardPos 0x4CB0C0 (round 12: read in full, 04C/004CB0C0.txt, disasm @0x4CB0C0-
// @0x4CB33B). It reads no vt+0xD0 and makes no vt+0xC8 copy: it is not on the gate arm, but it
// hands the men their walks itself. Phase 0: +0x14 := his Pos6 (this+4), |= 0x10 when
// +0x150 & 0xC == 4; vt+0xF4 = 0x4E2550 (T:0x40604B; 0x606450 or 0x6064C0 under him and under
// each +0x114 man) true -> LABEL_29, phase 1 only. Else 0x60BE40 seeds a ring at the target,
// 0x609060 true -> 0x607E80 on it, else 0x608B00; he walks to the ring's next spot (0x407068 =
// 0x564060(.., 0, 0), vt+0x80), then each +0x114 man in list order (+0x11C cursor, +0x130 = 1:
// every man) has his goals emptied (0x407FD1, a new order when he has none) and walks to the
// ring's next spot (vt+0x80); phase 1. Phase 1 is the recode's stand (execute_guard).
// REDUCTIONS (named): the leader's spot is his order's destination (execute_guard walks to it);
// a ring cell passing 0x609060 with its quadrant shut takes 0x608B00's snap (spot_ring_snap) for
// 0x607E80's re-pick in the cell; the 0x10 bit (+0x150 & 0xC == 4) is not modelled.
void OrderSystem::guard_pos_phase0(Slot& s, Entity& e, Order& o, EntityStore& entities,
                                   MovementSystem& movement, IRng& rng) {
    o.set_phase(1);
    o.dest_col = e.fine_col;
    o.dest_row = e.fine_row;
    o.dest_sub_x = static_cast<std::int8_t>(e.sub_x);
    o.dest_sub_y = static_cast<std::int8_t>(e.sub_y);
    auto& all = entities.all_mutable();
    const auto stands = [&](const Entity& p) {
        return movement.quad_walkable(p.fine_col, p.fine_row, p.sub_x, p.sub_y) ||
               movement.building_cell(p.fine_col, p.fine_row);
    };
    bool held = stands(e);
    for (const std::uint32_t m1 : e.squad)
        if (m1 != 0 && m1 <= all.size() && !stands(all[m1 - 1])) held = false;
    if (held) return;   // LABEL_29
    MovementSystem::SpotRing ring;
    MovementSystem::spiral_seed(ring, e.fine_col, e.fine_row, e.sub_x, e.sub_y, rng);
    if (!movement.quad_walkable(ring.col, ring.row, ring.sx, ring.sy))
        movement.spot_ring_snap(ring, rng);
    int c = 0, r = 0, sx = 48, sy = 48;
    movement.spot_ring_next(ring, rng, c, r, sx, sy);
    o.dest_col = static_cast<std::uint16_t>(c);
    o.dest_row = static_cast<std::uint16_t>(r);
    o.dest_sub_x = static_cast<std::int8_t>(sx);
    o.dest_sub_y = static_cast<std::int8_t>(sy);
    s.leg_active = false;
    movement.cancel_goto(s.entity_index);
    if (e.squad.empty()) return;
    clone_to_squad(s.entity_index, entities);
    for (const std::uint32_t m1 : e.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        movement.spot_ring_next(ring, rng, c, r, sx, sy);
        Slot* ms = slot_for(m1 - 1);
        if (!ms || !ms->q.has_current()) continue;
        ms->copy_walk = true;
        ms->copy_target1 = 0;
        ms->copy_col = static_cast<std::uint16_t>(c);
        ms->copy_row = static_cast<std::uint16_t>(r);
        ms->copy_sx = static_cast<std::int8_t>(sx);
        ms->copy_sy = static_cast<std::int8_t>(sy);
        ms->copy_gen = ms->q.generation();
    }
}

// 0x4E2240 (thunk 0x404836; its only caller is the street dispatch 0x6DA6D0 L1244, after
// 0x4C8A70's copy). Read in full (04E/004E2240.txt, disasm @0x4E2240-@0x4E23ED):
//  - 0x40124E = 0x565C30(1, 0) on the leader's goals (@0x4E2269);
//  - 0x4080DF = 0x606450 on his Pos6: true -> the local ring 0x404AAC = 0x60BE40 seeded on it;
//    false -> his Pos6 snapped (0x40681B = 0x608B00 when the order's +0x14 is unset, else
//    0x4083F0 = 0x608140 towards it), the ring seeded there, and 0x407068 = 0x564060(his Pos6,
//    the ring's next spot 0x404656 = 0x60BAB0, 1, 0) over the Stop (@0x4E22E3); vt+0x80;
//  - each +0x114 man in list order: 0x40923C = 0x60ACF0 to the leader's Pos6 <= 96 (@0x4E2337)
//    -> Stop(1, 0) on his goals; else 0x564060 to the ring's next spot; vt+0x80.
// The leader's Stop ends through 0x4C3DD0's goal-1 arm once his vt+0xD0 holds.
// REDUCTIONS (named): a man's Stop over his copy is the parking Stand (both pass 0x4C5F70);
// the walks are cell goals (the recode's walker).
void OrderSystem::gather_4E2240(std::size_t leader_index, EntityStore& entities,
                                MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    Slot* ls = slot_for(leader_index);
    if (leader_index >= all.size() || !ls || !ls->q.has_current()) return;
    const Entity& L = all[leader_index];
    const Order lo = *ls->q.current();
    ls->gather_stop = true;
    ls->gather_gen = ls->q.generation();
    ls->gather_col = 0xFFFF;
    ls->gather_row = 0xFFFF;
    ls->gather_sx = ls->gather_sy = 48;
    int pc = L.fine_col, pr = L.fine_row, psx = L.sub_x, psy = L.sub_y;
    MovementSystem::SpotRing ring;
    if (movement.quad_walkable(pc, pr, psx, psy)) {
        MovementSystem::spiral_seed(ring, pc, pr, psx, psy, rng);
    } else {
        if (lo.dest_col == 0xFFFF) {
            MovementSystem::SpotRing v12;
            v12.col = pc;
            v12.row = pr;
            v12.sx = static_cast<std::int8_t>(psx);
            v12.sy = static_cast<std::int8_t>(psy);
            movement.spot_ring_snap(v12, rng);
            pc = v12.col;
            pr = v12.row;
            psx = v12.sx;
            psy = v12.sy;
        } else {
            movement.snap_toward(leader_index, pc, pr, psx, psy, lo.dest_col, lo.dest_row,
                                 lo.dest_sub_x, lo.dest_sub_y);
        }
        MovementSystem::spiral_seed(ring, pc, pr, psx, psy, rng);
        int c = 0, r = 0, sx = 48, sy = 48;
        movement.spot_ring_next(ring, rng, c, r, sx, sy);
        ls->gather_col = static_cast<std::uint16_t>(c);
        ls->gather_row = static_cast<std::uint16_t>(r);
        ls->gather_sx = static_cast<std::int8_t>(sx);
        ls->gather_sy = static_cast<std::int8_t>(sy);
    }
    for (const std::uint32_t m1 : L.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        Slot* ms = slot_for(m1 - 1);
        if (!ms) continue;
        const Entity& m = all[m1 - 1];
        const double dx = 96.0 * (m.fine_col - L.fine_col) + (m.sub_x - L.sub_x);
        const double dy = 96.0 * (m.fine_row - L.fine_row) + (m.sub_y - L.sub_y);
        if (static_cast<int>(std::sqrt(dx * dx + dy * dy)) <= 96) {
            squad_park(*ms, movement);
            continue;
        }
        int c = 0, r = 0, sx = 48, sy = 48;
        movement.spot_ring_next(ring, rng, c, r, sx, sy);
        if (!ms->q.has_current()) continue;
        ms->copy_walk = true;
        ms->copy_target1 = 0;
        ms->copy_col = static_cast<std::uint16_t>(c);
        ms->copy_row = static_cast<std::uint16_t>(r);
        ms->copy_sx = static_cast<std::int8_t>(sx);
        ms->copy_sy = static_cast<std::int8_t>(sy);
        ms->copy_gen = ms->q.generation();
    }
}

// Lane gapsquad: the gangster's vt+0xC0, 0x6F97A0 (gapsquad_6F97A0.txt): with an order of
// kind 24 (Assault, order +0x10 == 0x18) the line
// 0x407C1B(point, 0) and the distance 0x60ACF0 under 48; otherwise the line and the hit table
// 0x40416F(+0xC4 weapon, distance / 96) above 0. The recode's hit-table gate is the shoot
// goal's own (shoot_reach), so both men of a majority read the same rule.
bool OrderSystem::gang_can_shoot(const Entity& m, std::uint32_t m1, int col, int row, int sx,
                                 int sy) const {
    const bool line =
        !world_.grid || los_clear(*world_.grid, m.fine_col, m.fine_row, m.sub_x, m.sub_y, col,
                                  row, sx, sy);
    if (!line) return false;
    const Slot* ms = m1 > 0 ? slot_for(m1 - 1) : nullptr;
    const Order* mo = ms ? ms->q.current() : nullptr;
    if (mo && mo->kind == OrderKind::AssaultPerson) {
        const double dx = 96.0 * (col - m.fine_col) + (sx - m.sub_x);
        const double dy = 96.0 * (row - m.fine_row) + (sy - m.sub_y);
        return static_cast<int>(std::sqrt(dx * dx + dy * dy)) < 48;
    }
    // 4b: the hit table's band for his weapon above 0 (0x40416F = 0x5A80A0(+0xC4, px / 96)).
    if (!world_.combat)
        return range_cells(m.fine_col, m.fine_row, m.sub_x, m.sub_y, col, row, sx, sy) <= 7;
    return world_.combat->hit(fire_weapon_row(m.weapon),
                              range_cells(m.fine_col, m.fine_row, m.sub_x, m.sub_y, col, row, sx,
                                          sy)) > 0;
}

// Lane gapsquad: the tail goal's case-4 test for bits & 7 == 3 (0x5DF4C0, 0x5DE990
// the twin; pushed with a == 3 by the Kill exec 0x4D6E40 L249 / L251 and the Assault exec
// 0x4D6060 L260 / L298). The point is the target's, or for a class-17 / 19 man his +0x88 (the
// recode's squad_index1) and for a class 29 his +0xBC (head_index1), the target when that is
// none. The test is his vt+0xC4: for a gangster 0x4E1D30 (2026-12-06/gapsquad_4E1D30.txt):
// false unless his own vt+0xC0 holds; then yes = 1 (him), and
// every man of his +0x114 list whose +0xC4 weapon is 1 / 2 / 3 / 9 / 10 votes by his own
// vt+0xC0 (no life test, list order); true when no < yes.
bool OrderSystem::squad_strong_c4(const Entity& e, const Entity& target,
                                  const std::vector<Entity>& all) const {
    const Entity* at = &target;
    std::uint32_t via = 0;
    if (target.raw_tag == 17 || target.raw_tag == 19) via = target.squad_index1;   // +0x88
    else if (target.raw_tag == 29) via = target.head_index1;                       // +0xBC
    if (via != 0 && via <= all.size()) at = &all[via - 1];
    const std::uint32_t e1 = index1_in(e, all);
    if (!gang_can_shoot(e, e1, at->fine_col, at->fine_row, at->sub_x, at->sub_y)) return false;
    int yes = 1, no = 0;
    for (const std::uint32_t m1 : e.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& m = all[m1 - 1];
        if (!is_gun_code(m.weapon)) continue;
        if (gang_can_shoot(m, m1, at->fine_col, at->fine_row, at->sub_x, at->sub_y))
            ++yes;
        else
            ++no;
    }
    return no < yes;
}

// Lane gapsquad: 0x6E1350 (thunk 0x401131),
// the spot a released gangster walks home to: the command's HQ spot +0x2D0, then over the
// gang's premises list +0x1FC every premises whose +0x54 type is 10 (an office) at its cell
// (sub 48 / 48, the 0x606340 ctor) nearer to him (0x60ACF0, strict) than the best so far.
// left187: the list is World::ai_premises_view through the context (the +0x1FC order, which
// decides an exact tie: the earlier entry keeps it); a rig with no hook walks the owned premises
// masters in cell order. 0x6E1350 starts with all six HQ bytes.
static bool gang_base_spot(const OrderWorldContext& world, const GangDef& g, int gang,
                           const Entity& man, int& col, int& row, Order* point) {
    const CityGrid* grid = world.grid;
    const auto dist = [&](int c, int r, int sx = 48, int sy = 48) {
        const double dx = 96.0 * (c - man.fine_col) + (sx - man.sub_x);
        const double dy = 96.0 * (r - man.fine_row) + (sy - man.sub_y);
        return static_cast<int>(std::sqrt(dx * dx + dy * dy));
    };
    col = g.hq_col;
    row = g.hq_row;
    bool have = col >= 0 && row >= 0;
    int best = have ? dist(col, row, g.hq_sub_x, g.hq_sub_y) : INT_MAX;
    if (have && point) {
        point->dest_sub_x = g.hq_sub_x;
        point->dest_sub_y = g.hq_sub_y;
    }
    const auto visit = [&](const Cell& c) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return;
        if (!c.premises || c.premises->ill_type != 10 || c.premises->owner_gang != gang) return;
        const int d = dist(c.fine_col, c.fine_row);
        if (d < best) {
            best = d;
            col = c.fine_col;
            row = c.fine_row;
            have = true;
            if (point) point->dest_sub_x = point->dest_sub_y = 48;
        }
    };
    if (world.premises_list) {
        for (const Cell* c : world.premises_list(gang))
            if (c) visit(*c);
    } else if (grid) {
        for (const Cell& c : grid->cells()) visit(c);
    }
    return have;
}

bool OrderSystem::gang_base_of(const Entity& man, int& col, int& row, Order* point) const {
    if (!world_.gangs || man.gang < 0 || man.gang >= kMaxGangs ||
        static_cast<std::size_t>(man.gang) >= world_.gangs->size())
        return false;
    return gang_base_spot(world_, (*world_.gangs)[static_cast<std::size_t>(man.gang)], man.gang,
                          man, col, row, point);
}

void OrderSystem::drop_current(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s || !s->q.has_current()) return;
    // Lane squads r8: a police man's kind-3 copy of his squad's goal 3 ends parked
    // (0x516A70),
    // not popped.
    if ((s->q.current()->flags & (kOrderSquadCopy | kOrderPoliceShoot)) ==
        (kOrderSquadCopy | kOrderPoliceShoot)) {
        park_squad_copy(*s);
        return;
    }
    s->q.complete_current();
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->phase = 0;
}

void OrderSystem::release_held_gangster(std::size_t i, MovementSystem& movement,
                                        EntityStore& entities, bool men_68) {
    auto& all = entities.all_mutable();
    if (i >= all.size()) return;
    Entity& p = all[i];
    p.arrested = false;      // +0x84 &= ~0x80
    p.escort_officer = 0;    // +0xA4 := 0
    movement.set_controlled(i, false);
    // The Stop police_squad_take gave him (and his crew's men) is a goal of the held order: it ends
    // with the arrest, whatever his class (0x4DA9D0; the men's go under 0x4D7B90's copy).
    if (Slot* held = slot_for(i)) held->lead_stop = 0;
    const int cls = person_class(p, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    // CHOICE (named): the other classes keep the release as it was. 0x4DA9D0 is vt+0x138
    // and 0x4DCC30 vt+0xA0 of classes 28 / 31 only (OpenGOC's class map leads, the vtable reads
    // -GAPSQUAD); a hood's release path is not read here.
    if (cls != 28 && cls != 31) return;
    // 0x4DA9D0 0x4DCC30: every man of his +0x114 list (this[69]: the crew
    // list; not the live squad, round 9) loses bit 0x80; 0x4DCC30
    // also zeroes each man's +0x68 (a plain store: the record's vt+4 is not called, so the
    // record keeps listing him).
    for (const std::uint32_t m1 : crew_list(all, static_cast<std::uint32_t>(i) + 1)) {
        all[m1 - 1].arrested = false;
        if (men_68) all[m1 - 1].marker1 = 0;
        if (Slot* man = slot_for(m1 - 1)) man->lead_stop = 0;
    }
    Slot* s = slot_for(i);
    if (!s || p.gang < 0 || p.gang >= kMaxGangs || !world_.gangs ||
        static_cast<std::size_t>(p.gang) >= world_.gangs->size())
        return;
    // 0x4DA9D0 retypes his order in place (+0x10 := 16, +0x14 := the spot, goals
    // flushed by 0x407FD1); 0x4DCC30 deletes it and makes a new one (ctor 0x408003,
    // +0x10 := 16, +0x14 := the spot). The recode makes the new one for both (the in-place
    // retype keeps the old flag word, which a type-16 order does not read here); the booked
    // orders under it stay.
    Order rtb;
    rtb.kind = OrderKind::ReturnToBase;
    rtb.flags = kOrderAutoIssued;
    int bc = -1, br = -1;
    if (gang_base_spot(world_, (*world_.gangs)[static_cast<std::size_t>(p.gang)], p.gang,
                       p, bc, br, &rtb)) {
        rtb.dest_col = static_cast<std::uint16_t>(bc);
        rtb.dest_row = static_cast<std::uint16_t>(br);
    }
    movement.cancel_goto(i);
    s->lead_stop = 0;   // 0x4DA9D0 flushes the timed Stop too
    s->leg_active = false;
    if (Order* cur = s->q.current_mutable())
        *cur = rtb;
    else
        s->q.assign(rtb);
    // vt+0xC8 = 0x4D7B90: the squad takes a copy; then vt+0x80 starts it.
    clone_to_squad(i, entities);
}

// Round 12 (FG.22): 0x4DCC30 (vt+0xA0 of classes 28 / 31) with a held object,
// +0x68 (of 04D/004DCC30, @0x4DCC53-@0x4DCF50):
//  - bit 0x80 clear: with the record's +0x1C clear nothing; set, and an order (+0x54): when his
//    +0x150 & 0xC is 0 the order's goals are emptied (0x407FD1 on order+0x54), else the order is
//    deleted (its destructor, +0x54 := 0, nothing new).
//  - bit 0x80 set, record not done: no holder (+0xA4) -> nothing; the record's vt+0x14 (0x521F30,
//    lists A and B) on the holder true -> nothing; false -> the release below with 0x521E00 on
//    the record (done) after the record's vt+4(him).
//  - bit 0x80 set, record done: the release with vt+4(him) and no 0x521E00.
// The release is the no-holder arm's tail (bit 0x80 off, +0xA4 := 0, +0x68 := 0, each +0x114 man's
// bit and +0x68, the order deleted and a type-16 order home, vt+0xC8, vt+0x80).
// REDUCTIONS (named): a kidnapped man's marker and holder are the recode's stand-in for the
// victim's hold (0x4E13F0 sets neither +0xA4 nor +0x68 on a gang victim; FG.18), so an
// abduction's captive skips both held arms; the holder is escort_officer or held_by1 (the
// recode's +0xA4); a record's list B (the meeting's) is MeetingSystem's own, so only list A is
// tested. The flush is the recode's goal state: the walk, the leg and the Stop of goal 12.
void OrderSystem::held_object_4DCC30(std::size_t i, MovementSystem& movement,
                                     EntityStore& entities) {
    auto& all = entities.all_mutable();
    if (i >= all.size()) return;
    Entity& p = all[i];
    const std::uint32_t r = p.marker1;
    const auto& recs = movement.records();
    if (r == 0 || r > recs.size()) return;
    const bool done = recs[r - 1].done;
    const auto me1 = static_cast<std::uint32_t>(i) + 1;
    if (!p.arrested) {
        if (!done) return;
        Slot* s = slot_for(i);
        if (!s || !s->q.has_current()) return;   // @0x4DCF2A: no order, nothing
        if (p.week_order_mode == 0) {
            movement.cancel_goto(i);
            s->leg_active = false;
            s->chase_col = 0xFFFF;
            s->chase_row = 0xFFFF;
            s->stop12 = false;
            s->stop12_hold = false;
            s->stop12_crew = false;
            s->stop12_count = 0;
        } else {
            delete_current(i);
        }
        return;
    }
    for (const Abduction& a : abductions_)
        if (a.captive_index1 == me1) return;
    if (!done) {
        const std::uint32_t holder1 = p.escort_officer != 0 ? p.escort_officer : p.held_by1;
        if (holder1 == 0) return;
        const auto& people = recs[r - 1].people;
        if (std::find(people.begin(), people.end(), holder1) != people.end()) return;
        sim_log("upkeep: #%zu let go, his holder #%u (tag %u) is not on record %u (%zu on it) (0x4DCC30)", i, holder1 - 1,
                holder1 <= all.size() ? all[holder1 - 1].raw_tag : 0u, r, people.size());
        movement.record_remove(r, me1);
        movement.record_set_done(r);
    } else {
        sim_log("upkeep: #%zu let go, his record %u is done (holder #%u) (0x4DCC30)", i, r, p.escort_officer - 1);
        movement.record_remove(r, me1);
    }
    p.marker1 = 0;
    p.held_by1 = 0;
    p.held_standing = false;
    release_held_gangster(i, movement, entities, true);
}

// Round 9 (goal 12): 0x402DB0 = 0x565790(this = the order's goal list, a2 = mode, a3 =
// count, a4 = target): a 0x28 goal of type 12 (0x40515F(12)), +10 := mode, mode 0 -> +8 := count
// (mode 1 -> 0), +12 := target, appended as the list's new tail (+8), which runs first.
void OrderSystem::stop12_push(Slot& s, int count, std::uint32_t target1) {
    s.stop12 = true;
    s.stop12_hold = false;
    s.stop12_crew = false;
    s.stop12_gen = s.q.generation();
    s.stop12_count = static_cast<std::int16_t>(count);
    s.stop12_target1 = target1;
}

// 0x5D2740 case 0xC, one person update of the type-12 Stop:
//  - count (+8, a signed word) <= 0: the goal pops (0x4030D5, deleted), frame +15 := 0, his +0x68
//    leaves when it is a body marker (type 3: vt+4, +0x68 := 0), vt+0x80, and the update ends.
//  - frame +15 == 0 (an animation loop starts): face the target (0x407356 on target +4) and
//    draw 0x408D96(0x3E8) % 100: >= 10 action 2 (stand); 1..9 action 5; 0 action 4 when the
//    person id (+0x40) & 3 == 0, else 5; the row +89 := 0x4084C2(set +88, action).
//  - LABEL_656: +15 += the speed (city+0x16D8); a value >= the row's frame count at his facing
//    wraps to value % count; then +8 := count - speed (no floor).
// vt+0x80 (0x5D7110) on the pop: its head draw rand(0x296) and the stand of an empty goal list
// (REDUCTION, named: the rest of 0x5D7110 for the goal under it is not run here).
bool OrderSystem::stop12_update(Slot& s, Entity& e, MovementSystem& movement, IRng& rng) {
    if (s.stop12 && s.stop12_gen != s.q.generation()) s.stop12 = false;   // another order's
    if (!s.stop12) return false;
    const BoutTables t = bout_tables(movement);
    const int speed = tick_scale_;
    if (s.stop12_count <= 0) {
        if (s.stop12_hold && !s.stop12_crew)
            if (Order* held = s.q.current_mutable(); held && held->kind == OrderKind::GoTo)
                held->kind = OrderKind::Stand;   // empty goals, 0x516A70
        s.stop12 = false;
        s.stop12_hold = false;
        s.stop12_crew = false;
        s.stop12_count = 0;
        s.stop12_target1 = 0;
        e.frame = 0;
        if (e.marker1 != 0 && e.marker1 <= movement.records().size() &&
            movement.records()[e.marker1 - 1].mode == MovementSystem::kRecordBody) {
            movement.record_remove(e.marker1, static_cast<std::uint32_t>(s.entity_index) + 1);
            e.marker1 = 0;
        }
        (void)rng.next_u32();   // vt+0x80 0x5D7110: rand(0x296)
        e.action = 2;
        if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
        return true;
    }
    // The loop step (face + draw at frame 0, the frame, the count): round 10 shares
    // it with the civilians' joins (MovementSystem::stop12_loop).
    const auto& all = world_.store->all();
    const Entity* tg = s.stop12_target1 != 0 && s.stop12_target1 <= all.size()
                           ? &all[s.stop12_target1 - 1]
                           : nullptr;
    s.stop12_count = static_cast<std::int16_t>(movement.stop12_loop(e, s.stop12_count, tg, rng,
                                                                     speed));
    return true;
}

// Round 10 (goal 12, the holds): the held man's 0x402DB0(0, 12000, holder). Each of
// 0x4616D0 (vt+0x104, the arrest: for a class other than 30, the Stop L58), 0x462DB0
// (vt+0x130 of the classes 26 / 27 / 30, the Stop L51), 0x4E13F0 (vt+0x130 of 28 / 29 /
// 31: the answerer's Stop L73 / L117) and 0x4D9FB0 (vt+0x104 of 28, LABEL_102: the head,
// the Stop L462; each +0x114 man, the Stop L479) / 0x49A530 (class 31: L446 / L463) makes his order's kind byte +0x10 := 0 (a new 0x70 order 0x408003 when +0x54 is
// empty), empties its goals (0x407FD1 = 0x5631B0), pushes Stop(0, 12000, holder) and the walk to
// his spot over it (0x407068), then vt+0x80. So the Stop is the only goal of his order: it runs
// once the walk is over and holds his order until it pops (12000 at the speed, about a week of
// person updates). The suspended orders stay on +0x88.
void OrderSystem::hold_stop12(std::size_t entity_index, std::uint32_t holder1) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    // Lane gapmisc r10 (the kind byte): +0x10 := 0 on the current order, or a
    // new 0x70 order 0x408003 when +0x54 is empty, in place (no abort, no suspension: the order's
    // other fields and the +0x88 queue stay). With its goals emptied the Stop is its only goal; when
    // the Stop pops 0x516A70 parks the order (Stop(1, 0), kind := 4).
    // The active holder Stop owns kind zero (0x4616D0), so it
    // cannot reach the ordinary GoTo executor with its former destination.
    if (Order* c = s->q.current_mutable()) {
        c->kind = OrderKind::GoTo;
        c->flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals | kOrderDone);
        c->set_phase(0);
    } else {
        Order st;
        st.kind = OrderKind::GoTo;
        st.flags = kOrderAutoIssued;
        s->q.assign(st);
    }
    // 0x4D9FB0 replaces the old walk with the holder's
    // own Stop. While held he keeps his +114 link. On release the
    // parked order is no longer a copy of the leader's instruction,
    // even if he was boarding or walking under one before surrender.
    if (Order* held = s->q.current_mutable())
        held->flags &= ~static_cast<std::uint32_t>(kOrderAutoIssued | kOrderSquadCopy);
    s->phase = 0;
    s->kill_shot1 = ~std::uint32_t{0};       // his shoot goal went with the emptied goals
    stop12_push(*s, week_time(), holder1);   // push 2EE0h
    s->stop12_hold = true;
}

// 0x4E1AC0 (04E/004E1AC0.txt). The head: an order (+0x54, L21; goal 13 lives on its
// goal stack, so the recode's bout record stands for both), top goal 13 (L24), stamina
// `(word >> 8) & 0x3C <= 8` = bits 10-13 <= 2 (L26), his action +0x11 in the set; then
// every man of +0x114 (guard +0x130, iterator +0x11C) with goal 13 and stamina <= 2.
bool OrderSystem::crew_down(std::size_t i, const EntityStore& entities) const {
    const auto& all = entities.all();
    if (i >= all.size()) return false;
    const auto down = [&](std::size_t k) {
        const BoutRecord* r = bout_of(k);
        return r && r->top_is_13() && bout_word::stamina(r->word) <= 2;
    };
    if (!down(i)) return false;
    switch (all[i].action) {
        case 13: case 18: case 22: case 23: case 24: case 25: case 26:
        case 28: case 29: case 30: case 31:
            break;
        default:
            return false;
    }
    // The +0x114 list is the roster link (+0xBC, roster_staff; G), not
    // the live squad; retail unlinks a man at his death (0x4C7700), hence the live filter.
    for (const std::uint32_t m1 : roster_staff(all, static_cast<std::uint32_t>(i) + 1))
        if (!down(m1 - 1)) return false;
    return true;
}

// 0x4E0AB0 (04E/004E0AB0.txt), thunk 0x4010D7, reached from the Assault 0x4D6060 L507,
// the Kidnap 0x4D45B0 L547 / L813 and the class-28 / 31 update 0x4C3DD0.
void OrderSystem::return_to_base(std::size_t i, MovementSystem& movement, EntityStore& entities,
                                 IRng& rng) {
    auto& all = entities.all_mutable();
    if (i >= all.size()) return;
    Slot* s = slot_for(i);
    if (!s) return;
    Entity& e = all[i];
    // the current order ends where it stands. +0x0C |= 1; with bit 7 clear (retail 0x80
    // is kOrderCopy80; kOrderAutoIssued is the recode's planted marker, S34 / S34b)
    // a gang man (+0x84 & 0x1F != 15) whose order holds bit 1 says "I've completed the %s
    // order." (0x409507 = 0x481860), then +0xC0 set -> 0x402040 = 0x495770 (the team handback);
    // the object is destroyed (vt+0). Nothing of 0x4C5D70: no +0xB8 bits, no stimulus 20, no
    // result-log node, no pop of the pending queue +0x88.
    if (Order* cur = s->q.current_mutable()) {
        cur->flags = static_cast<std::uint32_t>(cur->flags | kOrderDone);
        if (e.gang >= 0 && e.gang < kMaxGangs &&
            (cur->flags & (kOrderAggressive | kOrderCopy80 | kOrderAutoIssued)) == kOrderAggressive)
            telegram_event(TelegramKind::OrderCompleted, static_cast<std::uint32_t>(i) + 1,
                           static_cast<std::uint8_t>(cur->kind));
        // 0x4E0AB0: `if (!(flags & 0x80))` (no 0x20 test), +0xC0 inside.
        if ((cur->flags & kOrderCopy80) == 0) {
            order_target_handback(i, cur->kind);   // its own +0xC0 == 0 gate
            if (world_.team_handback) world_.team_handback(i, *cur);   // Rows part
        }
    }
    // a new 0x70 order (0x408003 = 0x568670), kind +0x10 := 16, its target +0x14 the
    // command's +0x2D0 / +0x2D4 (the gang HQ Pos6). It takes the current slot in
    // place: the order-report watch sees no change (retail builds no "starting" line here).
    // (lane gaps1to1 r2): first the trip, (@0x4E0B2B-@0x4E0B6B): the
    // target := his own Pos6 with +0x0C |= 0x10, 0x407144 = 0x60B2D0(the HQ, 15) moves it
    // min(distance, 15 cells) toward the HQ on the 0x60A970 heading (the new sub byte is the
    // offset alone, a carry past 96 moves the cell) and snaps it (0x40681B = 0x608B00), then
    // 0x401389 = 0x4C5810 decides the car against it and pushes the drive (vt+0xE8) or the
    // walk (0x401B5E) to that point; +0x0C &= ~0x10 and the target becomes the HQ.
    // The recode's exec holds the trip as the order's door point (Order::door_col, GOCS v83),
    // decided and walked at its next step: the kind-16 exec 0x4CED60 runs on an empty goal
    // stack, i.e. once the trip is spent, and then decides against the HQ itself.
    // trip point on the walk, HQ Pos6 restored on the order.
    Order rtb;
    rtb.kind = OrderKind::ReturnToBase;
    rtb.flags = kOrderAutoIssued;   // ctor flags 0: no bit 1, its end reports nothing
    if (world_.gangs && e.gang >= 0 && static_cast<std::size_t>(e.gang) < world_.gangs->size()) {
        const GangDef& g = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
        if (g.hq_col >= 0 && g.hq_row >= 0) {
            rtb.dest_col = static_cast<std::uint16_t>(g.hq_col);
            rtb.dest_row = static_cast<std::uint16_t>(g.hq_row);
            rtb.dest_sub_x = g.hq_sub_x;
            rtb.dest_sub_y = g.hq_sub_y;
            int pc = e.fine_col, pr = e.fine_row;
            rtb_trip_point_60B2D0(e, g, movement, rng, pc, pr, rtb.door_sx, rtb.door_sy);
            rtb.door_col = static_cast<std::uint16_t>(pc);
            rtb.door_row = static_cast<std::uint16_t>(pr);
        }
    }
    movement.cancel_goto(i);
    s->leg_active = false;
    s->chase_col = s->chase_row = 0xFFFF;
    s->wait_ticks = s->hold_ticks = s->lead_stop = 0;   // the waits were the old order's goals
    s->phase = 0;
    s->stop12 = s->copy_walk = s->gather_stop = false;
    s->gate_state = 0;
    if (Order* cur = s->q.current_mutable()) *cur = rtb;
    else s->q.assign(rtb);
    // Destroyed the old order and the goal stack it held (+0x54 is the order's): a goal 13
    // or a Stop of his (the bout record) goes with it. His men's goals are on their own orders.
    if (bout_of(i)) bout_erase(i, movement);
    // 0x4E1AC0 -> vt+0xB8 (0x4E1C90 for 28 / 31: 0x5DE580 on him, then each +0x114 man's
    // vt+0xB8). 0x4E1AC0 reads the NEW kind-16 order's top goal (this[21] after L56), which is
    // never 13, so the arm does not run from here; kept as read.
    if (crew_down(i, entities)) bout_beaten_react(i, movement, rng);
    // The +0x114 walk below is the crew list (crew_list.h, the +0xBC links), not the live squad.
    const std::vector<std::uint32_t> men = crew_list(all, static_cast<std::uint32_t>(i) + 1);
    // L71: SetWeapon(0) on himself (0x402EAF = 0x6F9970; code 0 draws nothing).: the
    // same on every man of his +0x114 list (@0x4E0BDD-@0x4E0C59), no life or state test, no
    // stock change.
    hood_set_weapon(e, 0, rng);
    for (const std::uint32_t m1 : men) hood_set_weapon(all[m1 - 1], 0, rng);
}

// (a correction, only with "Fix original bugs"). The manual, p. 80: "Any hood successfully assaulted will head
// for home, ignoring any orders that the Lieutenant tries to give them. They will still be able to perform Street
// Orders". The original has the way home (0x4E0AB0) but asks for it after a fight in one place, for a leader whose
// whole crew is down to 2 stamina (0x4E1AC0); a fight starts at 15 and its first knock-down ends it, so that does not
// happen. What it does write is the outcome, +0x64 bits 20-21, which only the get-up pause 0x5DE580 reads. Here it
// counts: a hood, lieutenant or leader (29 / 28 / 31) on his knees or down when his goal 13 ends is beaten.
void OrderSystem::note_beaten(std::size_t i) {
    if (!fix_original_bugs_ || !world_.store) return;
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return;
    Entity& e = all[i];
    if (e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.gang >= kMaxGangs) return;
    const int cls = person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    if (cls == 28 || cls == 29 || cls == 31) e.beaten_week = Entity::kBeatenLeaves;
}

bool OrderSystem::beaten_goes_home(std::size_t slot_i, MovementSystem& movement, EntityStore& entities, IRng& rng) {
    Slot& s = slots_[slot_i];
    const std::size_t i = s.entity_index;
    auto& all = entities.all_mutable();
    if (i >= all.size() || all[i].beaten_week == 0) return false;
    // His orders are over: 0x4C7DE0's node for each, with the code the original has for it (6, "%s got hurt.") and
    // gives to nobody.
    const auto file = [&](const Order& o, bool current) {
        if (internal_move(o, current && s.stop12 && s.stop12_hold) || o.kind == OrderKind::ReturnToBase ||
            (o.flags & (kOrderReport | kOrderAutoIssued | kOrderHandedBack)) != kOrderReport)
            return;
        log_order_result(i, all[i], o.kind, o.dest_col, o.dest_row, kResultHurt, {}, o.target_index1, &o.area, o.serial,
                         current, order_terms(o));
        if (current && o.priority_notice())
            telegram_event(TelegramKind::OrderFailed, static_cast<std::uint32_t>(i) + 1, static_cast<std::uint8_t>(o.kind));
    };
    if (all[i].beaten_week == Entity::kBeatenOut) {
        // Booked work that still reaches him (the meeting he was the host of hands it out) is not done. Street orders
        // (retail 0x80) are.
        const Order* o = s.q.current();
        if (!o || all[i].squad_leader1 != 0 || o->kind == OrderKind::ReturnToBase ||
            (o->flags & (kOrderReport | kOrderAutoIssued | kOrderCopy80)) != kOrderReport)
            return false;
        file(*o, true);
        movement.cancel_goto(i);
        drop_current(i);
        return true;
    }
    {
        const Entity& e = all[i];
        if (!e.alive || !e.on_map() || e.aboard || e.arrested || e.custody || e.burning || e.held_by1 != 0)
            return false;   // when he is free again
        for (const Abduction& ab : abductions_)
            if (ab.status == 0 && ab.captive_index1 == i + 1) return false;
    }
    const bool member = all[i].squad_leader1 != 0;
    const Order* cur = s.q.current();
    // An Assault that he lost himself still ends its own way (0x4D6060 phases 2 and 5: the grudge and the crime), and a
    // gun fight comes first.
    if (cur && !member && ((cur->kind == OrderKind::AssaultPerson && cur->phase() >= 2) || cur->kind == OrderKind::Shoot))
        return false;
    all[i].beaten_week = Entity::kBeatenOut;
    // On his way to a car: the trip was the old order's goal (0x4E0AB0 destroys them all). He walks.
    if (world_.driving && world_.driving->riding(i)) world_.driving->end_ride(entities, i, movement);
    if (cur && !member) file(*cur, true);
    for (const Order& o : s.q.pending()) file(o, false);
    s.q.pending_mutable().clear();
    if (member) {
        movement.cancel_goto(i);
        s.q.clear();   // the leader's order, which goes on without him
    } else if (Order* c = s.q.current_mutable()) {
        c->flags = static_cast<std::uint32_t>(c->flags & ~static_cast<std::uint32_t>(kOrderAggressive));   // not "completed"
    }
    if (world_.beaten_leaves) world_.beaten_leaves(i);
    sim_log("beaten: g%d #%zu lost his fight and goes home", all[i].gang, i);
    return_to_base(i, movement, entities, rng);
    return true;
}

bool OrderSystem::shoot_back_or_go_home(std::size_t i, std::uint32_t target_index1,
                                        std::uint32_t target_id, MovementSystem& movement,
                                        EntityStore& entities, IRng& rng) {
    const auto& all = entities.all();
    if (i >= all.size()) return false;
    const Entity& e = all[i];
    if (vt148_armed(all, static_cast<std::uint32_t>(i) + 1, world_.gang_command)) {
        // vt+0xB4 == -1: no Shoot goal of his own (0x5DE530) or, for a head, of his staff
        // (0x4E0A20, team_shooting); then vt+0x14C(target).
        if (!team_shooting(i)) {
            if (world_.person_engage) world_.person_engage(i, target_index1);
            else if (carries_gun(e)) engage(i, target_index1, target_id);
        }
        return false;
    }
    return_to_base(i, movement, entities, rng);
    return true;
}

// The 0x4DD1B0 danger check (T:0x40764E, 17 exec callers) at the goal cell
// (col,row). TRUE = proceed. known[g] = OR over the actor and his squad of
// 0x461600(g) (+0x84 bits 8-11); an occupant of type 28/29/31 of another
// real gang (not 15) is danger when known[his gang] (we are known to him),
// he is known to my gang and my stance byte toward his gang (gang+0x4BB)
// is above 1. byte_79D538[kind] == 2 or AGGRESSIVE bit1 clears it
// (psL100-102). The reveal rider (vt+0x94 + the 28/30 occupier mark,
// psL88-98) is the callers' reveal_arrival. Recode: the cell's occupants
// are the persons standing on it (no per-cell occupant index).
bool OrderSystem::squad_proceeds(const Entity& actor, const Order& o,
                                 std::uint16_t col, std::uint16_t row,
                                 const EntityStore& entities) const {
    if (order_tier(o.kind) == 2 || (o.flags & kOrderAggressive)) return true;
    const int g = actor.gang;
    if (g < 0 || g >= kMaxGangs || !world_.gangs ||
        static_cast<std::size_t>(g) >= world_.gangs->size())
        return true;
    const auto& all = entities.all();
    PerGang<bool> known{};
    const auto fold = [&](const Entity& p) {
        for (int k = 0; k < kMaxGangs; ++k)
            if (p.identity_known_to(k)) known[static_cast<std::size_t>(k)] = true;
    };
    fold(actor);
    for (const std::uint32_t m1 : actor.squad)
        if (m1 > 0 && m1 <= all.size()) fold(all[m1 - 1]);
    const GangDef& mine = (*world_.gangs)[static_cast<std::size_t>(g)];
    // The manager posted inside the business is off the street list
    // (0x4C3AA0). A multi-cell shop keeps that post on the master.
    const Cell* site = world_.grid ? world_.grid->at(col, row) : nullptr;
    if (site && site->master_col != 0xFFFF && site->master_row != 0xFFFF)
        site = world_.grid->at(site->master_col, site->master_row);
    for (std::size_t pi = 0; pi < all.size(); ++pi) {
        const Entity& p = all[pi];
        if (p.kind != EntityKind::Person || !p.on_map()) continue;
        if (p.fine_col != col || p.fine_row != row) continue;
        if (site && site->runner_entity == pi + 1 && !p.post_cleared) continue;
        // 0x4DD1B0 compares 1Dh / 1Ch / 1Fh (@0x4DD2A1-@0x4DD2A9); the
        // boss (class 30, the recode's raw_tag 31) is no danger on the cell.
        if (!field_class(person_class(p, static_cast<std::uint32_t>(pi) + 1,
                                      world_.gang_command)))
            continue;
        const int h = p.gang;
        if (h < 0 || h >= kMaxGangs || h == g) continue;
        if (known[static_cast<std::size_t>(h)] && p.identity_known_to(g) &&
            mine.stance[static_cast<std::size_t>(h)] > 1)
            return false;
    }
    return true;
}

// A member's goals-only walk (the cloned Walk legs): path to (tc,tr),
// standing within `range`. No arrival reveal — the 0x4DD1B0 rider belongs
// to the exec callers, which members never run. True = within range.
bool OrderSystem::squad_walk(Slot& s, const Entity& me, int tc, int tr,
                             MovementSystem& movement, int range) {
    const int d = std::max(std::abs(tc - static_cast<int>(me.fine_col)),
                           std::abs(tr - static_cast<int>(me.fine_row)));
    // Where the walk can end: the cell itself, or the nearest walkable cell
    // of its radius 1..2 ring (a leader indoors is met at the door).
    int gc = tc, gr = tr;
    bool found = movement.walkable(gc, gr);
    for (int r = 1; r <= 2 && !found; ++r)
        for (int dy = -r; dy <= r && !found; ++dy)
            for (int dx = -r; dx <= r && !found; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (movement.walkable(tc + dx, tr + dy)) {
                    gc = tc + dx;
                    gr = tr + dy;
                    found = true;
                }
            }
    // That cell is as near as he gets. With the pavement two cells
    // out (a leader on a block-centre cell with all eight neighbours built)
    // the walk arrived and `range` 1 was never met: the arrived leg was
    // ordered again every tick and the squad never gathered. The recode's
    // reduction of retail's "members stand on the leader's cell" (s5): its
    // walkers do not enter built cells.
    const int reach = found ? std::max(range, std::max(std::abs(gc - tc), std::abs(gr - tr)))
                            : range;
    // 0x4E2240 and 0x4CB0C0: the spot can be in his cell.
    const bool same_cell_walk = d == 0 && (me.sub_x != s.copy_sx || me.sub_y != s.copy_sy);
    if (d <= reach && !same_cell_walk) {
        if (s.leg_active) movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        return true;
    }
    const int drift = std::max(std::abs(tc - static_cast<int>(s.chase_col)),
                               std::abs(tr - static_cast<int>(s.chase_row)));
    if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
        if (!found) return false;
        movement.ensure_agent(s.entity_index);
        if (movement.order_goto(s.entity_index, gc, gr)) {
            if (gc == tc && gr == tr) movement.set_dest_sub(s.entity_index, s.copy_sx, s.copy_sy);
            s.leg_active = true;
            s.chase_col = static_cast<std::uint16_t>(tc);
            s.chase_row = static_cast<std::uint16_t>(tr);
        }
    }
    return false;
}

// A squad member's tick (0x6F22D0 — goals only). Returns true when the
// member was handled (the kind switch is skipped).
//   * The leader fell, dropped me, or his order queue ran dry (0x4C5D70
//     completion marks every member +0xB8 |= 2): leave the squad; a cloned
//     order is dropped (the member is done for the week).
//   * A non-auto order on the member (the player re-tasked him): leave the
//     squad and run that order.
//   * Pre-release: walk the cloned leg to the leader; on arrival park on the
//     wait-forever Stop under order kind 4 (kind 4, goal type 1,
//     +10 = 1, phase 0, on the leader's cell).
//   * Released: stay with the leader (the cloned legs follow his route;
//     members ride his car, tactical §4: the members within
//     reach of the car when he boards ride along, a rider journey of his own per
//     man, DrivingSystem::start_crew_riders).
bool OrderSystem::run_squad_member(Slot& s, Entity& e, MovementSystem& movement,
                                   EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    const std::uint32_t l1 = e.squad_leader1;
    Entity* L = l1 > 0 && l1 <= all.size() ? &all[l1 - 1] : nullptr;
    const Slot* ls = L ? slot_for(l1 - 1) : nullptr;
    const bool listed =
        L && std::find(L->squad.begin(), L->squad.end(), me1) != L->squad.end();
    const Order* o = s.q.current();
    const Order* lo = ls ? ls->q.current() : nullptr;
    const bool automatic = o && (o->flags & kOrderAutoIssued) != 0;
    // P6: a meeting walker's +0x54 holds 0x4C3DD0 case 1's goals (the
    // walk over Stop(1, 0)); the hood's runner 0x6F22D0 runs them as any goals, and case 1 never
    // touches his +0x114 link. They run through the GoTo arm.
    if (o && (o->flags & kOrderMeetStop) != 0) return false;
    // A burning leader has not fallen yet - his order waits under goal 9
    // and his vt+0x30 at the run's end hands it and his men on (hand_over_team).
    if (!L || (!L->alive && !L->burning) || L->custody || !listed || !lo || !automatic) {
        if (listed)
            L->squad.erase(std::remove(L->squad.begin(), L->squad.end(), me1),
                           L->squad.end());
        e.squad_leader1 = 0;
        if (automatic) {
            movement.cancel_goto(s.entity_index);
            drop_squad_copy(s);   // His own booked orders go on
        }
        return automatic;
    }
    // A reactive goal pushed on top (the auto Shoot host, 0x6F7360) runs
    // through the normal dispatch; the member stays in the squad and is not
    // parked meanwhile (0x4C5F70 sees a non-Stop top goal).
    if (o->kind != OrderKind::Stand && o->kind != lo->kind) return false;
    // Riding the leader's car (goal 10 — DrivingSystem boards and
    // drops him); nothing to run while aboard.
    if (e.aboard) return true;
    // (0x4C5940): his own goal 10 (the head's embark cleared his goals, 0x5631B0):
    // the walk to his door, the door wait, the ride and the step-out are the DrivingSystem's.
    if (world_.driving && world_.driving->riding(s.entity_index)) return true;
    // Lane squads r13 (goal 12, the squad follows): the man's own Stop (0x4D45B0 L618 Stop(0, 80,
    // victim) under his spot walk, 0x4D0060 L552 / 0x4D1200 L739 Stop(0, 166, victim) on top of
    // his goals) is goal 12 on his own order: the goals under it do not run. The walk under it
    // (the Kidnap men's spot) runs first; then 0x5D2740 case 0xC (face the victim, the idle
    // draws) until the count is spent, and the follow goes on after the pop.
    if (s.stop12 && !s.stop12_hold && s.stop12_gen == s.q.generation()) {
        if (movement.goto_active(s.entity_index)) return true;
        (void)stop12_update(s, e, movement, rng);
        return true;
    }
    // Steps 2-4 (rounds 11-13): under every leader order the man runs
    // 0x6F22D0's goals: what the leader's exec copied (the walk, or the pursuit goal 0x565B00),
    // then the park (@0x6F6236: his goals spent, arrived or not; Stop(1, 0), kind byte 4, which
    // 0x4C5F70 L40 counts as gathered). 0x4C8A70 L57 copies each order set, so with no copy he
    // parks at once. The old member walk to the leader and the hold on the wait-forever Stop
    // (hold_for_squad, squad_released) are retired.
    if (o->kind == OrderKind::Stand) return true;   // parked (kind 4)
    if (s.copy_walk && s.copy_gen == s.q.generation() && s.copy_target1 != 0) {
        // The copied pursuit goal (0x565B00, run by 0x5DF4C0 on the man): it re-walks while
        // the target drifts and pops in range or with the target gone; then he parks.
        const std::uint32_t t1 = s.copy_target1;
        const Entity* t = t1 <= all.size() ? &all[t1 - 1] : nullptr;
        if (!t || !t->alive || !t->on_map() || t->custody ||
            chase_target(s, e, *t, movement, std::max<int>(1, s.copy_range), true))
            squad_park(s, movement);
        return true;
    }
    if (s.copy_walk && s.copy_gen == s.q.generation()) {
        // The walk is issued once; its goals spent (arrived or short), or none planned at all
        // (0x564060 pushed no goals), he parks.
        if (s.leg_active) {
            if (movement.goto_done(s.entity_index)) squad_park(s, movement);
            return true;
        }
        if (squad_walk(s, e, s.copy_col, s.copy_row, movement, 0) || !s.leg_active)
            squad_park(s, movement);
        return true;
    }
    squad_park(s, movement);
    return true;
}

// Lane squads r13 (goal 12): 0x4D0060 L552 / 0x4D1200 L739, `0x402DB0(0, 166, the order's victim)`
// on each +0x114 man's own order goals ([man +0x54] + 0x54), after the leader's own. The men
// here are the leader's squad (the recode's +0x114 followers with a cloned order); a man
// aboard a car, off the map or on another order has no goal list to push on. The Stop is on top
// of his goals, so he halts where he stands.
void OrderSystem::squad_men_stop12(const Entity& head, std::uint32_t head1, int count,
                                   std::uint32_t target1, bool cancel_walk,
                                   MovementSystem& movement, EntityStore& entities) {
    auto& all = entities.all_mutable();
    for (const std::uint32_t m1 : head.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        Entity& m = all[m1 - 1];
        if (!m.alive || !m.on_map() || m.aboard || m.squad_leader1 != head1) continue;
        Slot* ms = slot_for(m1 - 1);
        if (!ms || !ms->q.has_current()) continue;
        stop12_push(*ms, count, target1);
        if (cancel_walk && movement.goto_active(m1 - 1)) {
            movement.cancel_goto(m1 - 1);
            ms->leg_active = false;
        }
    }
}

// The leader's side of the squad (gangster tick 0x4C3DD0 + the exec
// phase-0/1 gate). Prunes members that died, were arrested or left; on a
// new current order (the queue moved on) re-clones it to the squad
// (0x4D7B90) and re-gathers when it is a crew order; while the squad has
// not gathered the leader holds on the wait-forever Stop (`Stop(1,0)` +
// vt+0x80 in every multi-phase exec's ph0/ph1); 0x4C5F70 true releases it
// (0x4C3DD0 case 1: goal+8 := 1). Returns true while holding.
// Recode reduction: the gate runs until the first release of each order,
// not at every later ph1 arrival — the members ride along after the
// release instead of re-walking cloned legs, so they stay gathered.
bool OrderSystem::hold_for_squad(Slot& s, Entity& e, const Order& o,
                                 MovementSystem& /*movement*/,
                                 EntityStore& entities) {
    auto& all = entities.all_mutable();
    const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    e.squad.erase(
        std::remove_if(e.squad.begin(), e.squad.end(),
                       [&](std::uint32_t m1) {
                           if (m1 == 0 || m1 > all.size()) return true;
                           Entity& m = all[m1 - 1];
                           // A member riding the leader's car stays.
                           if (m.squad_leader1 == me1 &&
                               (m.on_map() || (m.aboard && m.alive && !m.custody)))
                               return false;
                           if (m.squad_leader1 == me1) m.squad_leader1 = 0;
                           return true;
                       }),
        e.squad.end());
    if (e.squad.empty()) {
        e.squad_released = false;
        return false;
    }
    if (s.q.generation() != s.squad_gen) {
        s.squad_gen = s.q.generation();
        // 0x4C8A70 L57: the order set copies every order to the +0x114 men (round 12: not only
        // a crew > 1 order; the recode's goal-orders keep the crew test, see exec_gate_applies).
        if (o.crew > 1 || retail_order(o)) {
            e.squad_released = false;
            clone_to_squad(s.entity_index, entities);
        }
        // (lane teamsched): the human arm that let a squad go when the head's next
        // order was his own (the DSP1 CHOICE) is gone: the team table hands one record at a
        // time, the record's end hands back (0x4C5D70 -> 0x495770: the rows of the head and
        // his +0x114 men -> state 0, +0x179) and 0x496310 regroups them (0x495C00 relinks).
    }
    // The execs read the gate at their own phase-0 / phase-1 sites (the walk family,
    // round 11; the rest, rounds 12-13); the old hold (until the men stood at the leader, once
    // per order) is retired with the last kind that used it.
    return false;
}

// ---- area bound-box orders -------------
// The block-mode kinds (0x5B8DC0 block-reduces the selection into a 40x32
// blob A: 5 AdjustProtection, 7 Collect, 0xC Explore, 0xE Patrol, 0x17
// Ambush, 0x26 EmployPolice) and the cell-mode kinds (0x12 Extort copies
// the raw 200x160 cell bitmap; 0xF Recruit / 0x13 Intimidate when no
// person is picked).
bool OrderSystem::area_block_kind(OrderKind k) {
    switch (k) {
        case OrderKind::AdjustProtection: case OrderKind::CollectProtection:
        case OrderKind::Explore: case OrderKind::Patrol: case OrderKind::Ambush:
        case OrderKind::EmployPolice:
            return true;
        default:
            return false;
    }
}
bool OrderSystem::area_cell_kind(const Order& o) {
    if (o.kind == OrderKind::ExtortBusiness) return true;
    return (o.kind == OrderKind::Recruit || o.kind == OrderKind::IntimidatePerson) &&
           o.target_index1 == 0 && o.target_id == 0;
}

// An order that arrives without a picked area (the AI planners and the
// single-cell job card name one destination) gets the 0x5B8DC0 record of
// that one point: its block in block mode, its cell in cell mode.
void OrderSystem::seed_area(Order& o) const {
    if (!o.area.empty() || o.dest_col == 0xFFFF || !world_.grid) return;
    const auto bw = static_cast<std::uint16_t>(world_.grid->width());
    const auto bh = static_cast<std::uint16_t>(world_.grid->height());
    if (area_block_kind(o.kind)) {
        o.area.resize(bw, bh);
        o.area.set(o.dest_col / 5, o.dest_row / 5);
    } else if (area_cell_kind(o)) {
        o.area.resize(static_cast<std::uint16_t>(bw * 5),
                      static_cast<std::uint16_t>(bh * 5));
        o.area.set(o.dest_col, o.dest_row);
    }
}

// 0x4D8EA0 (T:0x408576) — the per-kind area candidate test at fine cell
// (x,y). Every arm reads blob A and needs 0x609CF0 (a type 1..10 building
// with a usable door). The cell flag word (vt+0x88/0x8C) is the master's
// Cell::order_flags. The exec's search passes `probe` (its
// movement) and its rng; the door probe then runs in full in every arm.
bool OrderSystem::area_candidate(const Entity& e, Order& o, int x, int y,
                                 const MovementSystem* probe, IRng* rng) {
    if (!world_.grid || x < 0 || y < 0) return false;
    Cell* c = world_.grid->at_mutable(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
    if (!c) return false;
    Cell* m = c;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
        m = world_.grid->at_mutable(c->master_col, c->master_row);
    if (!m) return false;
    const int t = c->type;
    // 0x609CF0 (thunk 0x408C33, ecx = the point): a type 1..10 cell whose flag word
    // (vt+0x88) has neither 0x80 nor 0x400 set and whose works state (vt+0xC8 = 0x5268B0,
    // +0x38 & 7: a fire's damage 1..3, a build 4) is 0; a part forwards both to its master
    // (0x6B7660 / 0x6B7940). S41: so an Extort on a burning shop ends at ph4
    // without the 0x4DD9C0 roll (C18d's phase-4 exits on bombed, vacant shops). The flag
    // 0x80 is the booked Shut Down (0x686610: flags & ~0x100 | 0xC0) or a raid (0x584940).
    // No code in the image sets 0x400 (no vt+0x8C write carries it, no raw +0x38
    // 0x2000 write); it arrives only in a cell pack's bytes 6..7 (0x5243B0) and every weekly
    // clears it, so the test reads the loaded word.
    const bool door = t >= 1 && t <= 10 && m->works_state == 0 &&
                      (m->order_flags & 0x480) == 0;
    // The rest of 0x609CF0 in 0x4D8EA0's cases 7 / 0xF /
    // 0x12 / 0x13 (each calls 0x408C33 with ecx = the point, @0x4D8F49 / @0x4D90F3 /
    // @0x4D915A / @0x4D9203, after its type 3 / 9 test): a block-centre point passes only
    // as a type-2 office (so a type 3 / 9 centre always fails), then rand(0x13) % 4 picks
    // the start side and any side of the template's door table that opens onto a pavement
    // cell (type 0, attr bit 0, the quadrant table) passes: CivilianDirector::site_gate,
    // whose one draw runs only past the front gate, as retail's. Run after `door`, which
    // is 0x609CF0's front gate.
    const auto door_probe = [&]() {
        return !probe || !world_.civilians || world_.civilians->site_gate(x, y, *probe, rng);
    };
    const int g = e.gang;
    switch (o.kind) {
        case OrderKind::CollectProtection: {
            if (!o.area.test(x / 5, y / 5)) return false;
            if ((t != 3 && t != 9) || !door || !door_probe()) return false;
            if (m->racket_gang != g) return false;          // vt+0xB0
            if (world_.store &&
                cell_occupier(*m, *world_.store).cls != 15)  // vt+0xA8
                return false;
            return (m->order_flags & (1 | 8 | 2)) == 0;
        }
        case OrderKind::Explore:
            if (!o.area.test(x / 5, y / 5)) return false;
            if (t < 1 || t >= 12 || !door) return false;
            // 0x4D8EA0 case 0xC's 0x408C33 = 0x609CF0 in full (@0x4D9059, ecx =
            // the point, after the type 1..11 test and before the known / flag tests): a
            // block-centre point must be a type-2 office and is tested at its front
            // (+0x56 / +0x58); any other centre fails; the building's template must open
            // a door onto a pedestrian street cell (CivilianDirector::site_gate).
            // Its rand(0x13) % 4 start side (0x408D96, the sim stream) is
            // drawn on `rng` past the front gate, as in the other four arms; the side only
            // orders the scan (any side passes), so the draw moves the stream, not the
            // answer.
            if (!door_probe()) return false;
            // The HQ door this scout has already stood at (the visited plane).
            if ((m->type == 2 || m->type == 4) && m->premises &&
                m->premises->owner_gang >= 0 &&
                ((explore_skip_ >> (m->premises->owner_gang & (kMaxGangs - 1))) & 1u) != 0)
                return false;
            return !(g >= 0 && m->known_to(g)) && (m->order_flags & 2) == 0;
        case OrderKind::Recruit:
            return o.area.test(x, y) && (t == 3 || t == 9) && door && door_probe();
        case OrderKind::ExtortBusiness:
            if (!o.area.test(x, y) || (t != 3 && t != 9) || !door || !door_probe())
                return false;
            if (m->racket_gang == g) {   // ours already: |= 4, reject
                m->order_flags |= 4;
                return false;
            }
            return (m->order_flags & (4 | 2)) == 0;
        case OrderKind::IntimidatePerson:
            return o.area.test(x, y) && (t == 3 || t == 9) && door && door_probe() &&
                   (m->order_flags & (4 | 2 | 0x10)) == 0;
        default:
            return false;
    }
}

// 0x4D8950 (T:0x403143) — the nearest candidate: rings r = 1, 2, ... around
// the actor's cell in retail's probe order (the 4 axis cells, then the ring
// edges k = 1..r-1 in 8 mirrored probes, then the 4 corners); the own cell
// is never tested. When the ring has left the city on all four sides the
// actor's own position comes back (= no candidate; 0x609130 then reports
// "no different cell" and the exec ends, ph4).
bool OrderSystem::nearest_area_cell(const Entity& e, Order& o, std::uint16_t& oc,
                                    std::uint16_t& orow, const MovementSystem* probe,
                                    IRng* rng) {
    if (!world_.grid) return false;
    const int W = static_cast<int>(world_.grid->width()) * 5;
    const int H = static_cast<int>(world_.grid->height()) * 5;
    const int x = e.fine_col, y = e.fine_row;
    const auto hit = [&](int cx, int cy) {
        if (!area_candidate(e, o, cx, cy, probe, rng)) return false;
        oc = static_cast<std::uint16_t>(cx);
        orow = static_cast<std::uint16_t>(cy);
        return true;
    };
    for (int r = 1;; ++r) {
        if (x - r < 0 && x + r >= W && y + r >= H && y - r < 0) return false;
        if (hit(x, y + r) || hit(x, y - r) || hit(x + r, y) || hit(x - r, y))
            return true;
        for (int k = 1; k < r; ++k)
            if (hit(x + k, y + r) || hit(x + k, y - r) || hit(x - k, y + r) ||
                hit(x - k, y - r) || hit(x + r, y + k) || hit(x + r, y - k) ||
                hit(x - r, y + k) || hit(x - r, y - k))
                return true;
        if (hit(x + r, y + r) || hit(x + r, y - r) || hit(x - r, y + r) ||
            hit(x - r, y - r))
            return true;
    }
}

// 0x4D9280 (T:0x40617C) — a random point of a block area (Patrol 0x4CEF70
// psL46, Ambush 0x4D2840 psL49): rejection-sample a block (% blocksW / %
// blocksH) until its blob-A bit is set, then a cell (+ rnd % 5) until it is
// walkable. Retail has no retry cap (an unwalkable set hangs); the recode
// caps the block draw at 8192 tries and the cell draw at 64 (a sparse
// 40x32 set needs ~1280/n block draws) and retries next tick. False = no
// point.
bool OrderSystem::random_area_point(const Order& o, MovementSystem& movement,
                                    IRng& rng, int& oc, int& orow,
                                    MovementSystem::SpotRing* result) {
    if (o.area.empty() || o.area.count() == 0) return false;
    for (int tries = 0; tries < 8192; ++tries) {
        const int bc = static_cast<int>(rng.next_u32() % o.area.w);
        const int br = static_cast<int>(rng.next_u32() % o.area.h);
        if (!o.area.test(bc, br)) continue;
        for (int k = 0; k < 64; ++k) {
            const int tc = bc * 5 + static_cast<int>(rng.next_u32() % 5u);
            const int tr = br * 5 + static_cast<int>(rng.next_u32() % 5u);
            // 0x748830 and 0x4D9280 both draw x
            // then y again on a miss. 0x606340 starts at 48,48.
            MovementSystem::SpotRing p;
            if (!movement.pavement_point(tc, tr, rng, p)) continue;
            if (result) *result = p;
            oc = tc;
            orow = tr;
            return true;
        }
    }
    return false;
}

// Extort (0x12, exec 0x4D0B10): the cell-area machine.
//   flags bit0 (done) -> complete.
//   ph0 (squad gathered): dest := the nearest candidate
//     (0x4D8950 over 0x4D8EA0 kind 0x12); a different cell -> route, ph1;
//     none -> ph4 (0x1000) -> done.
//   ph1 at the stand: 0x609F40(gang) && the 0x4DD1B0 danger check -> ph2
//     (the enter-building goal vt+0x8C(dest, 11, 3)); danger -> the 4/5 bark
//     for the player's gang, dest cell flags |= 4 (types 1..10), ph0.
//   ph2 -> ph3 + 0x665A90.
//   ph3: the FIRST tick (word +8 == game+0x1938) sets blob B at the actor's
//     cell and rolls 0x4DD9C0 (bark 25..28 + OkWeak 52..55 / NotPaying
//     56..58); the word then counts down by the game speed (game+0x16D8)
//     and reloads at <= 0 -> ph0, the next building.
// game+0x1938 = game+0x16F8 + 32*0x12 = CrimeTime[0x12] (Crime.xtx row 18's
// order time — the capture's constant 166, which is why no
// writer of the offset itself turned up). Every 0x4DD9C0 fail arm sets the
// shop's flag word |= 4, and a success makes it ours (the candidate test
// then flags it), so the area runs dry and the order ends.
// Blob B (OTGT+0x34, a 200x160 bitmap) is not kept - a corpus-wide scan of the
// bitmap helpers 0x411C80..0x412640 finds no reader (it only reaches the save file); a
// retail save import must write it zero-filled with the actor cells set. ph1
// success = 0x4C56E0(-1) walk-in (the Collect stand-in wait) + the 0x5DD420 code-11
// stimulus into the keeper's pending slot, ph2 = 0x665A90 then ph3 in the same call, ph3's
// roll call also takes the first dwell decrement, ph4 sets the done bit and the order ends
// a call later. Retired the "unreachable shop skipped" reduction: phase 1 runs the
// gates wherever the walk left him, as retail. Lane DSP1 (P3) ported the ph0 / ph1 squad gather, the ph1 site gate
// 0x609F40, the bit-8 Wait arm 0x4DC130 and the ph2 entry 0x665A90.
bool OrderSystem::execute_extort_area(Slot& s, Entity& e, Order& o,
                                      MovementSystem& movement,
                                      EntityStore& entities, IRng& rng) {
    if (o.flags & kOrderDone) return true;
    if (!world_.grid || e.gang < 0 || e.gang >= kMaxGangs) return true;
    seed_area(o);
    const auto flag_dest = [&](std::uint8_t bit) {
        Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
        if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
            c = world_.grid->at_mutable(c->master_col, c->master_row);
        if (c && c->type >= 1 && c->type <= 10) c->order_flags |= bit;
    };
    // P3 (lane DSP1) / round 12: 0x4D0B10 L72 / L99 - phases 0 and 1
    // open on vt+0xD0 (0x4C5F70), the walk L85 (0x4C5810) copied to the men; not gathered ->
    // LABEL_9: Stop(1, 0) and vt+0x80, the order staying in its phase. travel_leg reads both
    // gates and copies the walk (the squad_regathers stand-in, "beside him" re-clones, is gone).
    switch (o.phase()) {
        case 0: {
            std::uint16_t nc = 0, nr = 0;
            if (!nearest_area_cell(e, o, nc, nr, &movement, &rng)) {
                o.set_phase(4);
                return false;   // no candidate left: ph4 (0x4D0BFD), done on the call after
            }
            o.dest_col = nc;
            o.dest_row = nr;
            s.leg_active = false;
            o.set_phase(1);
            return false;
        }
        case 1: {
            if (!travel_leg(s, e, o.dest_col, o.dest_row, movement, entities, rng))
                return false;
            // 0x4D0B10 phase 1 tests no distance - the walk being spent is the arrival
            // (0x4C5810 -> 0x568870 drops 0x564060's failure; the planned legs run, then the goal
            // stack empties). The recode's "unreachable shop skipped" reduction is retired; the
            // gate chain below runs wherever the walk left him.
            reveal_arrival(e, o.dest_col, o.dest_row);   // 0x4DD1B0 rider
            // P3 (lane DSP1): L48 0x4046A6 = 0x609F40 (gang = +0x84 & 0x1F) before the
            // danger check; either failing barks 4 / 5 for the local gang, flags the dest
            // |= 4 and returns to phase 0.
            const bool site = !world_.civilians ||
                              world_.civilians->buy_site_gate(o.dest_col, o.dest_row, e.gang,
                                                              movement, rng);
            if (!site || !squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) {
                push_feedback(static_cast<std::uint32_t>(s.entity_index), o.kind,
                              kRefusalNone, o.dest_col, o.dest_row);
                flag_dest(4);
                o.set_phase(0);
                return false;
            }
            // P3, the order's +0x0C bit 8 (the card's Wait, kOrderNoDistract):
            // cleared, then 0x404525 = 0x4DC130 holds him at the shop (the kind-0x1E order
            // over this one, wait_hold's shape); the order resumes in phase 1 once released.
            if (o.flags & kOrderNoDistract) {
                o.flags = static_cast<std::uint32_t>(o.flags & ~kOrderNoDistract);
                Order hold;
                hold.kind = OrderKind::GuardPosition;
                hold.flags = kOrderAutoIssued;
                hold.dest_col = e.fine_col;
                hold.dest_row = e.fine_row;
                if (telegram_order_reportable(o))
                    telegram_event(TelegramKind::OrderWaiting,
                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                   static_cast<std::uint8_t>(o.kind));
                s.q.preempt(hold);
                return false;
            }
            // (0x4D0B10 @0x4D0C8E-@0x4D0CBA): 0x4C56E0(-1) walks the head
            // onto the business cell, phase 2, then vt+0x8C = 0x5DD420(dest, 11, 3, 0),
            // the per-cell stimulus: code 11 into the shop keeper's one pending slot
            // (0x5A40C0), which replaces a pending code 9 (the extorter's approach sighting).
            // walk_in_4C56E0 (the head's walk onto the cell). The
            // class-29 hoods inside get the same slot write once they carry one; the
            // members' walk-in (a2 = -1: each +0x114 man's 0x564060 and vt+0x80) is the.
            stimulus_11_at_dest(s, o);
            walk_in_4C56E0(s, o, movement, rng);
            s.wait_ticks = 0;
            s.scan_count = 0;
            o.set_phase(2);
            return false;
        }
        case 2:
        case 3: {
            if (o.phase() == 2) {
                // ph2 (@0x4D0DA2-@0x4D0DBB): runs once the walk-in is spent: phase
                // 3, 0x665A90(city, man, dest) with the order's dest Pos6 (the candidate
                // 0x4D8950 returns carries 0x606340's 48 / 48), then ph3's code in the same call.
                if (movement.goto_active(s.entity_index)) return false;
                o.set_phase(3);
                Entity shop_pos;
                shop_pos.fine_col = o.dest_col;
                shop_pos.fine_row = o.dest_row;
                shop_pos.sub_x = o.dest_sub_x;
                shop_pos.sub_y = o.dest_sub_y;
                if (resolve_enter_building(s, e, o, shop_pos, entities, rng)) return true;
                if (!e.alive) return true;
                s.scan_count = 0;
            }
            if (s.scan_count == 0) {
                // ph3's first call (word +8 == CrimeTime[0x12]): the roll, then the dwell word
                // falls by the speed in this same call (LABEL_37).
                s.scan_count = 1;
                if (!execute_extort(s.entity_index, entities, o, rng) &&
                    extort_refusal_arm(world_, o, e.gang, entities)) {
                    // Stage 4 (lane gaps1to1 r4): only 0x4DD9C0's refusal
                    // arms flag the shop |= 4 and say Msg_OrderFailed (L75 / L138 / L182 /
                    // L216); its vacant / dead / own-run / own-racket returns set nothing, the
                    // caller 0x4D0B10 ph3 none. The man stands ON the shop now and
                    // the next 0x4D8950 spiral starts at radius 1, so the shop is not re-picked.
                    flag_dest(4);
                    // The refused extortion reports at the shop (the
                    // 0x4DD9C0 fail arms' Msg_OrderFailed; NotPaying is the
                    // owner's line, voiced at the business).
                    push_feedback(static_cast<std::uint32_t>(s.entity_index),
                                  o.kind, kRefusalNone, o.dest_col, o.dest_row);
                }
                s.wait_ticks = static_cast<std::uint16_t>(
                    crime_time(OrderKind::ExtortBusiness, 166));
            }
            if (waiting(s.wait_ticks)) return false;
            s.scan_count = 0;
            o.set_phase(0);   // the word reloads at <= 0: the next building
            return false;
        }
        case 4:
            // ph4 (@0x4D0DB6): only the done bit; the order ends on the next call.
            o.flags = static_cast<std::uint32_t>(o.flags | kOrderDone);
            return false;
        default:
            return true;
    }
}

// 0x5DBF30 — the flee goal pushed over the current order (the order's
// phase bits cleared, &= 0xFFFF83FF, @0x5DBF4F; the goal list emptied by 0x407FD1 = 0x5631B0, so
// the walk in hand stops). Carry r12: the goal is retail's own goal 5
// (+8 = the threat, +12 / +13 = the signs 0x40241E / 0x405EF7, +14 = 1, the straight run), with NO
// GoTo under him: flee_run_update runs 0x5D2740 case 5 and a blocked step pushes the walk goal
// (tick_choreography). The goal list being non-empty, his order's executors wait (step_slot).
namespace {

// 0x5D7110 (the goal-5 row, vt+0x80 at the push) with 0x5D7A50 case 5: action 3 (Flee), the anim
// row of it, the facing 0x407356 (0x5D7FA0, the threat's Pos6) turned by +4 & 7, the frame wrapped
// into the new row.
void flee_pose(Entity& e, const Entity& t, MovementSystem& movement) {
    e.action = static_cast<std::uint8_t>(data::PersonAction::Flee);
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, e.action);
    const int dx = 96 * (static_cast<int>(t.fine_col) - e.fine_col) + t.sub_x - e.sub_x;
    const int dy = 96 * (static_cast<int>(t.fine_row) - e.fine_row) + t.sub_y - e.sub_y;
    std::uint8_t flip = 0;
    MovementSystem::face_toward(dx, dy, movement.row_facings(e), e.facing, flip);
    e.facing = static_cast<std::uint8_t>((e.facing + 4) & 7);
    const AnimFacingShape* sh = movement.anim_shape(e);
    const int n = sh && sh->n_frames > 0 ? sh->n_frames : 12;
    if (e.frame >= n) e.frame = static_cast<std::uint8_t>(e.frame % n);
}

}  // namespace

bool OrderSystem::start_flee(std::size_t victim, std::size_t threat,
                             EntityStore& entities, MovementSystem& movement, IRng* rng) {
    auto& all = entities.all_mutable();
    if (victim >= all.size() || threat >= all.size() || victim == threat) return false;
    Entity& e = all[victim];
    const Entity& t = all[threat];
    if (e.kind != EntityKind::Person || !e.on_map()) return false;
    if (e.flee_from1 != 0) return false;   // running (0x20000) / already goal 5
    if (world_.grid) {                     // 0x6064C0: not inside a building
        const Cell* c = world_.grid->at(e.fine_col, e.fine_row);
        if (c && c->type >= 1 && c->type <= 11) return false;
    }
    Slot* sl = slot_for(victim);
    if (!sl) return false;
    if (Order* cur = sl->q.current_mutable()) cur->set_phase(0);
    sl->leg_active = false;
    // 0x5DBF30 @0x5DBF8D: 0x5631B0 empties the order's goal list (+0x54) before goal 5 is
    // pushed, so the walk in hand stops here.
    movement.cancel_goto(victim);
    e.flee_from1 = static_cast<std::uint32_t>(threat) + 1;
    e.flee_walk = false;   // goal +14 = 1: the straight run
    sl->flee_gen = sl->q.generation();
    sl->flee_gen_set = true;
    // vt+0x80 at the push: 0x5D7110 draws rand(0x296) (L86) and plays the Flee row.
    if (rng) (void)rng->next_u32();
    flee_pose(e, t, movement);
    return true;
}

// 0x5D2740 case 5 (@0x5D49B4): the straight run. frame += tickSpeed, wrapped to 0 at
// the row's frame count; more than 960 px on an axis from the threat (0x405871 /
// 0x40107D) ends the goal; else heading = 0x60A970 (threat -> him, via 0x4056BE),
// the facing is 0x5D7A50 case 5 (away from him), and his Pos6 takes 4 px on the heading
// (0x60AC10 / 0x60AC50 with a2 = 4: the speed class, no tickSpeed factor, no draw) through the
// 0x609A00 carry. A step inside his cell is stored; into another it needs the cell to exist, be a
// street (vt+0x20 == 0) and have shape <= 0x36, else he stays and the caller finds
// the walk point (0x5D6EF0). Case 5 sets +0x64 bit 17 every update (= flee_from1 != 0).
OrderSystem::FleeRun OrderSystem::flee_run_update(Entity& e, const Entity& t, int tick_scale,
                                                  MovementSystem& movement) const {
    e.action = static_cast<std::uint8_t>(data::PersonAction::Flee);
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, e.action);
    {
        const int ts = tick_scale > 0 ? tick_scale : 1;
        const AnimFacingShape* sh = movement.anim_shape(e);
        const int n = sh && sh->n_frames > 0 ? sh->n_frames : 12;
        e.frame = static_cast<std::uint8_t>(e.frame + ts);
        if (n <= e.frame) e.frame = 0;
    }
    const int dx = 96 * (static_cast<int>(e.fine_col) - t.fine_col) + e.sub_x - t.sub_x;
    const int dy = 96 * (static_cast<int>(e.fine_row) - t.fine_row) + e.sub_y - t.sub_y;
    if (std::abs(dx) > 960 || std::abs(dy) > 960) return FleeRun::Done;
    const std::uint8_t h = FireSystem::heading_to(dx, dy);
    const int sx = FireSystem::mul_sin(h, 4);
    const int sy = FireSystem::mul_cos(h, 4);
    {   // 0x401938 -> 0x5D7A50 case 5
        std::uint8_t flip = 0;
        MovementSystem::face_toward(-dx, -dy, movement.row_facings(e), e.facing, flip);
        e.facing = static_cast<std::uint8_t>((e.facing + 4) & 7);
    }
    const auto fdiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const int ax = e.sub_x + sx, ay = e.sub_y + sy;
    const int cx = fdiv(ax, 96), cy = fdiv(ay, 96);
    const int ncol = static_cast<int>(e.fine_col) + cx, nrow = static_cast<int>(e.fine_row) + cy;
    if (cx != 0 || cy != 0) {
        bool blocked = ncol < 0 || nrow < 0;
        if (!blocked && world_.grid) {
            const Cell* c = world_.grid->at(static_cast<std::uint32_t>(ncol),
                                            static_cast<std::uint32_t>(nrow));
            blocked = !c || c->type != 0 || c->shape > 0x36;
        }
        if (blocked) return FleeRun::Blocked;
        e.fine_col = static_cast<std::uint16_t>(ncol);
        e.fine_row = static_cast<std::uint16_t>(nrow);
    }
    e.sub_x = static_cast<std::int8_t>(ax - 96 * cx);
    e.sub_y = static_cast<std::int8_t>(ay - 96 * cy);
    return FleeRun::Moved;
}

// 0x5D6EF0 (called by 0x407A09 from 0x5D2740 L2363): a3 / a4 = the signs of (him - threat) on x /
// y in px (0x40241E / 0x405EF7). With a3 != 0 the scan runs i = 30 .. 1 over the rows -5 .. +5 of
// the points (his cell + i * a3, row + v) (outer v, inner i), with a3 == 0 the columns -5 .. +5 over
// (col + v, row + j * a4), a4 defaulting to 1; the first cell passing 0x609060 stops the scan and
// 0x60B470(point, 7) moves it 7 cells along the heading byte rand(0x279) (the offset becomes the
// new sub byte; a carry past 96 moves the cell) and 0x40681B = 0x608B00 snaps it. Nothing found:
// 0x606760 picks a random city cell (rand(0x10) % (5 W) / % (5 H), 0x609060, accepted when a byte
// of rand(0x10) is below the block's land value block+0x68) and that is the point, no jitter.
void OrderSystem::flee_point_5D6EF0(const Entity& e, const Entity& t, const MovementSystem& movement,
                                    IRng& rng, int& pc, int& pr, std::int8_t& sx, std::int8_t& sy) const {
    const CityGrid* grid = world_.grid;
    const auto walkable = [grid, &movement](int c, int r) {
        if (!grid || c < 0 || r < 0) return false;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0 || !(cl->attr & 1u) || cl->shape == 54) return false;
        const auto& quads = movement.walk_quad_rows();
        return cl->shape < quads.size() && quads[cl->shape] != 0;
    };
    const auto sgn = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    const int a3 = sgn(96 * (static_cast<int>(e.fine_col) - t.fine_col) + e.sub_x - t.sub_x);
    int a4 = sgn(96 * (static_cast<int>(e.fine_row) - t.fine_row) + e.sub_y - t.sub_y);
    if (a3 == 0 && a4 == 0) a4 = 1;
    bool found = false;
    int fc = e.fine_col, fr = e.fine_row;
    for (int v = -5; v < 6 && !found; ++v) {
        for (int i = 30; i > 0 && !found; --i) {
            const int c = a3 != 0 ? static_cast<int>(e.fine_col) + i * a3
                                  : static_cast<int>(e.fine_col) + v;
            const int r = a3 != 0 ? static_cast<int>(e.fine_row) + v
                                  : static_cast<int>(e.fine_row) + i * a4;
            if (walkable(c, r)) {
                found = true;
                fc = c;
                fr = r;
            }
        }
    }
    if (found) {
        const std::uint8_t a = static_cast<std::uint8_t>(rng.next_u32());   // 0x60B470: rand(0x279)
        const int rad = 96 * 7;
        const int ox = FireSystem::mul_sin(a, rad);
        const int oy = FireSystem::mul_cos(a, rad);
        if (static_cast<std::uint16_t>(ox) >= 0x60)
            fc = (96 * (fc + 200) + static_cast<std::int16_t>(ox)) / 96 - 200;
        if (static_cast<std::uint16_t>(oy) >= 0x60)
            fr = (96 * (fr + 200) + static_cast<std::int16_t>(oy)) / 96 - 200;
        pc = fc;
        pr = fr;
        snap_order_point(movement, rng, pc, pr, sx, sy);
        return;
    }
    pc = e.fine_col;
    pr = e.fine_row;
    if (!grid) return;
    for (int guard = 0; guard < 100000; ++guard) {   // 0x606760
        const int c = static_cast<int>(rng.next_u32() % (5u * grid->width()));
        const int r = static_cast<int>(rng.next_u32() % (5u * grid->height()));
        if (!walkable(c, r)) continue;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (static_cast<int>(rng.next_u32() & 0xFFu) < cl->land_value) {
            // 0x606760 sets (-1,-1) before the scan. L46 calls
            // 0x607E80, so L39 skips its valid-quadrant early return even
            // on a cell walkable at (48,48). Rolls x then y.
            const unsigned mask = movement.walk_quad_rows()[cl->shape] & 15u;
            if (!mask) continue;
            unsigned q = 0;
            while (!(mask & (1u << q))) ++q;
            pc = c;
            pr = r;
            sx = static_cast<std::int8_t>(rng.next_u32() % 12u + 18u + 48u * (q / 2));
            sy = static_cast<std::int8_t>(rng.next_u32() % 12u + 18u + 48u * (q % 2));
            return;
        }
    }
}

void OrderSystem::tick_choreography(EntityStore& entities, MovementSystem& movement,
                                    IRng& rng) {
    // The effect list ages every tick (+0x0C life, 32 ticks).
    std::size_t out = 0;
    for (ImpactPuff& p : impact_puffs_) {
        p.life = static_cast<std::int16_t>(p.life - tick_scale_);
        if (p.life > 0) impact_puffs_[out++] = p;
    }
    impact_puffs_.resize(out);
    std::vector<std::pair<std::size_t, std::size_t>> req;
    req.swap(flee_requests_);
    for (const auto& [v, t] : req) start_flee(v, t, entities, movement, &rng);
    // Person updates ride the heavy phase (every other base tick).
    // the flee (0x5D2740 case 5) and burning (case 9) goals, the fall and goal 13's bouts are
    // person goals: 0x5D2740 runs from 0x5D26C0 (thunk 0x402A4F, the person vt+0x4C slot at
    // 0x77E744 / 0x77EE4C / 0x77F44C / 0x78040C), the hood's 0x6F22D0 from vt+0x4C too, and
    // 0x663EF0 walks vt+0x4C only while city+0x86F8 is set. So they step on the World's heavy
    // tick, the one the walkers and the order execs take (set_person_update), not on an
    // alternator of their own that ran on the other tick. choreo_heavy_ keeps the flag (the
    // GOCS v60 byte).
    choreo_heavy_ = person_update_;
    if (!choreo_heavy_) return;
    for (Slot& sl : slots_) sl.restop_gap = false;   // One update (0x6F22D0 re-parks)
    auto& all = entities.all_mutable();
    // A fall started below takes its first step at the NEXT person update (retail pushes
    // goal 4 and ends the Update, 0x5D2740 -> LABEL_905), so the fall runs before the
    // burning step: this tick's starters are not stepped.
    std::vector<FallEnd> fell;
    tick_falling(all, tick_scale_, &fell, &movement, world_.grid);
    die_actions_ = movement.actions();
    // The fall's end (0x5D2740 / 0x6F22D0 case 4): Msg_Dead and the record (fall_ended).
    for (const FallEnd& f : fell) {
        fall_ended(entities, f.index, f.arm12);
        // B: every death branch's fall end puts the body on its cell's body list
        // (vt+0x38: 0x5D2740 L895 / L1712, 0x6F22D0 L2243 / L3494, 0x516A70 L1629 / L1774, the
        // F.B.I.'s 0x425A90 L765 / L1105); only 0x5D2740's (not the hood's 0x6F22D0 nor the
        // police / F.B.I. updates, which run their own case 4) then makes the body marker
        // (the only 0x5212C0 maker among the death branches), the burnt arm too.
        const Entity& d = entities.all()[f.index];
        const int cls = person_class(d, static_cast<std::uint32_t>(f.index) + 1u, world_.gang_command);
        const bool m5d2740 = !(d.raw_tag >= 17 && d.raw_tag <= 20) && cls != 28 && cls != 29;
        movement.body_fall_end(all, f.index, m5d2740, rng);
    }
    // A burning man's death is his vt+0x30 (0x5D2740 case 9, @0x5D4D65 /
    // @0x5D4DA8 / @0x5D4DB4); 0x496FF0's gate takes the burning state 0x20000000, so a head
    // who burns out hands his order and team on inside the Die. The Die is
    // OrderSystem::die (it counts the kill, runs the team arm and the gun, and starts the fall;
    // a burnt man falls on row 23 with animSet 12 and books Msg_Dead only), with no killer.
    std::vector<std::size_t> burnt;
    tick_burning(all, world_.grid, tick_scale_, &burnt, &movement);
    for (const std::size_t b : burnt) die(b, entities, rng);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.flee_from1 == 0) continue;
        Slot* sl = slot_for(i);
        const Order* cur = sl ? sl->q.current() : nullptr;
        const bool on_goal = cur && cur->kind == OrderKind::GoTo &&
                             (cur->flags & kOrderAutoIssued) != 0;
        bool done = !e.alive || e.flee_from1 > all.size();
        bool pop_walk = false;
        if (!done && e.flee_walk) {
            // 0x5D2740: goal 5 runs again only once the walk pushed over it is spent;
            // its +14 flag is 0 then and the goal pops. (The GoTo is the recode's walk goal.)
            done = !on_goal;
            pop_walk = on_goal;
        } else if (!done) {
            // The straight run (case 5). A new order record (the queue's generation moved) has no
            // goal 5 on it; the first look after a load only records the generation.
            if (sl && sl->flee_gen_set && sl->flee_gen != sl->q.generation()) {
                done = true;
            } else {
                if (sl && !sl->flee_gen_set) {
                    sl->flee_gen = sl->q.generation();
                    sl->flee_gen_set = true;
                }
                const FleeRun r = flee_run_update(e, all[e.flee_from1 - 1], tick_scale_, movement);
                if (r == FleeRun::Done) {
                    done = true;
                } else if (r == FleeRun::Blocked && sl) {
                    // the point (0x5D6EF0), the walk goal pushed (0x407068 = 0x564060,
                    // run), vt+0x80 (the GoTo's walk start draws it), +14 := 0.
                    int pc = e.fine_col, pr = e.fine_row;
                    Order o;
                    flee_point_5D6EF0(e, all[e.flee_from1 - 1], movement, rng, pc, pr,
                                       o.dest_sub_x, o.dest_sub_y);
                    o.kind = OrderKind::GoTo;
                    o.flags = kOrderAutoIssued | kOrderNoDistract;
                    o.dest_col = static_cast<std::uint16_t>(pc);
                    o.dest_row = static_cast<std::uint16_t>(pr);
                    sl->q.preempt(o);
                    sl->leg_active = false;
                    sl->flee_gen = sl->q.generation();
                    e.flee_walk = true;
                }
            }
        }
        if (!done) continue;
        if (pop_walk && sl) {   // pop the goal (sub_4030D5) -> vt+0x80
            movement.cancel_goto(i);
            // 0x563150 pops the flee goal off the stack
            // 0x5DBF30 emptied under it, and the step is the goal's own (0x5D2740 case 5),
            // so nothing finishes it: he stands where the flee ended.
            movement.halt_walk(e, i, rng);
            sl->leg_active = false;
            sl->q.complete_current();
            // A parked Stand resumes with an empty goal stack for one update.
            const Order* nx = sl->q.current();
            sl->restop_gap = nx && nx->kind == OrderKind::Stand;
        } else if (!e.flee_walk && e.alive) {
            // The straight run's pop (L2339 / L2345): nothing was pushed, so nothing is completed;
            // vt+0x80 puts the man back on his stand row.
            movement.flee_ended(e, i, rng);
            const Order* nx = sl ? sl->q.current() : nullptr;
            if (sl) sl->restop_gap = nx && nx->kind == OrderKind::Stand;
        }
        e.flee_from1 = 0;
        e.flee_walk = false;
        if (sl) sl->flee_gen_set = false;
    }
}

// Order_HandBackTarget 0x495770 (049/00495770.txt),
// ecx = the person's crew head (+0xC0), a3 = the person. Kinds 7 / 18:
// head +0x180 += person +0x134, person +0x134 := 0, then gang(head)+0x838
// += head +0x134 (read AFTER the move: the head's own carried till, 0 when
// the head ran the order himself); kind 21 the same into +0x83C. The rest
// of 0x495770 (the +0x258 book's target-word update) has no recode state.
void OrderSystem::order_target_handback(std::size_t person, OrderKind kind) {
    if (kind != OrderKind::CollectProtection &&
        kind != OrderKind::ExtortBusiness && kind != OrderKind::Raid)
        return;
    if (!world_.store) return;
    auto& all = world_.store->all_mutable();
    if (person >= all.size()) return;
    // The +0xC0 is the 0x284 (class 31) the man is listed under (box_head_of).
    const std::uint32_t h1 =
        box_head_of(all, static_cast<std::uint32_t>(person) + 1);
    if (h1 == 0) return;   // the +0xC0 == 0 gate
    Entity& p = all[person];
    Entity& head = all[h1 - 1];
    head.team_box += p.till;
    p.till = 0;
    if (!world_.gangs || head.gang < 0 ||
        static_cast<std::size_t>(head.gang) >= world_.gangs->size())
        return;
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(head.gang)];
    if (kind == OrderKind::Raid) gd.week_raid_take += head.till;
    else gd.week_protection_take += head.till;
}

// (lane gapmisc round 12; rounds 11b / 12 reads of 0x4C3DD0, the
// vt+0x4C of class 28 (vtable 0x77EF60 +0x4C = thunk 0x405FB5, its only data reference) and,
// through 0x496DF0 when +0xC0 is himself, class 31; no other vtable, so a hood (29), the
// command (30), the civilians and the police are not covered). With no current order (+0x54
// null), not held (+0x84 & 0x80) and +0x150 & 0xC == 0 (the recode's "no squad out"), 0x4C5D70
// pops the next order; with none:
//  - a man with a gang (+0x74) whose cell (+4 / +6) differs from 0x6E1350's spot: with +0xB8 bit 0
//    clear a NEW order of kind 0x10 to the spot, then vt+0xC8 and vt+0x80; with bit 0 set only
//    his team's +0x179 := 1 (the pump, World::pump_team_schedules, @0x4C4D33: no order here);
//  - a man with no gang whose cell differs from +0x3E / +0x3F: the same kind-0x10 order there,
//    +0xB8 bit 0 not read.
// A posted manager (+0x150 bit 0, the cell's runner_entity, not post_cleared) never gets here: the
// tick's head runs only vt+0x58 for him. REDUCTIONS (named):
// the no-gang arm needs an authored home (Entity::has_home: a generated man's +0x3E / +0x3F is not
// kept); "+0xB8 bit 0" is a row man of a team schedule (World::team_row_man); the recode's own
// holds stand in for the goals retail keeps on an order (a fleeing man, a bout, a riding man, a
// squad member, the meeting's Stop). The new order's vt+0xC8 clone has no squad to copy to (the
// mode test above) and vt+0x80 is one 0x296 draw.
void OrderSystem::idle_home_4c3dd0(std::size_t slot_i, MovementSystem& movement, EntityStore& entities,
                                   IRng& rng) {
    Slot& s = slots_[slot_i];
    auto& all = entities.all_mutable();
    if (s.entity_index >= all.size() || s.q.has_current() || s.q.pending_count() != 0) return;
    Entity& e = all[s.entity_index];
    if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.aboard || e.custody ||
        e.arrested || e.burning || !e.squad.empty() || e.squad_leader1 != 0 || e.flee_from1 != 0)
        return;
    if (e.raw_tag != 28 && e.raw_tag != 31) return;   // the cheap gate ahead of person_class
    const int cls = person_class(e, static_cast<std::uint32_t>(s.entity_index) + 1, world_.gang_command);
    if (cls != 28 && cls != 31) return;
    if (waiting(s.lead_stop) || s.gather_stop || bout_holds_orders(s.entity_index)) return;
    if (world_.driving && world_.driving->riding(s.entity_index)) return;
    const bool has_gang = e.gang >= 0 && e.gang < kMaxGangs;
    int bc = -1, br = -1;
    Order rtb;
    if (has_gang) {
        if (!gang_base_of(e, bc, br, &rtb)) return;
    } else {
        if (!e.has_home) return;
        bc = e.home_col;
        br = e.home_row;
    }
    if (bc == e.fine_col && br == e.fine_row) return;
    if (has_gang && e.beaten_week == 0 && world_.team_row_man && world_.team_row_man(s.entity_index))
        return;   // +0xB8 bit 0
    // +0x150 bit 0: the cell names him and nothing cleared the bit (World's posted_managers).
    if (!e.post_cleared && world_.grid) {
        if (!posted_men_built_) {
            posted_men_.assign(all.size(), 0);
            const auto mark = [&](const Cell& c) {
                if (c.runner_entity > 0 && c.runner_entity <= all.size() &&
                    all[c.runner_entity - 1].raw_tag == 28 && !all[c.runner_entity - 1].post_cleared)
                    posted_men_[c.runner_entity - 1] = 1;
            };
            const auto* runners = world_.runner_cells ? world_.runner_cells() : nullptr;
            const auto& cells = world_.grid->cells();
            if (runners) {
                for (const auto i : *runners) mark(cells[i]);
            } else {
                for (const Cell& c : cells) mark(c);
            }
            posted_men_built_ = true;
        }
        if (s.entity_index < posted_men_.size() && posted_men_[s.entity_index]) return;
    }
    rtb.kind = OrderKind::ReturnToBase;
    rtb.flags = kOrderAutoIssued;
    rtb.dest_col = static_cast<std::uint16_t>(bc);
    rtb.dest_row = static_cast<std::uint16_t>(br);
    movement.cancel_goto(s.entity_index);
    s.leg_active = false;
    s.q.assign(rtb);
    (void)rng.next_u32();   // vt+0x80 (the new order's first step, one 0x296 draw)
}

void OrderSystem::step_slot(std::size_t slot_i, MovementSystem& movement, EntityStore& entities, IRng& rng) {
    const DrawScope draw_scope(slots_[slot_i].entity_index, DrawSys::Exec);
    auto& all = entities.all_mutable();
    Slot& s = slots_[slot_i];
    // 0x743CE0 and 0x5815C0, before the current-order
    // test. Tables 782360 / 77FD68 +A0 -> 407DE2 / 402CE8 -> 74A960
    // / 587400. Only a finished +68 drops the head's
    // kind-32 orders. +BC on the detective is the escort's target here.
    if (person_update_ && s.entity_index < all.size()) {
        Entity& head = all[s.entity_index];
        if (head.marker1 && (head.look_tick & 31u) == 0 && head.alive &&
            !head.custody && !head.detached && !head.falling && movement.record_done(head.marker1)) {
            const auto escort = [](const Order& order) { return order.kind == OrderKind::ArrestEscort; };
            const auto detail = [&](const Order& order) {
                return escort(order) && (order.flags & kOrderFbiDetail) != 0;
            };
            auto& pending = s.q.pending_mutable();
            // REDUCTION: the F.B.I. detail is represented by the officer
            // carrying its order. A regular agent is not the detail.
            if (head.raw_tag == 18 || head.raw_tag == 20 ||
                (s.q.current() && detail(*s.q.current())) ||
                std::any_of(pending.begin(), pending.end(), detail)) {
                movement.record_remove(head.marker1, static_cast<std::uint32_t>(s.entity_index) + 1);
                head.marker1 = 0;
                if (s.q.current() && escort(*s.q.current())) {
                    movement.cancel_goto(s.entity_index);
                    delete_current(s.entity_index);  // no queue promotion on this path
                }
                pending.erase(std::remove_if(pending.begin(), pending.end(), escort), pending.end());
            }
        }
    }
    // Also cover an order uncovered outside the normal completion path.
    resume_walk(s, movement);
    // Round 9: goal 12 is on the order's goal list (+0x54): a new current order
    // (done, deleted, replaced) has none.
    if (s.stop12 && s.stop12_gen != s.q.generation()) {
        s.stop12 = false;
        s.stop12_hold = false;
        s.stop12_crew = false;
        s.stop12_count = 0;
        s.stop12_target1 = 0;
    }
    // Order-report watch, out-of-tick half: an assign that
    // made an idle member's order CURRENT (plan release / player issue
    // between ticks) is the retail Msg_OrderStarting moment ("I'm about
    // to start the %s order." — 0x481670's exec-begin site).
    if (slot_i < gen_shadow_.size() &&
        s.q.generation() != gen_shadow_[slot_i]) {
        // obs-1a: only a LIVING sender reports (dead slots clear below).
        if (s.entity_index < all.size() && all[s.entity_index].alive &&
            s.q.has_current() &&
            s.q.current()->priority_notice() &&
            !internal_move(*s.q.current(), s.stop12 && s.stop12_hold))
            telegram_event(TelegramKind::OrderStarting,
                           s.entity_index + 1,
                           static_cast<std::uint8_t>(s.q.current()->kind));
        gen_shadow_[slot_i] = s.q.generation();
    }
    Order* o = s.q.current_mutable();
    // SHOOT-ANIM: a shoot goal that left without its put-away (the order cleared,
    // replaced or ended under him) gives his walk back.
    // Lane squads r12: nor does a class-18 head's own squad Kill (goal 26, run by the look
    // pass: police_squad_kill_update) hold a shoot pin: the shoot goal (kOrderPoliceShoot) the
    // head had on top of it is gone, and the pin it left stood frozen in the aim pose for
    // weeks (sim6_no_police_officer_stuck_over_two_weeks, officer pinned at action 8 with his
    // pursuit's walk directed and never stepped).
    const bool squad_own_kill =
        o && o->kind == OrderKind::KillPerson &&
        (o->flags & (kOrderPoliceShoot | kOrderSquadCopy)) == 0 &&
        s.entity_index < all.size() && all[s.entity_index].raw_tag == 18 &&
        world_.police_squads &&
        world_.police_squads->find(static_cast<std::uint32_t>(s.entity_index) + 1);
    // Nor does a man's copy of his squad's chase: 0x744930 takes his goals down to goal 6.
    const bool squad_chase_copy =
        o && o->kind == OrderKind::KillPerson && (o->flags & kOrderSquadCopy) != 0 &&
        (o->flags & kOrderPoliceShoot) == 0 && s.entity_index < all.size() &&
        is_police_tag(all[s.entity_index]);
    if (s.shoot_pinned &&
        (!o || squad_own_kill || squad_chase_copy ||
         (o->kind != OrderKind::KillPerson && o->kind != OrderKind::Shoot)))
        shoot_pin(s, movement, false);
    // Round 10 (goal 12, the holds): a holder's Stop (hold_stop12) is the only
    // goal of the held man's emptied order. It runs on his person update (0x5D2740 case 0xC)
    // once the walk to his spot (0x407068, pushed over it) is over, and his order executes
    // nothing under it. It goes with the hold: a man let go (bit 0x80 cleared), held
    // standing, put in custody (off the map), dead or burning has none.
    // Lane squads r16 (0x4E13F0): a victim's +0x114 man's Stop, pushed at the answer
    // before the contest, is the only goal of his emptied order the same way, but no hold ends
    // it: retail flushes it only with the goal list (a new order: the generation test above) or
    // when the count is spent, so it stands through a contest the captor loses. The submit arm
    // (0x4E1790) turns it into the hold (stop12_hold, his `arrested`). A dead, burning,
    // off-map or jailed man has none.
    if (s.stop12 && s.stop12_crew && s.stop12_gen == s.q.generation() &&
        s.entity_index < all.size()) {
        Entity& he = all[s.entity_index];
        if (he.alive && !he.burning && !he.custody && he.on_map()) {
            if (person_update_ && !movement.goto_active(s.entity_index))
                (void)stop12_update(s, he, movement, rng);
            return;
        }
        s.stop12 = false;
        s.stop12_crew = false;
        s.stop12_count = 0;
        s.stop12_target1 = 0;
    }
    // 0x74A360: the later timed Stop sits above the cuff
    // (0x565C30). Leave its facing goal intact underneath.
    if (s.lead_stop && s.stop12_hold && s.stop12 && s.stop12_gen == s.q.generation() &&
        s.entity_index < all.size() && all[s.entity_index].arrested &&
        all[s.entity_index].on_map() && !all[s.entity_index].custody) {
        if (person_update_) (void)waiting(s.lead_stop);
        return;
    }
    if (s.stop12 && s.stop12_hold && s.stop12_gen == s.q.generation() &&
        s.entity_index < all.size()) {
        Entity& he = all[s.entity_index];
        if (he.arrested && !he.held_standing && !he.custody && he.alive && !he.burning &&
            he.on_map()) {
            if (person_update_ && !movement.goto_active(s.entity_index))
                (void)stop12_update(s, he, movement, rng);
            return;
        }
        // Early release also removes the sole goal. Never park a replacement
        // order or the crew's separate Stop (0x4E13F0).
        if (o && !s.stop12_crew && o->kind == OrderKind::GoTo)
            s.q.current_mutable()->kind = OrderKind::Stand;
        s.stop12 = false;
        s.stop12_hold = false;
        s.stop12_crew = false;
        s.stop12_count = 0;
        s.stop12_target1 = 0;
    }
    if (!o) {
        // 0x4C3DD0 with no current order (+0x54 null).
        if (!person_update_) return;
        if (s.entity_index < all.size() && all[s.entity_index].beaten_week == Entity::kBeatenLeaves &&
            all[s.entity_index].flee_from1 == 0 && !bout_holds_orders(s.entity_index) &&
            beaten_goes_home(slot_i, movement, entities, rng))
            return;
        idle_home_4c3dd0(slot_i, movement, entities, rng);
        return;
    }
    if (s.entity_index >= all.size()) { s.q.clear(); return; }
    Entity& e = all[s.entity_index];
    // A burning man (life state 4) executes nothing, but his order
    // stays: 0x5DC080 pushes goal 9 over his +0x54 order (and makes one when he has
    // none), and the vt+0x30 at the run's end (0x496FF0 / 0x4C7700, whose gate
    // takes the state 0x20000000) still copies it to his heir (0x4C8450). The order
    // goes with the corpse once tick_burning has dropped him.
    if (e.burning) return;
    // Life-state gate (Person_Update: dead/dying actors execute
    // nothing; the goal stack is released with the corpse). Relevant
    // since reactive combat: shooters can now die mid-order.
    if (!e.alive) {
        // 0x7450F0 still needs +54 and +78 at the handover.
        if (e.raw_tag == 18 && world_.police_squads &&
            world_.police_squads->find(s.entity_index + 1)) return;
        // 0x4C7DE0 for a dead reporter (+0x24 & 0x38000000)
        // reports the current order with code 4 ("I lost some hood")
        // and then every queued order but ReturnToBase (kind 16, the
        // L120 loop) with the same v2 = 4.
        if ((o->flags & kOrderReport) && !internal_move(*o, s.stop12 && s.stop12_hold))
            log_order_result(s.entity_index, e, o->kind, o->dest_col,
                             o->dest_row, kResultReporterDead, {},
                             o->target_index1, &o->area, o->serial, true, order_terms(*o));
        for (const Order& p : s.q.pending())
            if (p.kind != OrderKind::ReturnToBase &&
                (p.flags & kOrderReport) && !internal_move(p, false))
                log_order_result(s.entity_index, e, p.kind, p.dest_col,
                                 p.dest_row, kResultReporterDead, {},
                                 p.target_index1, &p.area, p.serial, true, order_terms(p));
        s.q.clear();
        s.leg_active = false;
        s.phase = 0;   // The arrest stage dies with the officer
        e.squad.clear();   // The members leave at their tick
        e.squad_released = false;
        if (slot_i < gen_shadow_.size())
            gen_shadow_[slot_i] = s.q.generation();
        return;
    }
    // S32: the person-update cadence. Every order exec runs inside a
    // person's Update, vt+0x4C: Person_Tick 0x4C3DD0 for class 28 (vtable 0x77EF60
    // +0x4C = 0x405FB5) and through 0x496DF0 for class 31 (0x77E848 +0x4C = 0x401A5A,
    // the head's own exec, then his members' vt+0x4C); tag 26 0x4BF5D0 (0x77EC80 +0x4C
    // = 0x407C25), tag 27 0x75E0E0 (0x782568 +0x4C = 0x404660) and the hood's goal
    // runner 0x6F22D0 (0x781878 +0x4C = 0x4066C7) sit in the same slot. 0x663EF0 walks
    // the vt+0x4C lists only while city+0x86F8 is set and clears it; a tick with it
    // clear only sets it. So the execs, their timers (the order +8 words,
    // less the speed byte per call: waiting / cooling here), the squad members' goal
    // runs and the leader's hold step once per person update, every other tick. Person_Tick
    // runs the goal runner 0x6F22D0 in the same call (L163, L952), so the exec steps on the
    // tick the World's movement does (person_update_, the World's heavy flag; not the
    // choreography's alternator, which sits on the other tick). The dead reporter's report
    // above stays on every tick (the recode's list upkeep).
    if (!person_update_) return;
    // Ahead of a meeting's Stop, which he leaves too.
    if (e.beaten_week != 0 && !bout_holds_orders(s.entity_index) && (e.flee_from1 == 0 || e.flee_walk) &&
        beaten_goes_home(slot_i, movement, entities, rng))
        return;
    // gapai: the meeting's head Stop (0x49C1A0's 0x565C30(0, n)) holds every goal under it.
    if (s.lead_stop > 1 && rng.imported_play()) meeting_idle_step(e, movement, rng);
    if (waiting(s.lead_stop)) return;
    // Goal 13 sits on top of the order, which waits under it.
    if (bout_holds_orders(s.entity_index)) return;
    // Carry r12: goal 5's straight run is on top of his goal list, so the
    // order's executors wait (0x5DBF30 emptied the list and pushed the goal); the walk phase's
    // GoTo is the current order and runs.
    if (e.flee_from1 != 0 && !e.flee_walk) return;
    // A squad member runs goals only (0x6F22D0); a leader
    // whose squad has not gathered holds on the wait-forever Stop.
    if (e.squad_leader1 != 0 && run_squad_member(s, e, movement, entities, rng))
        return;
    // Steps 2-4: 0x4E2240's Stop(1, 0) on the street dispatch's leader, under his
    // walk to the ring spot when he had one. The class 28 / 31 goal-1 arm of 0x4C3DD0
    //sets +8 := 1 once his vt+0xD0 (0x4C5F70) holds; the Stop ends and the
    // order's exec runs. (The dispatch's leader is always class 28 or 31: 0x6DA6D0 L1186.)
    if (s.gather_stop && s.gather_gen != s.q.generation()) s.gather_stop = false;
    if (s.gather_stop) {
        if (s.gather_col != 0xFFFF) {
            if (!s.leg_active) {
                movement.ensure_agent(s.entity_index);
                if (movement.order_goto(s.entity_index, s.gather_col, s.gather_row)) {
                    movement.set_dest_sub(s.entity_index, s.gather_sx, s.gather_sy);
                    s.leg_active = true;
                    return;
                }
                s.gather_col = 0xFFFF;
            } else if (movement.goto_done(s.entity_index)) {
                s.leg_active = false;
                s.gather_col = 0xFFFF;
            } else {
                return;
            }
        }
        if (!((e.raw_tag == 28 || e.raw_tag == 31) && squad_gathered(e))) return;
        s.gather_stop = false;
    }
    if (!e.squad.empty() && hold_for_squad(s, e, *o, movement, entities))
        return;
    // A chase whose leg gave up last tick (chase_target): the approach-fail
    // completion, Msg_OrderFailed and done. The person pursuits
    // (Tail, Kidnap, Assault, Recruit) never set it (0x5DF4C0 re-walks), so
    // this is the non-pursuit callers' arm (Kill, Shoot, Intimidate, ...).
    if (s.chase_gave_up) {
        s.chase_gave_up = false;
        if (s.chase_gave_up_gen == s.q.generation()) {
            if (o->kind != OrderKind::TailPerson)
                push_feedback(s.entity_index, o->kind, kRefusalNone);
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.q.complete_current();
            return;
        }
    }
    // Dispatch snapshot for the in-tick half of the report watch: the
    // current order's kind + report eligibility + the feedback mark.
    const OrderKind kind_before = o->kind;
    const std::uint16_t dc_before = o->dest_col, dr_before = o->dest_row;
    const std::uint32_t target_before = o->target_index1;
    const std::int32_t money_before = o->money;
    // The order copy's area for the result node (0x437DC0).
    // An area order that has not seeded its area yet (the single-cell
    // job card, a planted order) carries its 0x5B8DC0 record of the one point already in
    // retail, which 0x4D2060 walks if it ends on this tick.
    OrderArea area_before = o->area;
    if (area_before.empty() && o->kind == OrderKind::IntimidatePerson &&
        area_cell_kind(*o)) {
        Order seeded = *o;
        seed_area(seeded);
        area_before = seeded.area;
    }
    const std::uint16_t serial_before = o->serial;
    const OrderTerms terms_before = order_terms(*o);
    const std::uint32_t flags_before = o->flags;     // The 0x4C5D70 gate
    const bool reportable_before = telegram_order_reportable(*o);
    const bool internal_before = internal_move(*o, s.stop12 && s.stop12_hold);
    const std::size_t fb_mark = feedback_.size();
    // The queue as the executor finds it (see the watch below).
    const std::uint32_t gen_dispatch = s.q.generation();
    const std::size_t pend_dispatch = s.q.pending_count();

    switch (o->kind) {
        case OrderKind::AdjustProtection:
            // Kind 5 executes instantly at the lieutenant (spec §5).
            seed_area(*o);   // The one-block record, if not yet set
            apply_protection_level(e, *o);
            s.q.complete_current();
            break;
        case OrderKind::GoTo:
        case OrderKind::ReturnToBase:
        case OrderKind::BuyPremises:
        case OrderKind::RunBusiness:
        case OrderKind::WorkAtBusiness:
        case OrderKind::DeliverMoney:
        case OrderKind::SetUpBusiness: {
            // Lane squads r12: a man's walking copy of his squad's escort (0x746950 phases 0 /
            // 1 route each +0x98 man after the head, 0x401B5E from his own Pos, and the hand-off
            // vt+0xC8 copies the head's goals): he walks to the cell, then his goal list is
            // empty and his Update parks him (0x516A70: Stop(1, 0), kind := 4). The
            // squad's men test (vt+0xD0, police_squad_men_idle) reads him as busy meanwhile.
            if (o->kind == OrderKind::GoTo &&
                (o->flags & (kOrderSquadCopy | kOrderPoliceSquad)) ==
                    (kOrderSquadCopy | kOrderPoliceSquad) &&
                is_police_tag(e)) {
                movement.ensure_agent(s.entity_index);
                movement.set_controlled(s.entity_index, true);
                if (!s.leg_active) {
                    if (movement.order_goto(s.entity_index, o->dest_col, o->dest_row)) {
                        movement.set_dest_sub(s.entity_index, o->dest_sub_x, o->dest_sub_y);
                        s.leg_active = true;
                    } else {
                        park_squad_copy(s);   // no route: he stands
                    }
                } else if (movement.goto_done(s.entity_index)) {
                    s.leg_active = false;
                    park_squad_copy(s);
                }
                break;
            }
            // P6: a meeting walker whose walk is spent stands on
            // 0x4C3DD0 case 1's Stop(1, 0). A hood's runner 0x6F22D0 never ends a wait-byte
            // Stop: he stands until his +0x54 is replaced (a squad copy, 0x4D7B90). A class
            // 28 / 31 man's 0x4C3DD0 goal switch (case 1) sets its count +8 := 1
            // when the order's kind byte is not 4 and his own vt+0xD0 (0x4C5F70) holds; the
            // Stop then ends and the order's exec runs. REDUCTION (named): the exec is the
            // recode's GoTo (it walks to the place he stands on, then its arrival arms) -
            // 0x4CB870's phase run on the record's old phase bits is not modelled.
            if (o->kind == OrderKind::GoTo && (o->flags & kOrderMeetStop) != 0 &&
                (o->flags & kOrderMeetWalk) == 0) {
                if (!((e.raw_tag == 28 || e.raw_tag == 31) && squad_gathered(e))) break;
                o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderMeetStop);
            }
            // (1): the Buy exec's 500-tick stand on a vacant site
            // (0x4CC470 phase 3, below). The exec runs on an empty goal stack, so the
            // done-bit arm (0x4C5D70, the next order) waits for the Stop to pop.
            if (o->kind == OrderKind::BuyPremises && o->phase() == 4) {
                // 0x4CC470: done with person +0x150 set stands.
                if (e.buy_posted && !e.post_cleared) break;
                if (waiting(s.wait_ticks)) break;
                // The vacant site's Stop ends and the
                // done path 0x4C5D70 runs; its record waits on the lieutenant's +0x258
                // book (0x4C5D70 -> 0x495770) for the rollover's walk (0x49B700
                // case 6, @0x49B8B5). The exec and the walk are the same for every gang.
                // The record goes to his +0xC0 (book_on_team).
                (void)book_at_order_end(static_cast<std::uint32_t>(s.entity_index) + 1, *o,
                                        "buy");
                s.q.complete_current();
                break;
            }
            // (lane ORD7): a posted Run Business / Set Up man (phase 2 and the done
            // bit, set at the arrival below) stands with his order alive until the
            // rollover's report settles it (0x4CC070 LABEL_29 / 0x4CCEF0: the
            // done branch at phase 2 is +0x150 |= 1, 0x565C30(1, 0) and vt+0x80).
            if ((o->kind == OrderKind::RunBusiness || o->kind == OrderKind::SetUpBusiness) &&
                o->phase() == 2 && (o->flags & kOrderDone) != 0)
                break;
            // r15: 0x4CE040 phase 3. On the countdown's first tick
            // (crime.txt row +0 == the order's +8) the local gang's man barks 19 (+ 63 in the
            // target's voice); the +8 then drops by tickScale (city+0x16D8) while it is > 0;
            // at <= 0 the done bit and the type-12 press record 0x438F60 (thunk 0x408792,),
            // then the done path 0x4C5D70 (0x402040 -> 0x495770) books
            // the order on his head's +0x258 book and frees him (book_at_order_end). The
            // record's amount is the order's +0x20 (Order::money, fixed at the arrival).
            // r17: phase 1 (the walk-in, the Wait hold) and phase 2 (the entry) are ported at the
            // arrival and above. REDUCTION: the done path runs in the done-bit tick (retail:
            // the next one).
            // r17: 0x4CE040 case 2: phase 3 and 0x665A90, the entry
            // fight at the order's position, on the next update after the walk-in's phase 1
            // (no wait for the walk). REDUCTION (as Extort's / Collect's): the entry reads the
            // order position, not a goal.
            if (o->kind == OrderKind::DeliverMoney && o->phase() == 2 &&
                (o->flags & kOrderDone) == 0) {
                o->set_phase(3);
                Entity shop_pos;
                shop_pos.fine_col = o->dest_col;
                shop_pos.fine_row = o->dest_row;
                shop_pos.sub_x = o->dest_sub_x;
                shop_pos.sub_y = o->dest_sub_y;
                (void)resolve_enter_building(s, e, *o, shop_pos, entities, rng);
                break;
            }
            if (o->kind == OrderKind::DeliverMoney && o->phase() == 3 &&
                (o->flags & kOrderDone) == 0) {
                if (o->timer == crime_time(OrderKind::DeliverMoney, 166))
                    push_donate_bark(s.entity_index, e, o->target_index1);
                if (o->timer > 0) {
                    o->timer = static_cast<std::int16_t>(o->timer - tick_scale_);
                    break;
                }
                NewsEvent ev;   // {u8 gang, i32 $} (0x438F60)
                ev.type = 12;
                ev.gang = static_cast<std::uint8_t>(e.gang);
                ev.amount = o->money;
                book_news_event(ev);
                o->flags = static_cast<std::uint32_t>(o->flags | kOrderDone);
                (void)book_at_order_end(static_cast<std::uint32_t>(s.entity_index) + 1, *o,
                                        "donate");
                s.q.complete_current();
                break;
            }
            // Carry r11 (3.E): the flee host's 0x100 phase-0 arm. Once, on the update the host
            // starts (no walk yet, no flee run over it, not riding), the point the man backs off to is
            // held as the order's door point (the RTB trip's form), and the order's own dest (0 / 0,
            // retail's dest words) is never walked.
            if (o->kind == OrderKind::GoTo && (o->flags & kOrderFleeHost) != 0 &&
                o->door_col == 0xFFFF && !s.leg_active && e.flee_from1 == 0 &&
                !(world_.driving && world_.driving->riding(s.entity_index))) {
                int pc = e.fine_col, pr = e.fine_row;
                flee_host_point_4CB870(e, entities, movement, rng, pc, pr, o->door_sx, o->door_sy);
                o->door_col = static_cast<std::uint16_t>(pc);
                o->door_row = static_cast<std::uint16_t>(pr);
            }
            std::uint16_t dc = o->dest_col, dr = o->dest_row;
            // 0x4E0AB0's trip to the 0x60B2D0 point (the door point) is
            // walked first; the exec proper (0x4CED60) runs once it is spent.
            const bool rtb_trip =
                o->kind == OrderKind::ReturnToBase && o->door_col < 0xFFFE;
            if (o->kind == OrderKind::ReturnToBase && !rtb_trip) {
                // 1a: the exec reads only order +0x14, which each issuer writes
                // (0x4CED60, 0x4BF5D0 L457, 0x75E0E0 L524). CHOICE (until the idle
                // issuers land): an order issued with no target (the fire evacuation) still
                // reads the slot's anchor, as before.
                if (dc == 0xFFFF) {
                    dc = s.anchor_col;
                    dr = s.anchor_row;
                }
                // (3): the ReturnToBase execs of classes 26 / 27
                // / 28 and the class-31 head (0x4BF5D0 L457, 0x75E0E0 L526, 0x4CED60 L74;
                // 0x496DF0 runs 0x4C3DD0 for a lieutenant heading his own team)
                // scatter the order's target +0x14 by 0x60B040(25) at phase 0 when the man's
                // +0x84 holds 0x800000 (a watched AI rival, Entity::watch_scatter), once; the
                // phase is then 1 whether or not a cell was found (0x4CED60 L87). Phase 1 keeps
                // the (scattered) cell.
                // 0x4CED60 reads its gate (L67) before the scatter (L74).
                if (exec_gate_applies(e, *o) &&
                    !(s.gate_state != 0 && s.gate_gen == s.q.generation()) && !s.leg_active &&
                    !(world_.driving && world_.driving->riding(s.entity_index)) &&
                    !squad_gathered(e))
                    break;
                if (o->phase() == 1) {
                    dc = o->dest_col;
                    dr = o->dest_row;
                } else if (o->phase() == 0 && dc != 0xFFFF) {
                    if (e.watch_scatter &&
                        (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 28 ||
                         e.raw_tag == 31)) {
                        int sc = dc, sr = dr;
                        if (watch_scatter_point(world_.grid, world_.civilians, movement, rng,
                                                sc, sr)) {
                            dc = static_cast<std::uint16_t>(sc);
                            dr = static_cast<std::uint16_t>(sr);
                            o->dest_col = dc;
                            o->dest_row = dr;
                            o->dest_sub_x = 48;
                            o->dest_sub_y = 48;
                        }
                        o->set_phase(1);
                    }
                }
                // 6: no SetWeapon(0) here. 0x4E0AB0 (the bout / kidnap / assault
                // aftermath, not this exec) unarms him and his +0x114 men; an idle walk home
                // keeps the gun (0x4CED60 / 0x4BF5D0 never call 0x6F9970).
            }
            // (Buy) extended by the partial-effect
            // probe to the WHOLE family: every kind here either claims
            // an effect at the destination (Extort/Buy/Run/Deliver/
            // SetUp) or IS the walk (GoTo/Return/Work) — a leg that
            // ends short of the destination must report the retail
            // exec's route/door-fail Msg_OrderFailed arm (0x40818E
            // wires in 0x4CB870 GoTo / 0x4CC470 Buy / 0x4CC070 Run /
            // 0x4CE040 Donate / 0x4CCEF0 SetUp; retail Return/Work
            // carry no fail arm because their execs RE-PLAN forever —
            // the recode completes instead of wedging, so the honest
            // wire is the failure line, never a false "completed").
            const auto fail_unsettled = [&](const char* why) {
                sim_log("orders: g%d '%s' FAILED short of (%u,%u) - %s",
                        e.gang, order_name(o->kind), dc, dr, why);
                push_feedback(static_cast<std::uint32_t>(s.entity_index),
                              o->kind, kRefusalNone);
            };
            if (dc == 0xFFFF) {              // spec: no dest -> complete now
                // P6: a meeting walker's Stop(1, 0) stays with no walk over it.
                if ((o->flags & kOrderMeetStop) != 0) {
                    o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderMeetWalk);
                    s.leg_active = false;
                    break;
                }
                s.q.complete_current();
                s.leg_active = false;
                break;
            }
            // Steps 2-4 (teamsched round 11): the exec's own gate (see
            // exec_gate_kind; GOCS v268). Phase 0 reads vt+0xD0 after the unset-place exit
            // and before the door point and the walk (0x4CB870); a closed gate is
            // LABEL_39's Stop(1, 0) with the order kept in its phase. Phase 1 reads it when
            // the walk is spent, before the arrival work (0x4CB870 L99). Not the
            // meeting walker's walk (0x4C3DD0 case 1's goals) nor 0x4E0AB0's door trip, whose
            // 0x4C5810 (L61) reads no gate but copies the walk to the men all the same.
            const bool copies = (o->flags & kOrderMeetWalk) == 0 && exec_gate_applies(e, *o);
            const bool gate = copies && !rtb_trip;
            if (s.gate_state != 0 && s.gate_gen != s.q.generation()) s.gate_state = 0;
            int gate_arrival = -1;   // phase 1 open on a spent walk: 1 arrived, 0 short
            if (s.gate_state == 2 || s.gate_state == 3) {
                if (gate && !squad_gathered(e)) break;
                gate_arrival = s.gate_state == 2 ? 1 : 0;
                s.gate_state = 1;
            }
            if (gate && s.gate_state == 0 && !s.leg_active &&
                !(world_.driving && world_.driving->riding(s.entity_index)) &&
                !squad_gathered(e))
                break;
            // The GoTo exec 0x4CB870 (phase 0,
            // @0x4CBA2B-@0x4CBA7F) converts a destination inside a building
            // (0x6064C0) IN PLACE with 0x607530 (CivilianDirector::gang_door, gang =
            // +0x84 & 0x1F), then 0x4C5810 decides the car against that point and pushes
            // the walk to it (0x568870 -> 0x564060, which finds no building there), then
            // restores +0x14. The point is kept on the order (Order::door_col, GOCS v83)
            // so the car's fetch and the walk after the ride keep it. No door found: the
            // walk keeps 0x564060's own door arm (walk_to_door below).
            bool door_pt = false;
            if (o->kind == OrderKind::GoTo) {
                const bool riding_now =
                    world_.driving && world_.driving->riding(s.entity_index);
                if (o->door_col == 0xFFFF && !s.leg_active && !riding_now && world_.grid &&
                    world_.civilians) {
                    const Cell* bc = world_.grid->at(dc, dr);
                    if (bc && bc->type >= 1 && bc->type <= 11) {
                        CivilianDirector::DoorPoint d;
                        const int gang = (e.gang >= 0 && e.gang < kMaxGangs) ? e.gang : 15;
                        if (world_.civilians->gang_door(dc, dr, gang, movement, rng, d)) {
                            o->door_col = static_cast<std::uint16_t>(d.col);
                            o->door_row = static_cast<std::uint16_t>(d.row);
                            o->door_sx = static_cast<std::int8_t>(d.sub_x);
                            o->door_sy = static_cast<std::int8_t>(d.sub_y);
                        } else {
                            o->door_col = 0xFFFE;
                        }
                    }
                }
                door_pt = o->door_col < 0xFFFE;
            }
            if (rtb_trip) door_pt = true;
            // Business destinations are built cells: walk to the nearest
            // pavement anchor around them instead.
            std::uint16_t wc = dc, wr = dr;
            if (door_pt) {
                wc = o->door_col;
                wr = o->door_row;
            } else if (!movement.walkable(dc, dr)) {
                bool found = false;
                for (int radius = 1; radius <= 2 && !found; ++radius) {
                    for (int dy = -radius; dy <= radius && !found; ++dy) {
                        for (int dx = -radius; dx <= radius && !found; ++dx) {
                            const int m = std::max(dx < 0 ? -dx : dx,
                                                   dy < 0 ? -dy : dy);
                            if (m != radius) continue;
                            if (movement.walkable(dc + dx, dr + dy)) {
                                wc = static_cast<std::uint16_t>(dc + dx);
                                wr = static_cast<std::uint16_t>(dr + dy);
                                found = true;
                            }
                        }
                    }
                }
                if (!found) {
                    // P6: no walk goals for a meeting walker (an
                    // off-map ring place): a man's Stop(1, 0) is on top at once.
                    if ((o->flags & kOrderMeetWalk) != 0) {
                        o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderMeetWalk);
                        if ((o->flags & kOrderMeetStop) != 0) break;
                    }
                    fail_unsettled("no pavement anchor");
                    s.q.complete_current();  // unreachable premises
                    break;
                }
            }
            // Travel-mode decision (ai_Person_BeginTravel 0x4BFE00):
            // with a gang car reachable and the destination far, the
            // person drives — the driving system walks them to the car,
            // hides them aboard, drives, parks, and lets them out near
            // the destination; the walk leg below resumes from there.
            // P6: 0x4C3DD0 case 1's walk is 0x568870 case 0's goals
            // (0x407068 = 0x564060): no car decision (0x4C5810 is the exec's, which waits
            // under them).
            const bool meet_walk = (o->flags & kOrderMeetWalk) != 0;
            if (gate_arrival < 0 && !s.leg_active && world_.driving && !meet_walk) {
                if (world_.driving->riding(s.entity_index) &&
                    !world_.driving->cancel_stale_fetch(
                        s.entity_index, wc, wr, entities, movement))
                    break;   // committed ride / this order's own fetch
                if (world_.driving->maybe_start_journey(
                        entities, s.entity_index, wc, wr, movement)) {
                    // 0x4C5810: the car arm makes no vt+0xC8 copy.
                    if (copies) gate_copy(s, e, *o, wc, wr, true);
                    break;
                }
            }
            if (gate_arrival < 0 && !s.leg_active) {
                // Indoor units step out via the pavement ring first (the
                // civilian director's exit model), then walk. S39 (C18.2): a
                // building whose door the scan finds is left by that door
                // (0x564060 -> 0x6071E0; the walk's plan sets him down there,
                // MovementSystem::door_start).
                if (!movement.walkable(e.fine_col, e.fine_row) &&
                    !movement.door_start(e.fine_col, e.fine_row)) {
                    bool out = false;
                    for (int radius = 1; radius <= 2 && !out; ++radius) {
                        for (int dy = -radius; dy <= radius && !out; ++dy) {
                            for (int dx = -radius; dx <= radius && !out; ++dx) {
                                const int mm = std::max(dx < 0 ? -dx : dx,
                                                        dy < 0 ? -dy : dy);
                                if (mm != radius) continue;
                                if (!movement.walkable(e.fine_col + dx,
                                                       e.fine_row + dy))
                                    continue;
                                e.fine_col = static_cast<std::uint16_t>(
                                    e.fine_col + dx);
                                e.fine_row = static_cast<std::uint16_t>(
                                    e.fine_row + dy);
                                e.sub_x = 48;
                                e.sub_y = 48;
                                out = true;
                            }
                        }
                    }
                    if (!out) {
                        fail_unsettled("sealed start building");
                        s.q.complete_current();   // sealed building
                        break;
                    }
                }
                movement.ensure_agent(s.entity_index);
                // S39: the GoTo family's walk (0x4CB870 -> 0x568870 -> 0x407068 =
                // 0x564060) ends at a built destination's door point when the scan
                // finds it (walk_to_door); the car's decision above keeps the ring
                // anchor (CHOICE).
                int gc = wc, gr = wr;
                // 0x4CB870: use the converted 0x607530 point if present.
                if (!door_pt) walk_to_door(movement, dc, dr, gc, gr);
                if (!movement.order_goto(s.entity_index, gc, gr)) {
                    if (meet_walk) {   // no walk goals: the Stop (a man's) is on top
                        o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderMeetWalk);
                        if ((o->flags & kOrderMeetStop) != 0) break;
                    }
                    if (rtb_trip) {   // no walk pushed: the exec runs against the HQ
                        o->door_col = 0xFFFF;
                        s.gate_state = 0;
                        break;
                    }
                    fail_unsettled("no route");
                    s.q.complete_current();
                    break;
                }
                if (door_pt) movement.set_dest_sub(s.entity_index, o->door_sx, o->door_sy);
                else if (gc == dc && gr == dr)
                    movement.set_dest_sub(s.entity_index, o->dest_sub_x, o->dest_sub_y);
                s.leg_active = true;
                // 0x4C5810's vt+0xC8 after the walk (phase 0 -> 1).
                if (copies) gate_copy(s, e, *o, gc, gr);
                // (lane gaps1to1 r5): this walk is the walk arm of
                // 0x4C5810 (0x401B5E, vt+0xC8, vt+0x80) in GoTo 0x4CB870 (L190 / L221;
                // its 0x100 arm is 0x401B5E, vt+0xC8, vt+0x80 too), Buy 0x4CC470
                // L64, Run 0x4CC070 L152, Deliver 0x4CE040 L58, Set Up 0x4CCEF0 L195, Work
                // 0x4CEB50 L101, Return 0x4CED60 L92 and the RTB trip 0x4E0AB0 L61: the head
                // holds the order with the walk on top, so his vt+0x80 (0x5D7110; 0x6F65C0 for
                // 28 / 29 / 31) draws rand(0x296) after the copy. Not the street meeting's walk
                // (0x4C3DD0 case 1 pushes 0x568870 alone, no vt+0x80).
                if (!meet_walk && (!movement.goto_done(s.entity_index) ||
                                   walk_parents(s.entity_index)[0] != 0))
                    (void)rng.next_u32();   // vt+0x80 0x5D7110 L86
            } else if (gate_arrival >= 0 || movement.goto_done(s.entity_index)) {
                const bool arrived = gate_arrival >= 0
                                         ? gate_arrival == 1
                                         : movement.goto_arrived(s.entity_index);
                s.leg_active = false;
                // P6: the walk goals are spent (arrived or not);
                // a man's Stop(1, 0) is on top now (the hold at the case's head). The
                // leader's order has no Stop: its exec runs, as before.
                if (meet_walk) {
                    o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderMeetWalk);
                    if ((o->flags & kOrderMeetStop) != 0) break;
                }
                if (rtb_trip) {
                    // The trip's goals are spent (reached or not): the
                    // exec 0x4CED60 takes over against the HQ at the next step, its phase 0 with
                    // the wait for the men.
                    o->door_col = 0xFFFF;
                    s.gate_state = 0;
                    break;
                }
                // Phase 1's gate (LABEL_39 until every man is parked).
                if (gate_arrival < 0 && gate && !squad_gathered(e)) {
                    s.gate_state = static_cast<std::uint8_t>(arrived ? 2 : 3);
                    s.gate_gen = s.q.generation();
                    break;
                }
                bool stand = false;   // The Buy's 500-tick stand
                if (!arrived) fail_unsettled("walk gave up");
                // (2): 0x4CC470 phase 1 runs 0x4046A6 = 0x609F40 on the
                // order's position (ecx = order +0x14, a2 = the gang +0x84 & 0x1F,
                // @0x4CC574-@0x4CC587) when the walk is spent (the exec runs on an empty
                // goal stack), before 0x40764E = 0x4DD1B0: a site it refuses ends the order
                // (the local gang's 4 + rand() % 2 bark, Msg_OrderFailed 0x40818E for flags
                // & 0xA0, the done bit) with no arrival work. REDUCTION: the recode's
                // arrival stands for the phase-1 tick (its walk-gave-up arm stays its own).
                // (lane ORD7): the Run Business / Donate / Set Up execs take the same
                // phase-1 pair, 0x4046A6 = 0x609F40 and 0x40764E = 0x4DD1B0 (0x4CC070,
                // 0x4CE040, 0x4CCEF0 phase 1), with the same failed arm.
                const bool site_kind = o->kind == OrderKind::BuyPremises ||
                                       o->kind == OrderKind::RunBusiness ||
                                       o->kind == OrderKind::DeliverMoney ||
                                       o->kind == OrderKind::SetUpBusiness;
                if (arrived && site_kind && world_.civilians &&
                    !world_.civilians->buy_site_gate(o->dest_col, o->dest_row,
                                                     (e.gang >= 0 && e.gang < kMaxGangs) ? e.gang
                                                                                 : 15,
                                                     movement, rng)) {
                    fail_unsettled("0x609F40 refused the site");
                } else if (arrived) {
                    // (0x4DD1B0): completing the movement leg
                    // into the order's destination cell reveals it to
                    // the walker's gang — the workhorse writer (goto /
                    // visit / business-call arrivals).
                    reveal_arrival(e, dc, dr);
                    switch (o->kind) {
                        case OrderKind::BuyPremises: {
                            // (1): 0x4CC470 phase 3: on a
                            // site no gang holds (vt+0x58(0..3)), a vacant cell
                            // (vt+0xDC) plants 0x40124E = 0x565C30(0, 500), a timed
                            // Stop on the man, where an occupied one sets his +0x150
                            // bit 0 (the posted runner); then phase 4 and the done bit.
                            // The recode's settle runs here (its arrival reduction),
                            // so the site is read before it: a vacant non-Lot
                            // (ClosedShell) or a Lot (every Lot is vacant, 0x5274F0).
                            const BuyTarget pre =
                                world_.grid ? buy_target_class(*world_.grid, o->dest_col,
                                                               o->dest_row)
                                            : BuyTarget::No;
                            // (V4.1, C24.1)
                            // (C24.4: g0's 0x48E140 runs the same walk): no Buy is settled
                            // here, the human's included. The exec 0x4CC470 never calls the
                            // settle: at phase 3 it sets phase 4 (@0x4CC7F7) and the done
                            // bit, a vacant site takes the Stop(0, 500) and any other site
                            // posts the man (+0x150 |= 1, @0x4CC7D2), whose done branch
                            // then stands on 0x565C30(1, 0) and vt+0x80 with the order
                            // alive (@0x4CC8A4). The settle 0x4CC8F0 runs at the rollover
                            // (settle_week_buys). 0x4CC470 sets done in
                            // both arms. Only an occupied Buy posts the man.
                            if (pre != BuyTarget::No) {
                                o->set_phase(4);
                                if (pre == BuyTarget::ClosedShell || pre == BuyTarget::Lot)
                                    s.wait_ticks = 500;
                                else {
                                    e.buy_posted = true;
                                    e.post_cleared = false;
                                }
                                o->flags |= kOrderDone;
                                stand = true;
                                break;
                            }
                            settle_buy(s.entity_index, entities, *o);
                            break;
                        }
                        // (lane ORD7): none of the three execs calls its settle;
                        // each settle has exactly two callers, the rollover debriefs
                        // 0x4C7DE0 (a member's current order: case 2 at phase 2 ->
                        // 0x401A0F = 0x4CC360; case 9 at phase 2 with +0x514 >= +0x1C ->
                        // 0x402A4A = 0x4CD2E0) and 0x49B700 (the head's +0x258
                        // book: case 8 at phase 3 -> 0x405F6F = 0x4CE3A0; case 9;).
                        // settle_week_buys runs them.
                        case OrderKind::RunBusiness:
                            // 0x4CC070 phase 1: bark 22 for the local gang,
                            // phase 2; phase 2 posts him (+0x150 |= 1) and sets the done
                            // bit; done: he stands (LABEL_29).
                            push_employ_police_bark(s.entity_index, e, 22, 0);
                            o->set_phase(2);
                            o->flags = static_cast<std::uint32_t>(o->flags | kOrderDone);
                            stand = true;
                            break;
                        case OrderKind::DeliverMoney: {
                            // 0x4CE040: phase 1 -> 2 -> 3 (the arrival is the recode's
                            // one tick for phases 1 / 2); phase 3 (the dispatch above) counts
                            // the order's +8 down, bark 19 at its start, then the done bit and
                            // the type-12 press record 0x438F60 (thunk 0x408792).
                            // The done path 0x4C5D70 (0x402040 -> 0x495770) books the
                            // order on his head's +0x258 book and frees him (book_at_order_end:
                            // 0x4C5D70's +0x20 / +0x80 / +0x8000 flag gate and its +0xC0 gate
                            // (book_on_team)). The amount is read here (the order's +0x20; a
                            // recode order with none takes the corner lot's quote).
                            if (o->money <= 0) {
                                const Cell* qc = world_.grid
                                                     ? world_.grid->at(o->dest_col, o->dest_row)
                                                     : nullptr;
                                o->money = Economy::quote_corner_lot(qc ? qc->land_value : 0);
                            }
                            // r17, 0x4CE040 phase 1 (of the pseudo;
                            // the 0x609F40 / 0x4DD1B0 pair above is its test): with the order's
                            // bit 8 (the card's Wait, kOrderNoDistract) clear, 0x4C56E0(10) walks
                            // him onto the business cell (vt+0x8C's animation 0xB is not modelled)
                            // and the phase is 2; with it set, the bit is cleared and 0x4DC130
                            // holds him at the site, the order kept in phase 1 (it takes the
                            // arrival again once released). Phase 2 (the dispatch above) is
                            // phase 3 + the entry 0x665A90.
                            if ((o->flags & kOrderNoDistract) != 0) {
                                o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderNoDistract);
                                Order hold;
                                hold.kind = OrderKind::GuardPosition;
                                hold.flags = kOrderAutoIssued;
                                hold.dest_col = e.fine_col;
                                hold.dest_row = e.fine_row;
                                if (telegram_order_reportable(*o))
                                    telegram_event(TelegramKind::OrderWaiting,
                                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                                   static_cast<std::uint8_t>(o->kind));
                                o->set_phase(1);
                                s.q.preempt(hold);
                                stand = true;   // the hold is his current order now, and it stays
                                break;
                            }
                            // vt+0x8C(dest, 11, 3, 0) is the per-cell stimulus 0x5DD420
                            // (round 18; not an animation): code 11 into the
                            // shop keeper's pending slot, as the Collect arm writes it.
                            stimulus_11_at_dest(s, *o);
                            walk_in_crew_4C56E0(s, *o, movement, entities, rng, 10);
                            o->set_phase(2);
                            stand = true;   // the order stays alive for its countdown
                            break;
                        }
                        case OrderKind::SetUpBusiness: {
                            // 0x4CCEF0 phase 1: the cell at the order's +0x14
                            // must be of type 1 (vt+0x20; a part forwards it): then
                            // 0x40573B(-1), bark 23 for the local gang and phase 2, whose
                            // spent counter sets the done bit and posts him;
                            // done at phase 2: he stands. Else the failed arm
                            // (bark 4 / 5, Msg_OrderFailed, the done bit).
                            const Cell* lc = world_.grid
                                                 ? world_.grid->at(o->dest_col, o->dest_row)
                                                 : nullptr;
                            if (lc && (lc->master_col != 0xFFFF || lc->master_row != 0xFFFF))
                                lc = world_.grid->at(lc->master_col, lc->master_row);
                            if (!lc || lc->type != 1) {
                                fail_unsettled("not a Lot");
                                break;
                            }
                            push_employ_police_bark(s.entity_index, e, 23, 0);
                            o->set_phase(2);
                            o->flags = static_cast<std::uint32_t>(o->flags | kOrderDone);
                            stand = true;
                            break;
                        }
                        default:
                            break;   // GoTo/ReturnToBase/Work: walk only
                    }
                }
                // P2 (site 2, its LABEL_49 arm only): 0x4CB870's done arm
                //for a class 28 / 31 man's GoTo holding 0x20 and 0x80 without
                // 0x8000 or 0x100 - only the meeting GoTo (0x4C3DD0 @0x4C4E02-@0x4C4E1A)
                // carries that pair: Stop(0, 32) on its goal list (`lea ecx,[esi+54h]`
                // @0x4CBC8C), kind := 4, the exec again. He stands 32, then the
                // kind-4 order ends through 0x4C5D70 (0x4C3DD0's default arm; its 0x495770
                // gate fails on 0x80 without 0x8000) and his next update checks him in.
                // REDUCTION (named): the Stop's count is the Stand's own timer (Order::money,
                // the Employ Police stand's form), in ticks. Only on arrival: a walk that
                // gave up ends as before. (LABEL_46 and the neither-bit arm stay held.)
                if (!stand && arrived && o->kind == OrderKind::GoTo &&
                    (e.raw_tag == 28 || e.raw_tag == 31) &&
                    (o->flags & (kOrderReport | kOrderCopy80 | kOrderHandedBack |
                                 kOrderNoDistract)) == (kOrderReport | kOrderCopy80)) {
                    o->kind = OrderKind::Stand;
                    o->money = 32;
                    o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderDone);
                    o->set_phase(0);
                    s.wait_ticks = 0;
                    break;
                }
                // (site 2, its waiting-GoTo arm): 0x4CB870's done arm
                //for the waiting GoTo (0x20 | 0x80 | 0x8000, 0x496310
                // fL719-fL723): 0x402040 -> 0x495770 (his rows -> 2), then kind := 0x1E,
                // the done bit and the phase cleared, 0x8000 kept (@0x4CBCD5): he stands
                // Guard until his group is complete (0x496310's state-2 arm deletes it).
                // 0x4CB870 is the class 28 / 31 GoTo exec.
                constexpr std::uint32_t kWaitGoTo =
                    kOrderReport | kOrderCopy80 | kOrderHandedBack;
                if (!stand && o->kind == OrderKind::GoTo &&
                    (o->flags & kWaitGoTo) == kWaitGoTo &&
                    (e.raw_tag == 28 || e.raw_tag == 31)) {
                    if (world_.team_handback) world_.team_handback(s.entity_index, *o);
                    o->kind = OrderKind::GuardPosition;
                    o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderDone);
                    o->set_phase(0);
                    s.wait_ticks = 0;
                    break;
                }
                // Site 2 (the rest, round 6, after the AI row
                // packing): 0x4CB870's done arm for a class 28 / 31 man's GoTo that
                // is a retail order - not a recode goal (kOrderAutoIssued with no schedule
                // bit: the AI's and the human's records carry 0x20, 0x48F860's |= 0x20 /
                // booked_order; the recode's walk goals do not) and without 0x100 (the
                // recode's bit 8, kOrderNoDistract: ends it through 0x4067D0 =
                // 0x4C5D70, the complete below; squad copies carry it). The waiting GoTo
                // (0x20 | 0x80 | 0x8000) and LABEL_49 (0x20 and 0x80 alone) are above.
                //  - 0x20 xor 0x80 (LABEL_46): kind := 0x1E, the done bit and the
                //    phase cleared, nothing handed back: a booked GoTo record (0x20) or a
                //    street Move copy (0x80, 0x6DA6D0) leaves him standing Guard there;
                //  - neither bit: 0x402040 -> 0x495770 (no 0x20: only the record
                //    +32 copy, which a non-record order has none of), kind := 0x1E, done /
                //    phase cleared, |= 0x8000: a Guard that pokes his team's +0x179 every
                //    32 ticks (0x4CB0C0 phase 1).
                // Only on arrival: a walk that gave up keeps the recode's end (the failure
                // path of 0x4CB870's phases is not this arm).
                {
                    const bool sched20 = (o->flags & kOrderReport) != 0;
                    const bool copy80 = (o->flags & kOrderCopy80) != 0;
                    if (!stand && arrived && o->kind == OrderKind::GoTo &&
                        (e.raw_tag == 28 || e.raw_tag == 31) &&
                        (o->flags & kOrderNoDistract) == 0 &&
                        (sched20 || (o->flags & kOrderAutoIssued) == 0) &&
                        !(sched20 && copy80)) {
                        if (sched20 != copy80) {   // LABEL_46
                            o->kind = OrderKind::GuardPosition;
                            o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderDone);
                            o->set_phase(0);
                            s.wait_ticks = 0;
                            break;
                        }
                        if (world_.team_handback) world_.team_handback(s.entity_index, *o);
                        o->kind = OrderKind::GuardPosition;
                        o->flags = static_cast<std::uint32_t>((o->flags & ~kOrderDone) |
                                                              kOrderHandedBack);
                        o->set_phase(0);
                        s.wait_ticks = 0;
                        break;
                    }
                }
                if (!stand) s.q.complete_current();   // arrived or gave up
            }
            break;
        }
        case OrderKind::ExtortBusiness:
            // The 0x4D0B10 cell-area machine (was a GoTo-
            // family walk + one 0x4DD9C0 roll at arrival).
            if (execute_extort_area(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::Patrol: {
            // 0x7476E0: an empty explicit area ends a detective's
            // beat even if an old section-15 area still belongs to him.
            if (e.raw_tag == 18 && o->target_index1 == 0 && !s.leg_active &&
                ((o->flags & kOrderDone) || (!o->area.empty() && o->area.count() == 0))) {
                s.q.complete_current();
                break;
            }
            // A backup squad's man walks his head's leg (0x576F50's
            // member +0x88). With the head gone he keeps
            // walking the whole-city area below.
            if (o->money != 0 && o->target_index1 == 0) {
                movement.ensure_agent(s.entity_index);
                break;   // a backup squad's head: pump_police_backup owns his legs
            }
            // Lane squads r11: a man on his own car goal (his walk to the door, his door wait,
            // his ride) is on 0x516A70 case 10, not the squad's leg: nothing to follow.
            if (o->target_index1 != 0 && world_.driving &&
                world_.driving->riding(s.entity_index))
                break;
            if (o->target_index1 != 0) {
                const std::size_t head = o->target_index1 - 1;
                const auto& roster = entities.all();
                if (head < roster.size() && roster[head].alive && !roster[head].custody) {
                    movement.ensure_agent(s.entity_index);
                    const auto hp = movement.walk_probe(head);
                    if (hp.has_agent && hp.directed && !hp.done) {
                        const auto mp = movement.walk_probe(s.entity_index);
                        const bool same = mp.has_agent && mp.directed && !mp.done &&
                                          mp.dest_col == hp.dest_col &&
                                          mp.dest_row == hp.dest_row;
                        if (!same &&
                            movement.order_goto(s.entity_index, hp.dest_col, hp.dest_row))
                            s.leg_active = true;
                    } else if (s.leg_active && !movement.goto_active(s.entity_index)) {
                        s.leg_active = false;
                    }
                    break;
                }
            }
            // Beat legs: when the sergeant carries a section-15 area
            // bitmap, pick a random walkable cell inside a SET block of
            // that beat (the authentic 40x32 territory); otherwise fall
            // back to the anchor-radius approximation.
            // Lane gaps1to1 r3 (orders_police_patrol_beats): the beat's point is 0x4D9280's
            // (thunk 0x40617C, 0x4CEF70 L49): block draws rand % W / rand % H until the
            // block's bit is set (0x401CC1), then cell draws rand % 5 / rand % 5 inside
            // that block until 0x4058A3 (walkable) passes; no cap, no other arm. The exec
            // drew one cell per block for 16 tries and then walked to a cell within
            // patrol_radius of the anchor, off the beat. The caps are random_area_point's
            // (8192 blocks, 64 cells a block; retail hangs on an unwalkable set).
            // Round 12: 0x4CEF70 L53 reads vt+0xD0 at phase 0, before each leg (the
            // walk L66 then phase 1, whose end only sets phase 0 again); closed: Stop(1, 0).
            if (!s.leg_active && !gate_ph0(s, e, *o)) break;
            if (!s.leg_active) {
                // Constables spawn INSIDE their station buildings (built
                // cells are never walkable): give them an agent like every
                // other executor — the goto's pocket-ring/door step-out
                // walks them onto the pavement for the first leg.
                movement.ensure_agent(s.entity_index);
                bool picked = false;
                // 0x7476E0 @7476E5-ED and 0x748830 @748844-47 both
                // use the CURRENT order's +28 bitmap. The section-15
                // beat is the fallback for a record without those bytes.
                const auto* pa = o->area.empty() ? e.patrol_area.get() : nullptr;
                MovementSystem::SpotRing point;
                if (pa && !pa->bits.empty()) {
                    bool found = false;
                    for (int tries = 0; tries < 8192 && !found; ++tries) {
                        const int bc = static_cast<int>(rng.next_u32() % (pa->w ? pa->w : 1));
                        const int br = static_cast<int>(rng.next_u32() % (pa->h ? pa->h : 1));
                        if (!pa->has(bc, br)) continue;
                        for (int k = 0; k < 64 && !found; ++k) {
                            const int tc = bc * 5 + static_cast<int>(rng.next_u32() % 5u);
                            const int tr = br * 5 + static_cast<int>(rng.next_u32() % 5u);
                            found = movement.pavement_point(tc, tr, rng, point);
                        }
                    }
                    if (!found) break;
                    picked = true;
                } else {
                    seed_area(*o);
                    if (!o->area.empty()) {
                        int tc = 0, tr = 0;
                        if (!random_area_point(*o, movement, rng, tc, tr, &point)) break;
                        picked = true;
                    }
                }
                if (picked) {
                    // 0x7476E0 copies all six bytes before routing.
                    o->dest_col = static_cast<std::uint16_t>(point.col);
                    o->dest_row = static_cast<std::uint16_t>(point.row);
                    o->dest_sub_x = point.sx;
                    o->dest_sub_y = point.sy;
                    if (movement.order_goto(s.entity_index, point.col, point.row)) {
                        s.leg_active = true;
                        movement.set_dest_sub(s.entity_index, point.sx, point.sy);
                    }
                }
                if (!picked) {
                    const int r = o->patrol_radius > 0 ? o->patrol_radius : 4;
                    for (int tries = 0; tries < 8; ++tries) {
                        const int dc = static_cast<int>(rng.next_u32() % (2u * r + 1)) - r;
                        const int dr = static_cast<int>(rng.next_u32() % (2u * r + 1)) - r;
                        const int tc = s.anchor_col + dc, tr = s.anchor_row + dr;
                        if (!movement.walkable(tc, tr)) continue;
                        if (movement.order_goto(s.entity_index, tc, tr))
                            s.leg_active = true;
                        break;
                    }
                }
                if (!s.leg_active && !movement.walkable(e.fine_col, e.fine_row)) {
                    s.q.complete_current();  // indoors patrol: drop
                } else if (s.leg_active) {   // L66: 0x4C5810's vt+0xC8
                    const auto wp = movement.walk_probe(s.entity_index);
                    gate_copy(s, e, *o, wp.dest_col, wp.dest_row);
                }
            } else if (!movement.goto_active(s.entity_index)) {
                s.leg_active = false;        // next leg picked next tick
                if (exec_gate_applies(e, *o)) s.gate_state = 0;   // phase 1 -> 0
            }
            break;
        }
        case OrderKind::Stand:
            // wait-forever (Stop goal); stays current. A police
            // officer on a door post keeps it (an agent is rebuilt
            // uncontrolled by MovementSystem::bind, and the ambient wander
            // walked him off).
            if (e.raw_tag >= 17 && e.raw_tag <= 20) {
                movement.ensure_agent(s.entity_index);
                movement.set_controlled(s.entity_index, true);
            }
            // (lane police2, round 2): the Employ Police stand's goal 12
            // in mode 0 (0x565790(0, 12000, lawyer)): a timer the pump runs down by the speed
            // step (0x4C3DD0 case 12 acts only in mode 1); at 0 the goal pops. Order::money
            // holds the ticks left (push_employ_stand); 0 is the plain wait-forever Stand.
            if ((o->flags & kOrderStop12Stand) != 0) {
                // (round 11): the Stand is 0x462B10's
                // Stop(0, 300, a4): the first run pushes the goal (Order::money is its +8,
                // target_index1 its +12) and it runs as case 0xC; its pop ends the Stand.
                if (o->money > 0) {
                    stop12_push(s, o->money, o->target_index1);
                    o->money = 0;
                }
                if (stop12_update(s, e, movement, rng)) break;
                s.q.complete_current();
                s.leg_active = false;
                s.wait_ticks = 0;
                s.hold_ticks = 0;
            } else if (o->money > 0) {
                o->money -= tick_scale_;
                if (o->money <= 0) {
                    s.q.complete_current();
                    s.leg_active = false;
                    s.wait_ticks = 0;
                    s.hold_ticks = 0;
                }
            }
            break;
        case OrderKind::KillPerson: {
            // The 0x516770 / 0x425790 goal was issued as a police Kill
            // for queue ownership, but has no 0x4D6E40 order or tail.
            // 0x516A70: even during the seven updates before
            // rechecking a falling target it draws, aims and fires.
            const bool mission = kill_shoot_goal(s.entity_index);
            if ((mission || (o->flags & kOrderPoliceShoot) != 0) &&
                world_.shoot_pick && world_.combat) {
                if (mission && goal_phase(s) == 5 && s.kill_shot1 == 0) {
                    const auto next = world_.shoot_pick(s.entity_index, 0);
                    if (next) {
                        s.kill_shot1 = next;
                        s.holster_complete = false;
                        shoot_new_target_phase(s, e, movement);
                    }
                }
                if (goal_phase(s) == 5) {
                    if (!shoot_holster_step(s, e, movement)) break;
                    s.holster_complete = false;
                    if ((mission ? s.kill_shot1 : o->target_index1) != 0) {
                        shoot_set_phase(s, e, 5, 4, shooter_kit(e).weapon, movement);
                        break;
                    }
                } else if (!execute_person_shoot(s, e, movement, entities, rng) ||
                           shoot_holster_begin(s, e, movement)) {
                    break;
                }
                s.leg_active = false;
                shoot_pin(s, movement, false);
                if (mission) {
                    // 0x568870 L72 zeroed the host's +32. Its next
                    // phase 2 tests only the original contract (0x4D6E40
                    // 463-480), never the replacement goal target.
                    s.kill_shot1 = ~std::uint32_t{0};
                    s.goal_phase = 0;
                    if (const Entity* victim = find_target(*o, entities, nullptr);
                        victim && (!victim->alive || victim->burning)) {
                        person_cascade(world_, e.gang, 200, *victim, *o);
                        o->set_phase(4);
                    } else {
                        o->set_phase(2);
                    }
                } else {
                    shoot_goal_end(s, e, rng);
                }
                // A squad man's copy is parked here as at the two other ends (0x516A70).
                if ((o->flags & kOrderSquadCopy) != 0 && is_police_tag(e))
                    park_squad_copy(s);
                else
                    s.q.complete_current();
                break;
            }
            if (o->target_place != Order::kTargetEntity) {   // econ2: a keeper target
                if (execute_place_target(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            }
            // Lane squads r8: a class-18 squad's own Kill (goal 26, 0x74A4C0's kind 0x1A; not
            // the policeman's shoot goal, not a man's copy) is the squad tick 0x747B30 with
            // its goals (0x743CE0), run by the head's update in the look pass
            // (World::police_squad_kill_tick); this executor does not run it.
            if (e.raw_tag == 18 && world_.police_squads &&
                (o->flags & (kOrderPoliceShoot | kOrderSquadCopy)) == 0 &&
                world_.police_squads->find(static_cast<std::uint32_t>(s.entity_index) + 1)) {
                movement.ensure_agent(s.entity_index);
                movement.set_controlled(s.entity_index, true);
                break;
            }
            // Lane squads r8: a man's copy of his squad's Kill. 0x747F90 clones the squad's
            // goal list (0x568CF0): with goal 6 on it the man runs 0x516A70 case 6 ->
            // 0x5DE7D0 in his update (World::police_squad_man_pursuit; the walks are the
            // squad's, copied by vt+0xCC 0x744930); with none (0x74A4C0's hand-off, before
            // the squad's tick pushed anything) his Update parks him at once: no goal ->
            // Stop(1, 0) and the order's kind := 4 (0x516A70). The kind-3 copy
            // (the squad's goal 3, kOrderPoliceShoot) runs below as his shoot goal.
            if ((o->flags & kOrderSquadCopy) != 0 && (o->flags & kOrderPoliceShoot) == 0 &&
                is_police_tag(e)) {
                movement.ensure_agent(s.entity_index);
                movement.set_controlled(s.entity_index, true);
                if ((o->flags & kOrderSquadPursuit) == 0) {
                    movement.cancel_goto(s.entity_index);
                    park_squad_copy(s);
                }
                break;
            }
            // SHOOT-ANIM: a goal ending from draw / aim / fire puts the gun away
            // first (phase 5); the order ends when he stands.
            bool done = false;
            if (e.action == 10) {
                if (!shoot_holster_step(s, e, movement)) break;
                done = s.holster_complete;
                s.holster_complete = false;
            }
            if (!done) {
                done = execute_kill(s, e, *o, movement, entities, rng);
                if (done && shoot_holster_begin(s, e, movement)) break;
            }
            if (done) {
                // The mission debrief (0x49B700 case 0x1A ->
                // 0x4D79E0) - a target still alive takes the cascade at
                // 50; settled at completion (the kidnap convention).
                // S18 / C9: only an order that reached the done path
                // (0x4C5D70 -> 0x495770 sets the record's +0x50) is settled;
                // one retail's reset deletes unreported is not.
                if (Entity* t = find_target(*o, entities, nullptr);
                    t && t->alive && o->phase() != kOrderPhaseUnreported)
                    person_cascade(world_, e.gang, 50, *t, *o);
                s.leg_active = false;
                // Lane squads r8: a man's kind-3 copy whose goal ends is parked (0x516A70
                // Stop(1, 0), kind := 4), not popped.
                if ((o->flags & kOrderSquadCopy) != 0 && is_police_tag(e))
                    park_squad_copy(s);
                else
                    s.q.complete_current();
            }
            break;
        }
        case OrderKind::ArrestEscort:
            // The victim's kind 32 is a copy targeting himself, not
            // an officer's instruction to arrest someone.
            if (o->target_index1 == s.entity_index + 1 && (o->flags & kOrderAutoIssued)) {
                if (!(world_.driving && world_.driving->riding(s.entity_index)))
                    s.q.current_mutable()->kind = OrderKind::Stand;
                break;
            }
            if (execute_arrest(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::Shoot: {
            bool done = false;   // SHOOT-ANIM: the put-away first, as the Kill above
            // A gang man's goal 3 in its put-away (phase 5). With no
            // target the update picks (a new man -> SetPhase(1)); the row's end
            // with a target is LABEL_170, SetPhase(4) (case 5), not the pop.
            const bool hood = hood_shoot_goal(s, e, *o);
            if (hood && e.action == 10 && o->target_index1 == 0) {
                const std::uint32_t nt = world_.shoot_pick(s.entity_index, 0);
                if (nt != 0) {
                    shoot_goal_target(s, *o, nt, entities);
                    shoot_new_target_phase(s, e, movement);
                }
            }
            if (e.action == 10) {
                if (!shoot_holster_step(s, e, movement)) break;
                done = s.holster_complete;
                s.holster_complete = false;
                // 0x6F22D0 case 5 0x516A70 0x425A90: the row's end with a target is
                // SetPhase(4) (LABEL_170), not the pop (4d: the policeman's goal too).
                bool resume = false;
                if (o->target_index1 != 0) {
                    const auto& al = entities.all();
                    resume = hood || (o->target_index1 <= al.size() &&
                                      al[o->target_index1 - 1].alive && !al[o->target_index1 - 1].custody);
                }
                if (resume) {
                    const int w = shooter_kit(e).weapon;
                    e.anim_set = static_cast<std::uint8_t>(w);
                    shoot_set_phase(s, e, 5, 4, w, movement);
                    break;
                }
            }
            if (!done) {
                done = execute_shoot(s, e, *o, movement, entities, rng, false);
                if (done && shoot_holster_begin(s, e, movement)) break;
            }
            if (done) {
                s.leg_active = false;
                shoot_goal_end(s, e, rng);   // 4g: the pop's vt+0x80 with the host's goals left
                s.q.complete_current();
            }
            break;
        }
        case OrderKind::Recruit:
            // 0x4CF0A0 (adjudicated RECRUIT this wave): destination
            // sweep or targeted poach — both live in the executor.
            if (execute_recruit(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
                if (recruit_self_stand_.on) {   // 0x462B10's goals under the done order
                    const RecruitSelfStand rs = recruit_self_stand_;
                    recruit_self_stand_.on = false;
                    push_employ_stand(s.entity_index, rs.col, rs.row, rs.sx, rs.sy,
                                      rs.target1, entities, movement, 300, true);
                }
            }
            break;
        case OrderKind::ExportGoods:
            // 0x4CB340: the truck-route/unload chain — the
            // dispatch-default false "completed" wire is gone.
            if (execute_export(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::AssaultPerson:
            if (o->target_place != Order::kTargetEntity) {   // econ2: a keeper target
                if (execute_place_target(s, e, *o, movement, entities, rng)) {
                    // the debrief (0x49B700 case 0x18 -> 0x4D7AD0): the keeper, still
                    // alive, takes the cascade at 50 on a reported order.
                    Cell* m = world_.grid && o->dest_col != 0xFFFF
                                  ? world_.grid->at_mutable(o->dest_col, o->dest_row)
                                  : nullptr;
                    if (m && (m->master_col != 0xFFFF || m->master_row != 0xFFFF))
                        m = world_.grid->at_mutable(m->master_col, m->master_row);
                    if (m && o->phase() != kOrderPhaseUnreported) {
                        const CellOccupier occ = cell_occupier(*m, entities);
                        if (occ.cls == 15)
                            FireSystem::violence_cascade(
                                cascade_context(world_), e.gang, 50,
                                cascade_victim_of(m, occ, entities, world_),
                                (o->flags & kOrderAreaSmall) != 0);
                    }
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            }
            if (bout_ready() ? execute_assault_bout(s, e, *o, movement, entities, rng)
                              : execute_assault(s, e, *o, movement, entities, rng)) {
                // The mission debrief (0x49B700 case 0x18 ->
                // 0x4D7AD0) - the (always surviving) victim takes the
                // cascade at 50 on top of ph5's 100 (S18 / C9: a reported order only).
                if (Entity* t = find_target(*o, entities, nullptr);
                    t && t->alive && o->phase() != kOrderPhaseUnreported)
                    person_cascade(world_, e.gang, 50, *t, *o);
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::IntimidatePerson: {
            // Round 13: 0x4D1200 L138's done bit ends the order only when vt+0xD0
            // holds (else it waits with the bit set).
            const bool done_gate = exec_gate_applies(e, *o);
            if (done_gate && (o->flags & kOrderDone) != 0) {
                if (!squad_gathered(e)) break;
                s.leg_active = false;
                s.q.complete_current();
                break;
            }
            if (o->target_place != Order::kTargetEntity
                    ? execute_place_target(s, e, *o, movement, entities, rng)
                    : execute_intimidate(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                if (done_gate && s.q.has_current() && s.q.current() == o &&
                    !squad_gathered(e)) {
                    o->flags = static_cast<std::uint32_t>(o->flags | kOrderDone);
                    break;
                }
                s.q.complete_current();
            }
            break;
        }
        case OrderKind::Kidnap:
            if (execute_kidnap(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::CollectProtection:
            if (execute_collect(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::Explore:
            // Kind 12 confirmed as the retail watch/scout order
            // (Round-3) — the area-reveal executor.
            if (execute_explore(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::TailPerson:
            if (execute_tail(s, e, *o, movement, entities)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::GuardLocation:
        case OrderKind::GuardPosition:
            if (police_post_order(e, *o)) {   // The squad's 0x747290
                execute_police_post(s, e, *o, movement, entities, rng);
                break;
            }
            if (o->kind == OrderKind::GuardPosition && o->phase() == 0 &&
                (o->flags & kOrderDone) == 0)
                guard_pos_phase0(s, e, *o, entities, movement, rng);
            if (o->kind == OrderKind::GuardLocation && (o->flags & kOrderDone) == 0) {
                const int in = guard_building_4CBD00(s, e, *o, movement, entities, rng);
                if (in > 0) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                if (in >= 0) break;
            }
            if (execute_guard(s, e, *o, movement, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::Investigate:
            execute_police_investigation(s, e, *o, movement, rng);   // lane squads r10: 0x747080
            break;
        case OrderKind::Ambush:
        case OrderKind::Raid:
        case OrderKind::SmashUpBusiness:
        case OrderKind::BombBusiness: {
            // Round 12: the done bit of the Raid 0x4D2250, the Bomb 0x4D2950
            //and the Ambush 0x4D2840 ends the order only when vt+0xD0
            // holds (Bomb: else vt+0x80; Raid / Ambush: return); the order waits with the
            // bit set. The Smash 0x4D3290 L69 / Torch L74 read it and end anyway.
            const bool done_gate = o->kind != OrderKind::SmashUpBusiness &&
                                   exec_gate_applies(e, *o);
            if (done_gate && (o->flags & kOrderDone) != 0) {
                if (!squad_gathered(e)) break;
                s.leg_active = false;
                s.q.complete_current();
                break;
            }
            const bool done = o->kind == OrderKind::Ambush
                                  ? execute_ambush(s, e, *o, movement, entities, rng)
                              : o->kind == OrderKind::BombBusiness
                                  ? execute_bomb(s, e, *o, movement, entities, rng)
                                  : execute_sabotage(s, e, *o, movement, entities, rng);
            if (done) {
                s.leg_active = false;
                if (done_gate && s.q.has_current() && s.q.current() == o &&
                    !squad_gathered(e)) {
                    o->flags = static_cast<std::uint32_t>(o->flags | kOrderDone);
                    break;
                }
                s.q.complete_current();
            }
            break;
        }
        case OrderKind::TorchBusiness:
            if (execute_torch(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        // ---- politics/legitimacy family (A6): money + flag orders ----
        case OrderKind::BribeOfficial: {
            // One kind-41 path, 0x75F940. The AI lawyer's chief order (task 36)
            // and the Bribe Officials card both run it, selected by the order's class
            // (Order::bkind); a classless order ends silently (@0x75F9A8). The old
            // earlier stand-in (a quote, the gang's first crime dropped) is gone.
            if (execute_chief_bribe(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        }
        case OrderKind::BribePerson: {
            // 0x4D0060 phase machine + the resolved 0x4DD6A0 roll. Round 13: its
            // done bit (L100) ends the order only when vt+0xD0 holds.
            const bool done_gate = exec_gate_applies(e, *o);
            if (done_gate && (o->flags & kOrderDone) != 0) {
                if (!squad_gathered(e)) break;
                s.leg_active = false;
                s.q.complete_current();
                break;
            }
            if (execute_bribe(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                if (done_gate && s.q.has_current() && s.q.current() == o &&
                    !squad_gathered(e)) {
                    o->flags = static_cast<std::uint32_t>(o->flags | kOrderDone);
                    break;
                }
                s.q.complete_current();
            }
            break;
        }
        case OrderKind::EmployPolice: {
            // An order with page 0x1A's block area
            // (OTGT+0x24) is retail's area machine; the named-officer
            // path below stays for an order that carries none.
            if (!o->area.empty()) {
                if (!execute_employ_police_area(s, e, *o, movement, entities, rng)) {
                    push_feedback(s.entity_index, o->kind, kRefusalNone);
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            }
            // 0x75FFF0, the lawyer's Employ Police order on a
            // named officer: phase 0 walks to him, phase 1 puts him on
            // the lawyer's payroll (0x75D3B0: weekly fee (resistance >>
            // 1) + 50, his hostility toward the gang halved, flag A set;
            // no money moves now — the weekly 0x75DA90 retainer pays).
            // Retail touches no member's wanted flag (the old flat-fee
            // wanted-clear had no basis). Reduction: a tag-18 squad's
            // +0x98 members are not enlisted with him (no squad member
            // lists in the recode); the vt+0x5C notify / bark are not
            // modeled. A non-police target or an officer already on the
            // gang's payroll enlists nothing (0x75D3B0's early return).
            std::uint32_t ti1 = 0;
            Entity* target = find_target(*o, entities, &ti1);
            if (!target || !target->on_map() || ti1 == 0 ||
                (target->raw_tag != 17 && target->raw_tag != 18)) {
                push_feedback(s.entity_index, o->kind, kRefusalNone);
                s.q.complete_current();
                break;
            }
            if (!chase_target(s, e, *target, movement, 1)) {
                if (o->phase() == 0) o->set_phase(1);
                break;
            }
            if (!payroll_enlist(e, ti1 - 1, entities))
                push_feedback(s.entity_index, o->kind, kRefusalNone);
            if (world_.politics && e.gang >= 0 && e.gang < kMaxGangs)
                world_.politics->employed_police[static_cast<std::size_t>(e.gang)] =
                    static_cast<std::int32_t>(e.payroll.size());
            s.leg_active = false;
            s.q.complete_current();
            break;
        }
        case OrderKind::Audit:
            // 0x4C0780, the walk to the target's home (the old levy
            // settle had no retail basis).
            if (execute_audit(s, e, *o, movement, entities, rng)) {
                s.leg_active = false;
                s.q.complete_current();
            }
            break;
        case OrderKind::EvadeTax:
            // No such order in retail. The class-26 executor 0x4BF5D0 sends
            // kinds above 0x24 (Evade Tax = 0x25) to its default case (@0x4BFB91 /
            // @0x4BFBA5): 0x40776B -> 0x4C00A0, the next order; nothing is written. The
            // toggle is the button's (0x680530 -> the accountant's +0xF8).
            s.q.complete_current();
            break;
        case OrderKind::GoStraight:
            if (world_.politics && e.gang >= 0 && e.gang < kMaxGangs)
                world_.politics->straight[static_cast<std::size_t>(e.gang)] = true;
            s.q.complete_current();
            break;
        case OrderKind::ResumeCrime:
            if (world_.politics && e.gang >= 0 && e.gang < kMaxGangs)
                world_.politics->straight[static_cast<std::size_t>(e.gang)] = false;
            s.q.complete_current();
            break;
        case OrderKind::RunForOffice:
            // The lawyer's order gate 0x760880 case 0x28
            // (election::office_gate — race running, phase <= 4,
            // min blocks, cash >= the weekly campaign cost; no entry
            // fee) then the 0x75E0E0 exec (+1227 = 1 + 0x4BC040 for a
            // gang not yet standing). Retail refuses at order time; the
            // recode's executor voices the same codes: -7 = the cash
            // voice, the rest = "%s order failed.".
            if (world_.politics && world_.gangs && e.gang >= 0 && e.gang < kMaxGangs) {
                GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
                const int gate = election::office_gate(
                    *world_.politics, world_.grid, e.gang, gd.cash,
                    data::constant_or(world_.constants,
                                      data::GameConstants::kElectionMinBlocks,
                                      100),
                    data::constant_or(world_.constants,
                                      data::GameConstants::kElectionCostDivisor,
                                      4));
                if (gate == 1) {
                    if (election::slot_of(*world_.politics, e.gang) == 0) {
                        world_.politics->campaigning[static_cast<std::size_t>(e.gang)] =
                            true;
                        election::add_participant(*world_.politics, e.gang);
                    }
                } else {
                    push_feedback(s.entity_index, o->kind,
                                  gate == -7 ? kRefusalNotEnoughMoney
                                             : kRefusalNone);
                }
            }
            s.q.complete_current();
            break;
        case OrderKind::WithdrawCampaign:
            // The withdraw exec (0x75E0E0 case 0x2B) acts only on
            // a STANDING gang (+1227 = 0, 0x4BC0A0).
            if (world_.politics && e.gang >= 0 && e.gang < kMaxGangs &&
                election::slot_of(*world_.politics, e.gang) != 0) {
                world_.politics->campaigning[static_cast<std::size_t>(e.gang)] = false;
                election::remove_participant(*world_.politics, e.gang);
            }
            s.q.complete_current();
            break;
        default:
            // Executors pending: original dispatch-default completes.
            s.q.complete_current();
            break;
    }
    (void)e;
    // (adjudicated shape (b)
    // mode 0): retail's order pump actively manages idle gang members
    // (ReturnHome re-issue when standing off-home; meeting anchors
    // perturb to walkable cells) — idle men never camp the
    // carriageway. The recode's minimal port fires at the go-idle
    // seam: a gang field unit whose queue just emptied while standing
    // on a drivable road cell is re-berthed OFF the traffic bands.
    // The street grid mostly has NO stand-clear CELLS (pavement is a
    // walk QUADRANT of the road cell, not its own cell — the wk-4
    // capture's holders were ped_safe yet inside the park-band
    // corridor), so the placement is sub-cell: snap to the OUTER
    // CORNER (sub 8/88) of the nearest walkable quadrant. Corners
    // clear every car corridor by construction — lane points 24/72
    // and park bands 44/52 with the footprint across-half 14 never
    // reach within 16 px of a corner. A rad-1..2 stand-clear cell
    // (courtyard geometry, the meeting idiom) is the fallback
    // when the cell has no walkable quadrant at all. Deterministic,
    // no RNG. Shape (a) held-threshold re-berth was RULED OUT as
    // retail-unfaithful: retail journey cars have no pedestrian
    // interaction at all (the ped-hold is the recode's
    // safety), so a drive-side re-berth would extend an invented
    // mechanism instead of porting the retail behavior.
    if (!s.q.has_current() && s.entity_index < all.size()) {
        Entity& idle = all[s.entity_index];
        // (round 12): the man whose order just ended takes 0x4C3DD0's idle arm
        // (idle_home_4c3dd0) on his next update, whatever the order was (the planter included).
        const auto corner = [](int sub) { return sub < 48 ? 8 : 88; };
        // Stage 3: a command held standing keeps his own goals
        // (0x4616D0 skips class 30) and stands like a free man.
        if (!s.q.has_current() && idle.kind == EntityKind::Person && idle.alive &&
            idle.on_map() && !idle.aboard && !idle.custody &&
            (!idle.arrested || idle.held_standing) && idle.gang >= 0 &&
            idle.gang < kMaxGangs &&
            (idle.raw_tag == 28 || idle.raw_tag == 29 ||
             idle.raw_tag == 31) &&
            movement.walkable(idle.fine_col, idle.fine_row) &&
            !movement.stand_clear_of_traffic(idle.fine_col,
                                             idle.fine_row)) {
            const int cx = corner(idle.sub_x), cy = corner(idle.sub_y);
            const bool parked_clear =
                idle.sub_x == cx && idle.sub_y == cy &&
                movement.ped_safe_at(idle.fine_col, idle.fine_row, cx,
                                     cy);
            bool moved = parked_clear;
            // Tier A: the nearest walkable quadrant's outer corner —
            // own quadrant first, then the fixed quadrant order.
            if (!moved) {
                const int qx[4] = {cx, cx, 96 - cx, 96 - cx};
                const int qy[4] = {cy, 96 - cy, cy, 96 - cy};
                for (int k = 0; k < 4 && !moved; ++k) {
                    if (!movement.ped_safe_at(idle.fine_col,
                                              idle.fine_row, qx[k],
                                              qy[k]))
                        continue;
                    movement.cancel_goto(s.entity_index);
                    idle.sub_x = static_cast<std::int8_t>(qx[k]);
                    idle.sub_y = static_cast<std::int8_t>(qy[k]);
                    moved = true;
                }
            }
            // Tier B: no walkable quadrant here — the ring
            // step to a stand-clear cell (rare geometry).
            for (int r = 1; r <= 2 && !moved; ++r)
                for (int dy = -r; dy <= r && !moved; ++dy)
                    for (int dx = -r; dx <= r && !moved; ++dx) {
                        if (std::max(dx < 0 ? -dx : dx,
                                     dy < 0 ? -dy : dy) != r)
                            continue;
                        if (movement.stand_clear_of_traffic(
                                idle.fine_col + dx, idle.fine_row + dy)) {
                            movement.cancel_goto(s.entity_index);
                            idle.fine_col = static_cast<std::uint16_t>(
                                idle.fine_col + dx);
                            idle.fine_row = static_cast<std::uint16_t>(
                                idle.fine_row + dy);
                            idle.sub_x = 48;
                            idle.sub_y = 48;
                            moved = true;
                        }
                    }
        }
    }
    // Order-report watch, in-tick half: the dispatch advanced
    // the queue. A plain-failure feedback in the window is the retail
    // Msg_OrderFailed ("%s order failed." — 0x481290; reasoned refusals
    // stay speech-only barks). Priority bookings use Msg_OrderCompleted
    // (0x481860) if they reached their final phase, then the next priority
    // booking can report Msg_OrderStarting (0x481670).
    // Round-8 soak obs-1a: the sender must have SURVIVED the dispatch —
    // an attacker cut down by the defender roll mid-order used to wire
    // "I've completed the Kill person order" from his own corpse
    // (retail: a dead person's exec never reaches the 0x4C5D70
    // completion site; Msg_Dead is the only report). The generation
    // shadow still syncs so the corpse's queue never re-reports later.
    // Re-read the store: executor-spawned hires (Recruit) may have
    // moved the buffer, so the dispatch-time reference is stale.
    const bool sender_alive = s.entity_index < all.size() &&
                              all[s.entity_index].alive;
    // The executor pushed a reactive Shoot over its OWN order
    // (engage() on its own slot: Assault 0x4D6060 and Kidnap
    // 0x4D45B0, the victim shot and the man shoots back). In retail that
    // is a goal on top of the same order: nothing ended and 0x4C5D70 did
    // not run. Here it is a host order at the front of the queue, so the
    // generation stepped with the old order one place down: that step is
    // the push, not an end, and the watch below must not read it as one
    // (it filed "I've completed the %s order", the result-log node, the
    // handback and the +0xB8 bit for an order still in the queue).
    // The card's Wait is the same case: its arms push the hold (a GuardPosition,
    // 0x4DC130) over the order at the site. Read as an end it opened the team's rows,
    // and the next hand-out dropped the hold: the crew went on without Continue.
    if (s.q.generation() != gen_dispatch &&
        s.q.pending_count() == pend_dispatch + 1 && s.q.has_current() &&
        (s.q.current()->kind == OrderKind::Shoot ||
         s.q.current()->kind == OrderKind::GuardPosition) &&
        (s.q.current()->flags & kOrderAutoIssued) != 0 &&
        slot_i < gen_shadow_.size())
        gen_shadow_[slot_i] = s.q.generation();
    if (slot_i < gen_shadow_.size() &&
        s.q.generation() != gen_shadow_[slot_i]) {
        const bool report_order = (flags_before & kOrderReport) != 0;
        if (sender_alive && (reportable_before || report_order)) {
            bool plain_fail = false, reasoned = false;
            for (std::size_t f = fb_mark; f < feedback_.size(); ++f) {
                if (feedback_[f].entity_index != s.entity_index) continue;
                if (feedback_[f].reason == kRefusalNone) plain_fail = true;
                else reasoned = true;
            }
            if (reportable_before) {
                if (plain_fail && !internal_before)
                    telegram_event(TelegramKind::OrderFailed,
                                   s.entity_index + 1,
                                   static_cast<std::uint8_t>(kind_before));
                else if (!internal_before && !reasoned && !s.kill_null_end && s.q.ended_priority())
                    telegram_event(TelegramKind::OrderCompleted,
                                   s.entity_index + 1,
                                   static_cast<std::uint8_t>(kind_before));
                // 0x4C5D70, a person's current order ending: the world turns
                // it into the area stimulus 20 for a boss or a lieutenant's.
                if (ended_orders_.size() < 256) {
                    EndedOrder eo;
                    eo.entity_index = static_cast<std::uint32_t>(s.entity_index);
                    eo.kind = kind_before;
                    eo.dest_col = dc_before;
                    eo.dest_row = dr_before;
                    eo.target_index1 = target_before;
                    eo.money = money_before;
                    eo.carried_out = !plain_fail && !reasoned && !s.kill_null_end;
                    ended_orders_.push_back(eo);
                }
            }
            // The same end into the order-result log. The record of an order that
            // ended in the week is reported by the book walk 0x49B700: LABEL_139's 0 when it is
            // not at its kind's last phase, else 1 (2 and 7 are 0x4C7DE0's codes for an order that
            // is still open at the rollover: file_week_end_results). The reasoned refusals file no
            // node (speech-only). A Return to Base (case 0x10) and the hand-out's waiting Go To
            // (0x8000) report nothing; a Buy or Donate handed to the lieutenant's book is filed
            // with its settle (settle_week_buys).
            // REDUCTION: generic ends still stand in for some per-kind
            // site codes (0x49B700 / 0x4BEF30 / 0x75C870).
            const bool in_book = !buy_book_.empty() &&
                                 buy_book_.back().buyer_index1 == s.entity_index + 1 &&
                                 buy_book_.back().order.kind == kind_before &&
                                 buy_book_.back().order.serial == serial_before;
            if (report_order && !internal_before && (plain_fail || !reasoned) && !in_book &&
                kind_before != OrderKind::ReturnToBase && (flags_before & kOrderHandedBack) == 0)
                log_order_result(
                    s.entity_index, all[s.entity_index], kind_before,
                    dc_before, dr_before,
                    !plain_fail && (kind_before != OrderKind::Recruit ||
                                    recruit_listed(all[s.entity_index].gang, target_before, terms_before.recruit_class))
                        ? std::uint8_t{kResultCompleted}
                    : all[s.entity_index].arrested
                        ? std::uint8_t{kResultArrested}
                        : std::uint8_t{kResultFailed},
                    {}, target_before, &area_before, serial_before, true, terms_before);
        }
        // The 0x4C5D70 completion hands the OrderTarget
        // back through 0x495770 iff (!bit7 || bit15) && +0xC0 (§6 psL75): kinds 7 / 18 / 21
        // move the till into the crew
        // head's +0x180 box and add the HEAD's own +0x134 to his gang's
        // +0x838 (7/18) / +0x83C (21). The other handbacks already
        // have separate sites: 0x4DBF10 checks schedule only,
        // 0x4E0AB0 checks bit 7 only, and 0x4CB870
        // handles the waiting GoTo before the generic end.
        // (lane teamsched): the gate is retail's own now, 0x4C5D70
        // `(flags & 0x20) && (!(flags & 0x80) || (flags & 0x8000)) && +0xC0`: an order with
        // no schedule bit (a street order, an AI planted or reactive one) hands nothing back.
        // The bound AI orders and the human's booked ones carry 0x20 (booked_order, the
        // 0x48F860 record); the armed street verbs carry 0x80 (0x6DA6D0 L659 / L1241).
        if (sender_alive) order_end_handback(s.entity_index, kind_before, flags_before);
        // The same 0x495770 call runs the team table's rows part.
        if (sender_alive && handback_at_order_end(flags_before) && world_.team_handback) {
            Order ended;
            ended.kind = kind_before;
            ended.flags = flags_before;
            ended.serial = serial_before;
            ended.money = money_before;
            world_.team_handback(s.entity_index, ended);
        }
        // The same 0x4C5D70 sets +0xB8 bit 1 on him and each of his
        // men (04C/004C5D70.txt); goal 13's set pick reads it.
        if (sender_alive) {
            all[s.entity_index].order_ended = true;
            const std::vector<std::uint32_t> men = all[s.entity_index].squad;
            for (std::uint32_t f : men)
                if (f != 0 && f <= all.size()) all[f - 1].order_ended = true;
        }
        if (sender_alive) resume_walk(s, movement);
        if (sender_alive && s.q.has_current() &&
            s.q.current()->priority_notice() &&
            !internal_move(*s.q.current(), s.stop12 && s.stop12_hold))
            telegram_event(TelegramKind::OrderStarting,
                           s.entity_index + 1,
                           static_cast<std::uint8_t>(s.q.current()->kind));
        gen_shadow_[slot_i] = s.q.generation();
    }
}

int OrderSystem::debug_open_latches(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    if (!s) return -1;
    const std::uint32_t gen = s->q.generation();
    const auto k = static_cast<std::size_t>(slot_of_[entity_index]);
    int bits = 0;
    if (gen != s->squad_gen) bits |= 1;
    if (k < gen_shadow_.size() && gen != gen_shadow_[k]) bits |= 2;
    if (s->chase_gave_up && s->chase_gave_up_gen == gen) bits |= 4;
    return bits;
}

void OrderSystem::tick(MovementSystem& movement, EntityStore& entities, IRng& rng,
                       int tick_scale) {
    tick_prelude(movement, entities, rng, tick_scale);
    for (std::size_t slot_i = 0; slot_i < slots_.size(); ++slot_i) step_slot(slot_i, movement, entities, rng);
}

// S2: the per-tick work ahead of the executors (the list upkeeps and the fight
// emitters; retail's frame work, not a man's update). The slot pass is the caller's: tick() runs it
// as a loop over the slots, the World's heavy tick runs each man's step_slot inside his own update.
void OrderSystem::tick_prelude(MovementSystem& movement, EntityStore& entities, IRng& rng,
                               int tick_scale) {
    tick_scale_ = tick_scale > 0 ? tick_scale : 1;
    posted_men_built_ = false;
    post_men_built_ = false;   // The post squads' men, rebuilt on first use
    // The city+0x184 stepper slot, 0x6725A0. It is walked inside the heavy branch of
    // 0x663EF0 (f.395-f.433, city+0x86F8), so it steps once per heavy update, not every base tick.
    if (person_update_) step_fight_emitters();
    tick_choreography(entities, movement, rng);
    if (choreo_heavy_) tick_bouts(movement, rng);   // Person updates
    // The cell order-flag words are masked by the rollover (World::weekly_order_flag_mask,
    // 0x663A00 step 34), not here.
    // rider: self-drain the feedback surface each tick (headless
    // hosts never called clear_feedback, so the 256-entry cap filled and
    // silently swallowed every later Msg_OrderFailed — the report watch
    // below scans only this tick's window anyway; frame order keeps the
    // vector readable by the UI until the next sim tick).
    feedback_.clear();
    auto& all = entities.all_mutable();
    // Escort-link consistency (city+0x2A8 list upkeep). Two regimes
    // An IN-FLIGHT grab (held=false) rides the captor's live
    // Kidnap order — cancel/arrest/death releases the captive; REGISTERED
    // custody (held=true, the retail gang+0x17C prisoner record — the
    // order is complete) persists until the weekly prisoner-choice layer
    // resolves it, and only a dead/off-map captor or a dead captive frees
    // the prisoner early (the escort anchor is gone).
    for (std::size_t a = 0; a < abductions_.size();) {
        const Abduction& ab = abductions_[a];
        // A closed record has freed its captive already and stays for
        // the Prisoners card until the rollover drops it.
        if (ab.status != 0) {
            ++a;
            continue;
        }
        const auto* captor = ab.captor_index1 && ab.captor_index1 <= all.size()
                                 ? &all[ab.captor_index1 - 1] : nullptr;
        const bool captor_ok = captor && (captor->on_map() ||
            (captor->alive && !captor->custody && !captor->detached && captor->aboard &&
             world_.driving && world_.driving->riding(ab.captor_index1 - 1)));
        const bool captive_ok = ab.captive_index1 > 0 &&
                                ab.captive_index1 - 1 < all.size() &&
                                all[ab.captive_index1 - 1].alive;
        bool live = captor_ok && captive_ok;
        if (live && !ab.held) {
            // The grab rides the captor's Kidnap ORDER, wherever it
            // stands in his queue. A reactive Shoot is a host order pushed
            // over the current one (retail: a goal on top of the same order,
            // 0x6F7360; the victim's +0xA4 still names the captor), so the
            // Kidnap of a captor under fire sits one place down. Testing the
            // current order alone freed his captive on the next tick.
            const Slot* cs = slot_for(ab.captor_index1 - 1);
            live = false;
            if (cs && cs->q.has_current()) {
                live = cs->q.current()->kind == OrderKind::Kidnap;
                for (const Order& p : cs->q.pending())
                    if (p.kind == OrderKind::Kidnap &&
                        (p.target_index1 == ab.captive_index1 ||
                         p.target_index1 == 0))   // 0: addressed by id
                        live = true;
            }
        }
        if (live) {
            ++a;
            continue;
        }
        // Round 6: a grab whose Kidnap order is gone (the rollover's member reset
        // deletes it, 0x6CFB30 -> 0x460300 f.72-f.78 / 0x4C3AA0 f.35-f.39; or a new order over
        // it), or whose captor is gone, writes nothing on the victim: the order's delete has no
        // release, and 0x4D45B0 is not run again. He keeps +0x84 0x80 | 0x80000 and +0xA4 = the
        // captor; only the in-flight entry goes. The escort upkeep below then applies his
        // class's hold check (0x4DA9D0 for 28 / 31; none for the others). A civilian
        // (class 16, the recode's stand-in victim) and a registered prisoner are let go as before.
        if (!ab.held && captive_ok &&
            person_class(all[ab.captive_index1 - 1], ab.captive_index1, world_.gang_command) !=
                16) {
            const std::uint32_t captive1 = ab.captive_index1, captor1 = ab.captor_index1;
            abductions_.erase(abductions_.begin() + static_cast<std::ptrdiff_t>(a));
            // Nobody is bringing him in any more, so he goes free (the rollover may have zeroed
            // his +0xA4 already). A policeman's prisoner stays his.
            const Entity& v = all[captive1 - 1];
            if (fix_original_bugs_ && v.arrested && !v.custody &&
                (v.escort_officer == 0 || v.escort_officer == captor1))
                release_held_gangster(captive1 - 1, movement, entities);
            continue;
        }
        if (ab.captive_index1 > 0 && ab.captive_index1 <= all.size()) {
            Entity& v = all[ab.captive_index1 - 1];
            v.arrested = false;
            v.escort_officer = 0;
            movement.set_controlled(ab.captive_index1 - 1, false);
        }
        abductions_.erase(abductions_.begin() +
                          static_cast<std::ptrdiff_t>(a));
    }
    // The arrest-escort link upkeep (the abduction upkeep's mirror).
    // A cuffed suspect (arrested, not yet banked) rides his officer's live
    // ArrestEscort order; once that officer is dead or off the map, or no
    // longer runs an ArrestEscort on HIM (his queue cleared — e.g. a blast
    // ToughReaction's orders clear, or the dead-slot path), the captive is
    // released instead of staying frozen and arrested for ever (the
    // prisoner pass only scans custody). Kidnap captives ride the abduction
    // list above and are skipped here.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& p = all[i];
        // A dropped crime's delete clears bit 0x80 (`arrested`) under an escort that
        // goes on (0x724DD0 @0x724FAE; his goal 12 tests no bit), so the link is the gate.
        if (p.custody || p.escort_officer == 0) continue;
        const auto me1 = static_cast<std::uint32_t>(i) + 1;
        bool kidnapped = false;
        for (const Abduction& ab : abductions_)
            if (ab.captive_index1 == me1) kidnapped = true;
        if (kidnapped) continue;
        const std::uint32_t off1 = p.escort_officer;
        // Round 6: a kidnap hold (the holder is a gang man, +0xA4 = his captor) with
        // no in-flight entry: the grab's walk home ended at LABEL_246, its order was deleted, or
        // custody made no record (class 29 / 30). 0x4DA9D0's arrested arm (classes 28 / 31,
        // vt+0x138) frees him only when the holder is gone (+0x24 & 0x38000000): the
        // release below. The other classes have no such check (the hood's vt+0x138 0x6F8050 is a
        // follow; the command's, the accountant's and the lawyer's 0x462F30 is a retn; their
        // vt+0xA0, 0x6F9A20 / 0x5DD790, clears no bit), so they stay held.
        // Round 7: at the rollover 0x460300 f.52 zeroes +0xA4 on a man its weekly reaches (a
        // hood; a 28 / 31 when unposted), and 0x4DCC30's no-holder arm then frees a 28 / 31 with no
        // +0x68: World::run_weekly_crew_morale. Such a man has no escort link left, so this arm
        // no longer sees him.
        if (off1 <= all.size()) {
            const int hcls = person_class(all[off1 - 1], off1, world_.gang_command);
            if (hcls >= 26 && hcls <= 31) {
                const Entity& holder = all[off1 - 1];
                if (holder.alive && !holder.detached) continue;
                const int vcls = person_class(p, me1, world_.gang_command);
                if (vcls == 28 || vcls == 31 || fix_original_bugs_)   // Any man
                    release_held_gangster(i, movement, entities);
                continue;
            }
        }
        // 0x4DA9D0 asks for the holder's life state (+0x24 & 0x38000000) alone: an officer who rides to
        // the station with his man (World::escort_ride) is off the map but still holds him. Freeing him here
        // left a leader in the cell without bit 0x80, and the court (0x485030) then found nobody held.
        const auto holds = [&](const Entity& h) { return h.alive && !h.custody && !h.detached; };
        bool live = off1 <= all.size() && holds(all[off1 - 1]);
        if (live) {
            const Slot* os = slot_for(off1 - 1);
            const Order* oo = os && os->q.has_current() ? os->q.current() : nullptr;
            // 0x74A360 0x5871C0 queue the escort
            // without unlinking the captive. 0x4DA9D0 tests
            // the holder. A Kill on top is not itself a release.
            const auto covers = [&](const Order& a) {
                if (a.kind != OrderKind::ArrestEscort ||
                    !(a.flags & (kOrderPoliceSquad | kOrderFbiDetail))) return false;
                if (a.target_index1 == me1) return true;
                if (!a.target_index1 || a.target_index1 > all.size()) return false;
                // The captive's crew share the same escort.
                const auto& h = all[a.target_index1 - 1];
                return detail_crew_head(h) &&
                       std::find(h.squad.begin(), h.squad.end(), me1) != h.squad.end();
            };
            live = all[off1 - 1].alive && os &&
                   ((oo && (covers(*oo) || (oo->kind == OrderKind::ArrestEscort &&
                       (os->phase == 1 || os->phase == 2) && oo->target_index1 == me1))) ||
                    std::any_of(os->q.pending().begin(), os->q.pending().end(), covers));
        }
        if (live) continue;
        // Lane gapsquad: 0x4DA9D0's arrested arm (holder +0xA4 gone or not alive) and
        // 0x4DCC30's held-object arm let him go home: release_held_gangster. Reduction (named):
        // the release runs here at once, not on 0x4DA9D0's walk cadence (+0x44 % (20 / speed))
        // or 0x4DCC30's every 16th person update.
        release_held_gangster(i, movement, entities);
    }
}

// S2: one man's executor step inside his own update (his slot, if he has one).
void OrderSystem::step_person(std::size_t entity_index, MovementSystem& movement, EntityStore& entities,
                              IRng& rng) {
    if (entity_index >= slot_of_.size()) return;
    const std::int32_t k = slot_of_[entity_index];
    if (k >= 0) {
        MovementSystem* const previous_movement = copy_movement_;
        copy_movement_ = &movement;
        IRng* const saved = draw_rng_;
        draw_rng_ = &rng;   // vt+0xC8's per-man vt+0x80 draws (clone_to_squad) ride this update
        step_slot(static_cast<std::size_t>(k), movement, entities, rng);
        draw_rng_ = saved;
        copy_movement_ = previous_movement;
    }
}

}  // namespace goc::core
