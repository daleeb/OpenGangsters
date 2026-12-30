// (JT1) - the street policeman's sight memory, his scan and
// the police squad's challenge. Retail anchors, all read for this port:
//   0x516A70  constable Update (class 17, vtable 0x77F530): goal 1 (stand) ++tick, every
//             32nd vt+0x48 then the goal's sweep; goal 2 (walk) ((tick + 16) & 31) == 0 vt+0x48
//             then the sweep, (tick & 63) == 0 the pick 0x402A63(0) and its arms (@0x516C7F-
//             @0x516CE9); goal 3 the shoot (case 3: every 8th update the target re-read,
//             lane squads r2)
//   0x425A90  F.B.I. agent Update (class 19, vtable 0x77E000): the same cadences; goal 2's
//             pick 0x403620(0) = 0x428E70 acts on +0x84 & 0x20 only (@0x425C98-@0x425CCD)
//   0x5A3F10  vt+0x48 prune (both): drop a slot whose man is gone, dying or fails vt+0x44
//   0x5199B0 / 0x427FE0  vt+0x44 sight: alive, not held (+0x84 & 0x80), |dx| < 10, |dy| < 10
//             and a clear line (0x407C1B)
//   0x5A4060  vt+0x40: the man already in a slot
//   0x519C30 / 0x4281C0  the ring sweep (goals 1 / 3 / 7), 0x519F20 / 0x4284B0 the cone along
//             the walk goal's +8 / +9 (goal 2): street cells only (the cell's vt+0x20 false),
//             each occupant of class 26..31 (0x401BCC = 0x712D30) to the add
//   0x519A30  the constable's add: a man not shooting (vt+0xB4 == -1) is skipped when the
//             constable is on his gang's payroll (+0x90 bit g); else kept when he is wanted or
//             arrest-on-sight (+0x84 & 0x60), not held, not dying, not yet kept and in line of
//             sight; a man shooting (vt+0xB4 != -1) is kept with no test at all
//   0x428060  the agent's add: a held man only while shooting (goal 3), anyone else when not
//             dying, not yet kept and in line of sight (no wanted test)
//   0x51A8E0  (a2 = 0) the pick: vt+0x48, the goal's sweep, the latched +0x48 report subject
//             (a class 28 / 29 / 31 he sees with code +0x4C == 0), else the nearest slot by
//             |dx| + |dy| under 10, not dying
//   0x516770  vt+0xFC (the agent's vt+0x100 0x425790 likewise): with no goal of his own
//             (vt+0xB4 == -1) a 0x70 kind-3 goal on the man replaces his order: the shoot
//   0x51AFF0  vt+0x100: with a squad (+0x88) and no order or an order of kind 14, the squad's
//             vt+0x60 0x745E30 queues (man, 7); its vt+0x5C 0x745E70 case 7 (outside a car,
//             vt+0xA4): no captive (+0xBC) and the man not held -> vt+0x100 0x7496F0
//   0x7496F0  the challenge: the man within 192 px (0x60ACF0) of the squad, the squad with no
//             captive and no order or one of kind 14; a gang man not held with a gang: his
//             +0x7C suspicion + the squad's hostility[g] >= its fear[g] (+64 on g's payroll),
//             else nothing; sound 10 at the squad (0x401F32); then the man's vt+0x104(squad)
//             (class 29: 0x6F8F90 hands it to his +0xBC, or re-makes him; 28: 0x4D9FB0; 31:
//             0x49A530): yes -> the squad's goal 32 (the escort) with the captive (the man; a
//             class 29's +0xBC); no -> the squad's goal 26 on the man
// The escort, its station bank and the docket after it are the existing ArrestEscort chain
// (order_system.cpp execute_arrest).
// The department has class-18 heads and +0x98 member lists. See
// police_member_squad for the no-Economics fixture exception. The
// queued messages, challenge records and held commands are below.
#include "core/sim/world.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core/combat/combat.h"
#include "core/entity/crew_list.h"
#include "core/entity/person_class.h"
#include "core/move/civilian_route.h"
#include "core/move/vehicle_aux.h"
#include "core/police/payroll.h"
#include "core/sim/look_geometry.h"
#include "core/sim/sim_log.h"

namespace goc::core {

namespace {

// The +0x44 tick byte itself (carry r10, 3.B): rolled at init, saved by retail.
std::uint8_t police_t(const Entity& e) { return e.look_tick; }

int gang_code(const Entity& e) { return e.gang >= 0 && e.gang < kMaxGangs ? e.gang : 15; }

bool person_26_31(const Entity& e) {   // 0x401BCC = 0x712D30
    return e.kind == EntityKind::Person && e.raw_tag >= 26 && e.raw_tag <= 31;
}

bool held(const Entity& e) { return e.arrested || e.custody; }   // +0x84 & 0x80

// . The original two-bit counter loses the whole list on the fourth entry.
unsigned police_threat_count(const Entity& o, bool fixes) {
    return fixes ? std::min<unsigned>(4, o.threat_count) : (o.threat_count & 3u);
}

bool append_police_threat(Entity& o, std::uint32_t m1, bool fixes) {
    const unsigned n = police_threat_count(o, fixes);
    if (n >= 4) return false;
    o.threat[n] = m1;
    o.threat_count = static_cast<std::uint8_t>(fixes ? n + 1 : (n + 1) & 3u);
    return true;
}

// Lane squads r8: a class-18 squad's own Kill (goal 26; not the policeman's kind-3 shoot goal,
// not a man's copy), the order 0x747B30 runs.
bool police_own_squad_kill(const Order& o) {
    return o.kind == OrderKind::KillPerson && (o.flags & (kOrderPoliceShoot | kOrderSquadCopy)) == 0;
}

int sign_of(int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

}  // namespace

bool World::police_look_officer(const Entity& e) const {
    return e.kind == EntityKind::Person && (e.raw_tag == 17 || e.raw_tag == 19);
}

bool World::police_look_valid(const Entity& o, const Entity& x) const {
    if (!x.alive || held(x)) return false;
    const int dx = std::abs(static_cast<int>(x.fine_col) - o.fine_col);
    const int dy = std::abs(static_cast<int>(x.fine_row) - o.fine_row);
    if (dx >= 10 || dy >= 10) return false;
    return !grid_ || los_clear(*grid_, o.fine_col, o.fine_row, o.sub_x, o.sub_y, x.fine_col,
                               x.fine_row, x.sub_x, x.sub_y);
}

// 0x5A3F10 with the officer's vt+0x44: the walk advances past a shifted-in slot, as read.
void World::police_look_prune(std::size_t oi) {
    auto& all = entities_.all_mutable();
    Entity& o = all[oi];
    unsigned v3 = 0;
    while (police_threat_count(o, fix_original_bugs_) > v3) {
        const std::uint32_t s1 = o.threat[v3];
        const bool drop = s1 == 0 || s1 > all.size() || !police_look_valid(o, all[s1 - 1]);
        if (drop) {
            for (unsigned k = v3; k < 3; ++k) o.threat[k] = o.threat[k + 1];
            o.threat_count = static_cast<std::uint8_t>((o.threat_count - 1) & 3u);
        }
        ++v3;
    }
}

// 0x519A30 (constable) / 0x428060 (agent). The slot store is +0x2C + 4 * count, count + 1 in
// bits 5-6 with no bound (a fourth man wraps the count to 0, as every MOBILE's).
void World::police_look_add(std::size_t oi, std::size_t mi) {
    auto& all = entities_.all_mutable();
    Entity& o = all[oi];
    const Entity& m = all[mi];
    const std::uint32_t m1 = static_cast<std::uint32_t>(mi) + 1;
    const auto kept = [&] {   // vt+0x40 0x5A4060
        for (unsigned k = 0; k < police_threat_count(o, fix_original_bugs_); ++k)
            if (o.threat[k] == m1) return true;
        return false;
    };
    const auto los = [&] {
        return !grid_ || los_clear(*grid_, o.fine_col, o.fine_row, o.sub_x, o.sub_y,
                                   m.fine_col, m.fine_row, m.sub_x, m.sub_y);
    };
    const auto slot = [&] {
        if (append_police_threat(o, m1, fix_original_bugs_)) ++police_look_stats_.remembered;
    };
    const int attacking = street_look_attack_gang(mi, nullptr);   // vt+0xB4
    if (o.raw_tag == 19) {   // 0x428060
        if (held(m)) {
            if (attacking != -1 && m.alive && !kept() && los()) slot();
        } else if (m.alive && !kept() && los()) {
            slot();
        }
        return;
    }
    if (attacking != -1) {   // a man shooting: kept with no test (0x519A30's else)
        slot();
        return;
    }
    const int g = gang_code(m);
    if (g < kMaxGangs && on_payroll_of(o, g)) return;
    // +0x84 & 0x60: arrest-on-sight 0x20 or wanted 0x40. (The other arm, a man whose goal is
    // a kind-3 shoot, cannot be reached once vt+0xB4 answered -1.)
    if ((m.wanted || m.arrest_on_sight) && !held(m) && m.alive && !kept() && los()) slot();
}

// The street cells of the ring / the cone; every occupant of class 26..31 on the cell's own
// chain (no car passengers: 0x519C30's chain walk 0x4053F8 / 0x407B5D, unlike the gang
// look's 0x6F69A0). The occupant index is the gang look's, rebuilt by the caller.
void World::police_look_sweep(std::size_t oi, bool ring, int dx, int dy) {
    if (!grid_) return;
    const Entity& o = entities_.all()[oi];
    const std::size_t w = grid_->width() * 5u;
    look_cells(o.fine_col, o.fine_row, ring, dx, dy, [&](int col, int row) {
        if (col < 0 || row < 0) return;
        const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!c || c->type != 0) return;
        const std::size_t key = static_cast<std::size_t>(row) * w + static_cast<std::size_t>(col);
        if (key >= look_cell_head_.size()) return;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0; k1 = look_cell_next_[k1 - 1]) {
            const Entity& m = entities_.all()[k1 - 1];
            if (m.aboard || !person_26_31(m)) continue;
            police_look_add(oi, k1 - 1);
        }
    });
}

// Lane squads r2: 0x51A8E0 (a2 != 0) 0x428E70, the slots reloaded around
// `about` before the pick. The count (+0x28 bits 5-6) is cleared; `about`'s crew head is the
// man himself for a class 28, his +0xBC for a class 29, and for a class 31 himself when his
// +0xC0 names him (the recode keeps 0 for that), else his +0xBC. The head (in sight, vt+0x44,
// and not held) then each man of the head's +0x114 list in sight and not held go to a
// ten-entry buffer (v30[10]); with no head, the agent takes `about` alone when he is in sight
// and of class 28 / 29 / 31, and the constable's arm never takes him (wants a man
// outside 26..31 who is held AND of class 28 / 29 / 31: @0x51AA2C-@0x51AA4C). The first four
// entries are stored at +0x2C + 4 * count with count + 1 in its two bits, so a fourth entry
// wraps the count to 0 and the pick then sees no slot (kept as read).
void World::police_look_reload(std::size_t oi, std::size_t ai) {
    auto& all = entities_.all_mutable();
    if (oi >= all.size() || ai >= all.size()) return;
    Entity& o = all[oi];
    o.threat_count = 0;   // this[10] &= 0xFFFFFF9F
    const Entity& a = all[ai];
    const std::uint32_t a1 = static_cast<std::uint32_t>(ai) + 1;
    const int cls = a.kind == EntityKind::Person ? person_class(a, a1, &gang_boss_index1_) : -1;
    std::uint32_t v3 = 0;
    if (cls == 28) {
        v3 = a1;
    } else if (cls == 31 && (a.crew_leader_index1 == 0 || a.crew_leader_index1 == a1)) {
        v3 = a1;
    } else if ((cls == 29 || cls == 31) && a.head_index1 != 0 && a.head_index1 <= all.size()) {
        v3 = a.head_index1;
    }
    std::uint32_t buf[10] = {};
    unsigned n = 0;
    if (v3 != 0) {
        if (police_look_valid(o, all[v3 - 1])) buf[n++] = v3;   // vt+0x44, +0x84 & 0x80 clear
        for (const std::uint32_t m1 : crew_list(all, v3)) {
            if (n >= 10) break;
            if (police_look_valid(o, all[m1 - 1])) buf[n++] = m1;
        }
    } else if ((fix_original_bugs_ || o.raw_tag == 19) && (cls == 28 || cls == 29 || cls == 31) &&
               police_look_valid(o, a)) {
        buf[n++] = a1;   // 0x428E70
    }
    for (unsigned k = 0; k < n && k < 4; ++k)
        append_police_threat(o, buf[k], fix_original_bugs_);
}

// 0x51A8E0(a2) / 0x428E70(a2): (a2: the reload above), vt+0x48, the goal's sweep, then the
// nearest slot. The latched +0x48 subject has no producer in the recode (reduction, the file
// head).
std::uint32_t World::police_look_pick(std::size_t oi, std::uint32_t about1, bool shoot_goal) {
    auto& all = entities_.all_mutable();
    if (oi >= all.size()) return 0;
    if (about1 != 0 && about1 <= all.size()) police_look_reload(oi, about1 - 1);
    police_look_prune(oi);
    int dx = 0, dy = 0;
    const bool walking =
        !shoot_goal && movement_.walk_dir(oi, dx, dy) && (dx != 0 || dy != 0);
    police_look_sweep(oi, !walking, dx, dy);   // goal 2 the cone, 1 / 3 / 7 the ring
    // Lane squads r5: the latched +0x48 subject: code +0x4C == 0, the sender of
    // class 29 / 28 / 31 and in sight (vt+0x44) -> he is the pick and +0x48 := 0.
    if (oi < police_latch_.size() && police_latch_[oi].sender1 != 0 &&
        police_latch_[oi].code == 0 && police_latch_[oi].sender1 <= all.size()) {
        const std::uint32_t l1 = police_latch_[oi].sender1;
        const Entity& x = all[l1 - 1];
        const int lc = x.kind == EntityKind::Person ? person_class(x, l1, &gang_boss_index1_) : -1;
        if ((lc == 29 || lc == 28 || lc == 31) && police_look_valid(all[oi], x)) {
            police_latch_[oi].sender1 = 0;
            return l1;
        }
    }
    const Entity& o = all[oi];
    std::uint32_t best = 0;
    int best_d = 10;
    for (unsigned k = 0; k < police_threat_count(o, fix_original_bugs_); ++k) {
        const std::uint32_t s1 = o.threat[k];
        if (s1 == 0 || s1 > all.size()) continue;
        const Entity& s = all[s1 - 1];
        const int d = std::abs(static_cast<int>(s.fine_col) - o.fine_col) +
                      std::abs(static_cast<int>(s.fine_row) - o.fine_row);
        if (best_d > d && s.alive) {
            best = s1;
            best_d = d;
        }
    }
    return best;
}

// vt+0xFC 0x516770 (the agent's vt+0x100 0x425790): with no shoot goal of his own, a kind-3
// goal on the man replaces his order (0x404A5C deletes the old). The recode's kind-3 goal is
// the KillPerson order (its police-hunter arm), as the raid's goal 26.
void World::police_look_shoot(std::size_t oi, std::size_t mi) {
    if (street_look_attack_gang(oi, nullptr) != -1) return;
    police_vt_fc(oi, mi);
    ++police_look_stats_.shoots;
    sim_log("police-look: tag-%u %zu shoots arrest-on-sight %zu (0x516770)",
            entities_.all()[oi].raw_tag, oi, mi);
}

// 0x516770's body: the kind-3 goal on `mi` replaces the officer's order (no-op while he already
// has a shoot goal, 0x516770's own test).
// Lane squads: 0x516770 hands his current order to 0x404A5C = 0x568F20 (its goals go,
// the order to the front of his queue, phase as it stands), then +0x54 := the new goal; the old
// order resumes when the shoot ends (it was `clear` + assign, which dropped his queue).
void World::police_vt_fc(std::size_t oi, std::size_t mi) {
    auto& all = entities_.all_mutable();
    if (oi >= all.size() || mi >= all.size()) return;
    if (street_look_attack_gang(oi, nullptr) != -1) return;
    Order k = police_kill_order(mi);
    // Lane squads r2: the kind-3 goal, retargeted by case 3 of the Update the look pass runs
    // (the constable / squad 0x516A70, the agent 0x425A90). A detail head (class 20) is not
    // looked: its goal stays the plain Kill.
    const Entity& oe = all[oi];
    if (police_look_officer(oe) ||
        (oe.raw_tag == 18 && police_squads_.find(static_cast<std::uint32_t>(oi) + 1) != nullptr))
        k.flags |= kOrderPoliceShoot;
    orders_.suspend_install(oi, k, OrderSystem::SuspendRule::AsIs);
    // 0x516770 / 0x425790 L37, before this officer's next scan.
    if (k.flags & kOrderPoliceShoot)
        orders_.refresh_installed_shoot(oi, movement_, entities_, *rng_);
    police_mark_pulled(oi);
}

// Lane squads r2 (4): 0x516A70 case 3 (the agent's 0x425A90
// the same with 0x428E70), run by the look pass on the update the ++tick makes a
// multiple of 8. The goal's target (+8): dying (+0x24 & 0x38000000) -> 0x4022FC re-finds him
// by id (the recode keeps a re-made man at his index, so it is the same man) and, still dying,
// 0x402A63(him) picks over his crew; a target out of sight (vt+0x44) -> 0x402A63(him) the
// same. The replacement takes the phase transition of the goal.
void World::police_shoot_retarget(std::size_t oi) {
    auto& all = entities_.all_mutable();
    const OrderQueue* q = orders_.queue(oi);
    const Order* o = q ? q->current() : nullptr;
    if (!o || (o->flags & kOrderPoliceShoot) == 0) return;
    std::uint32_t t1 = o->target_index1;
    if (t1 > all.size()) t1 = 0;
    const std::uint32_t was = t1;
    bool shift = t1 == 0;
    if (t1 != 0) {
        const Entity& t = all[t1 - 1];
        if (!t.alive || t.burning) t1 = police_look_pick(oi, t1, true);
        if (t1 && !police_look_valid(all[oi], all[t1 - 1])) {
            t1 = police_look_pick(oi, t1, true);
            shift = true;
        }
    } else {
        t1 = police_look_pick(oi, 0, true);   // no target, the plain pick
    }
    if (t1 == 0) {
        orders_.police_shoot_target(oi, 0, false, movement_, entities_);
        ++police_look_stats_.shoot_ends;
        sim_log("police-look: tag-%u %zu's shoot goal ends, nobody left (0x516A70 case 3)",
                all[oi].raw_tag, oi);
        return;
    }
    if (t1 == was && !shift) return;
    orders_.police_shoot_target(oi, t1, shift, movement_, entities_);
    ++police_look_stats_.retargets;
    sim_log("police-look: tag-%u %zu's shoot goal moves %u -> %u (0x516A70 case 3)",
            all[oi].raw_tag, oi, was, t1);
}

// The 0x70 record 0x74AB40 / 0x745E70 / 0x7496F0 fill for the squad's goal 26: +0x10 = 26, +0x1C
// the man, +0x14 / +0x18 his position words (the recode's KillPerson, police-hunter arm).
Order World::police_kill_order(std::size_t mi) const {
    const Entity& m = entities_.all()[mi];
    Order k;
    k.kind = OrderKind::KillPerson;
    k.flags = kOrderAutoIssued;
    k.target_id = m.id;
    k.target_index1 = static_cast<std::uint32_t>(mi) + 1;
    k.dest_col = m.fine_col;
    k.dest_row = m.fine_row;
    return k;
}

// Lane squads: 0x74A4C0 (class 18, thunk 0x406B77) / 0x587310 (class 20, thunk 0x406EF1), the
// squad's new order: the current one suspended (0x74A360 / 0x5871C0, OrderSystem::
// suspend_install), a new 0x70 record copied from `o` (0x568CF0) made current, then vt+0xC8
// (0x747F90) hands it to every man of +0x98 not dying: his +0x54 is overwritten with a copy
// (0x568CF0) re-rooted at his position (0x565F00), and vt+0x80. A top goal 10 is
// retained and copied after the car's vt+0x40 (0x74A4C0 / 0x587310,39-42).
// The man's own order stays under his copy and resumes when the copy goes (police_squad_copies), where retail
// re-copies the squad's next order (0x747B30's done arm, vt+0xC8). The F.B.I. details are
// records with no street members (fbi_pool.h): nothing to hand.
void World::police_squad_take(std::size_t head, const Order& o) {
    auto& all = entities_.all_mutable();
    if (head >= all.size()) return;
    const bool detail = all[head].raw_tag == 20;
    // 0x74A4C0 / 0x587310 only re-push a top 10. While approaching the
    // door the top goal is a walk. REDUCTION: no suspended journey runner.
    if (driving_.fetching(head)) {
        driving_.end_ride(entities_, head, movement_);
    } else {
        // 0x74A4C0 / 0x587310: a top 10, including the alighting
        // wait, calls the goal's car before suspension. Unlike 0x5E0780
        // there is no search through a pursuit or state-1 veto.
        std::uint32_t car1 = 0;
        if (driving_.car_goal_sub_state(head, &car1) && car1 && car1 <= all.size() && rng_ &&
            traffic_.arrive_615730(entities_, car1 - 1, *rng_))
            ++police_look_stats_.squad_car_stops;
    }
    // 0x74A360 0x5871C0: suspending a phase-3
    // escort pushes a timed goal 1 on the captive before the old
    // order loses its goals. The station walk (0x746950) is slot
    // phase 1 with a leg, the ride is phase 3.
    const auto* q = orders_.queue(head);
    const auto* old = q ? q->current() : nullptr;
    const int phase = orders_.exec_phase_of(head);
    if (old && old->kind == OrderKind::ArrestEscort && old->target_index1 &&
        old->target_index1 <= all.size() &&
        (old->phase() == 3 || phase == 3 || (phase == 1 && orders_.leg_active_of(head)))) {
        const auto t1 = old->target_index1;
        const Entity& t = all[t1 - 1];
        if (t.escort_officer == head + 1 || t.held_standing) {
            if (t.raw_tag != 28 && t.raw_tag != 31) {
                // 0x74A3DA: a bare 0x565C30 on the existing +54 order.
                orders_.set_lead_stop(t1 - 1, static_cast<std::uint16_t>(week_time()));
            } else if (movement_.quad_walkable(t.fine_col, t.fine_row, t.sub_x, t.sub_y)) {
                // 0x4DB3D0 tests just the head's quadrant. Each
                // +114 man gets his own order if missing and vt+80.
                const auto stop = [&](std::size_t i) {
                    orders_.push_lead_stop(i, static_cast<std::uint16_t>(week_time()));
                    (void)rng_->next_u32();  // 0x5D7110 L86,94-106
                    all[i].action = 2;
                };
                stop(t1 - 1);
                for (const auto m1 : crew_list(all, t1)) stop(m1 - 1);
            }
        }
    }
    orders_.suspend_install(head, o, detail ? OrderSystem::SuspendRule::Detail
                                            : OrderSystem::SuspendRule::Squad);
    police_mark_pulled(head);
    police_squad_hand(head);
}

// vt+0xC8 0x747F90 over the squad's current order (see police_squad_take).
void World::police_squad_hand(std::size_t head) {
    const OrderQueue* hq = orders_.queue(head);
    const Order* ho = hq ? hq->current() : nullptr;
    if (!ho) return;
    police_squad_hand_order(head, *ho);
}

// vt+0xC8 0x747F90 with `src` as the squad's +0x54 record: every +0x98 man not dying gets a copy.
void World::police_squad_hand_order(std::size_t head, const Order& src) {
    auto& all = entities_.all_mutable();
    const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!q) return;
    Order c = src;
    if (src.kind == OrderKind::ArrestEscort) {
        // Lane squads r10 (0x746950 case 3's men test): the squad's goal 32 is handed over the
        // moment it is made (0x7496F0, vt+0xC8 after the push), with no goal under it
        // yet, so each man's copy has none and his Update parks it (0x516A70: Stop(1,
        // 0), kind := 4). The recode's parked copy is the kind-4 Stand with the copy mark. The
        // squad's later phases route its men after it (0x746950 @0x746B..: 0x401B5E per man);
        // the recode's men stand parked until the escort ends. REDUCTION (named).
        c = Order{};
        c.kind = OrderKind::Stand;
    }
    c.flags = static_cast<std::uint32_t>(c.flags | kOrderAutoIssued | kOrderSquadCopy);
    // 0x568CF0 clones the squad's goal list onto each copy. Lane squads r8: the squad's own Kill
    // is run as retail's (police_squad_kill_update), so its goal 6 goes with the copy (the man's
    // 0x516A70 case 6, police_squad_man_pursuit) with its sight bit; the Stop that waits (goal 1)
    // is the squad's own and a man's goal 6 has no sub-state of his own (0x5DE7D0 reads none).
    // Lane squads r7: any other order's copy carries no squad goal mark (its men run their own
    // executors; reduction, named).
    if (src.kind == OrderKind::KillPerson && (src.flags & kOrderPoliceShoot) == 0)
        c.flags &= ~static_cast<std::uint32_t>(kOrderSquadWait | kOrderSquadGoalSubMask);
    else
        c.flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals);
    c.set_phase(0);
    const std::vector<std::uint32_t> men = q->members;
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& m = all[m1 - 1];
        if (!m.alive || m.custody) continue;   // +0x24 & 0x38000000
        // 0x747F90 / 0x584FC0 -> 0x568CF0. A replacement with
        // no car goal cannot leave a previous ride pinned over the new order.
        if (rng_) driving_.copy_member_ride(entities_, head, m1 - 1, movement_, *rng_);
        orders_.suspend_install(m1 - 1, c, OrderSystem::SuspendRule::AsIs);
        // 0x747F90: each copy refreshes before the next man.
        if (c.flags & kOrderPoliceShoot)
            orders_.refresh_installed_shoot(m1 - 1, movement_, entities_, *rng_);
        police_mark_pulled(m1 - 1);
    }
}

// Lane squads: a man's squad copy lasts while his squad's current order is the one copied (kind
// and target); then it goes and his own order resumes (police_squad_take's reduction). Run at
// the start of the police look pass.
void World::police_squad_copies() {
    auto& all = entities_.all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag < 17 || e.raw_tag > 20) continue;
        const OrderQueue* q = orders_.queue(i);
        const Order* mo = q ? q->current() : nullptr;
        if (!mo || (mo->flags & kOrderSquadCopy) == 0) continue;
        // 0x582060: a detail's +94 men are absent from the
        // precinct squad registry. Follow the owning detail instead.
        if (e.raw_tag == 19 && (mo->flags & kOrderFbiDetail)) {
            bool hunting = false;
            for (const auto& d : justice_.fbi().details) {
                if (d.bodies.size() < 2 || !d.bodies.front() || d.bodies.front() > all.size() ||
                    std::find(d.bodies.begin() + 1, d.bodies.end(), i + 1) == d.bodies.end())
                    continue;
                const auto h = d.bodies.front() - 1;
                const auto* hq = orders_.queue(h);
                const auto* hunt = hq ? hq->current() : nullptr;
                hunting = all[h].alive && !all[h].detached && hunt &&
                          hunt->kind == OrderKind::KillPerson && (hunt->flags & kOrderFbiDetail);
                break;
            }
            // The staggered Return pump takes these copies home
            // after the hunt, possibly several ticks from now.
            if (hunting || raid_squads_.is_member(i)) continue;
        }
        const PoliceSquad* sq = police_squads_.of_member(e);
        const OrderQueue* hq = sq ? orders_.queue(sq->head_index1 - 1) : nullptr;
        const Order* ho = hq ? hq->current() : nullptr;
        // Lane squads r8: the copies of the squad's own Kill (its goal 6 or goal 3, or parked as
        // kind 4 when the copy's goals ran out) last while that Kill is the squad's order: its
        // current one, or the one under the squad's goal 3 (the recode's shoot order on top).
        if (mo->kind == OrderKind::KillPerson || mo->kind == OrderKind::Stand) {
            // Lane squads r10: the parked copy of the squad's goal 32 lasts while the squad's
            // current order is that escort (0x746950 case 3 reads the men through vt+0xD0).
            if (mo->kind == OrderKind::Stand && ho && ho->kind == OrderKind::ArrestEscort &&
                (ho->flags & kOrderPoliceSquad) != 0)
                continue;
            if (ho && police_own_squad_kill(*ho)) continue;
            if (ho && ho->kind == OrderKind::KillPerson && (ho->flags & kOrderPoliceShoot) != 0 &&
                (ho->flags & kOrderSquadCopy) == 0 && hq->pending_count() > 0 &&
                police_own_squad_kill(hq->pending().front()))
                continue;
            if (mo->kind == OrderKind::KillPerson && ho && ho->kind == mo->kind &&
                ho->target_index1 == mo->target_index1)
                continue;
            orders_.drop_police_squad_copy(i);
            continue;
        }
        // Lane squads r12: the walking copy of the squad's escort (police_squad_route_men) lasts
        // while the escort is the squad's order, as its parked copy does.
        if (mo->kind == OrderKind::GoTo && (mo->flags & kOrderPoliceSquad) != 0 && ho &&
            ho->kind == OrderKind::ArrestEscort && (ho->flags & kOrderPoliceSquad) != 0)
            continue;
        if (ho && ho->kind == mo->kind && ho->target_index1 == mo->target_index1) continue;
        orders_.drop_police_squad_copy(i);
    }
}

// ---------------------------------------------------------------------------------------------
// Lane squads r8: the squad's own Kill as retail runs it. The squad
// tick 0x743CE0 (class 18, vt+0x4C) switches on the top goal of its order: none -> the kind's
// tick, for kind 0x1A 0x747B30; goal 1 -> the men test, then LABEL_36 (0x516A70 case
// 1); goal 6 ->, then 0x406E2E = 0x5DE910 -> 0x40788D = 0x5DF4C0 (class 18: v57 = 15).
// The goal's children (its walks) run through 0x405312 = 0x5E0160, which pushes the first one
// back on the order's stack and calls vt+0x4C again (@0x5E017B-@0x5E01BD): a walk runs as goal 2
// (LABEL_36, 0x516A70 case 2, ++tick), and with none it pushes Stop(1, 0) under the goal and
// ++tick (@0x5E01F3-@0x5E0203), which then runs as goal 1. So the squad's +0x44 tick moves while
// goal 6 is on (round 7's, "frozen", missed 0x5E0160; withdrawn).
// Returns true when the update goes on to the 0x516A70 arms of the look pass (the wait, or the
// goal's children); false for a kind tick alone (no 0x516A70, no ++tick) or a goal that ended.
bool World::police_squad_kill_update(std::size_t head) {
    Order* o = orders_.current_mutable(head);
    if (!o || !police_own_squad_kill(*o)) return false;
    if ((o->flags & kOrderSquadWait) != 0) {
        // 0x743CE0: every +0x98 man's +0x54 none or of kind 4 -> the Stop's count := 1,
        // and 0x5D2740 case 1 destroys it in the LABEL_36 run of this same update.
        if (police_squad_men_free(head))
            o->flags = static_cast<std::uint32_t>(o->flags & ~kOrderSquadWait);
        return true;
    }
    if ((o->flags & kOrderSquadPursuit) != 0) {
        Entity& e = entities_.all_mutable()[head];
        // (tick % 12) == 0 -> vt+0x48 and 0x51A430 (nothing for a goal 6);
        // ((tick + 8) & 0xF) == 0 -> vt+0x58; then the pursuit while the goal is still on top.
        if (police_t(e) % 12 == 0) police_look_prune(head);
        if (((police_t(e) + 8) & 0xF) == 0) police_squad_drain(head);
        o = orders_.current_mutable(head);
        if (!o || !police_own_squad_kill(*o) || (o->flags & kOrderSquadPursuit) == 0) return false;
        return police_squad_pursuit(head);
    }
    police_squad_kill_tick(head);
    return false;
}

// 0x747B30, the squad's kind-0x1A tick (read whole; lines from the PSEUDOCODE marker).
void World::police_squad_kill_tick(std::size_t head) {
    auto& all = entities_.all_mutable();
    Order* o = orders_.current_mutable(head);
    if (!o) return;
    Entity& e = all[head];
    const std::uint32_t t1 = o->target_index1;
    Entity* t = t1 != 0 && t1 <= all.size() ? &all[t1 - 1] : nullptr;
    // no target, a dying one (+0x24 & 0x38000000) or a gang person held (+0x84 & 0x80)
    // -> the done bit.
    if (!t || !t->alive || t->burning || (person_26_31(*t) && held(*t))) o->flags |= kOrderDone;
    if ((o->flags & kOrderDone) != 0) {
        // (@0x747E7D-@0x747EA9): the order deleted (vt 0), the next one popped
        // (0x40461F = 0x5691A0) as +0x54, then vt+0xC8 0x747F90 hands it to the men and vt+0x80.
        // Lane squads r9: the hand-off is made. 0x747F90 does nothing when +0x54 is none
        //So with no next order the men keep their copies (police_squad_copies drops
        // them on its next pass, as before). The popped order lost its goals when it was
        // suspended (0x568F20), so each man's copy has none and his Update parks it (0x516A70
        // Stop(1, 0), kind := 4):
        //  - a squad Kill under this one: each man gets its goal-less copy (police_squad_hand),
        //    parked at his next exec;
        //  - any other order (a post's 0x1E, a patrol): the man's own order resumes now, which is
        //    what the parked copy stands for (a post man's own order is the Stand naming his head
        //    that the post's goal-less hand-off gives, police_post_hand_off). REDUCTION (named, as
        //    round 1): retail overwrites his +0x54, the recode keeps his own order under the copy.
        sim_log("police-look: squad %zu's Kill on %u is done (0x747B30)", head, t1 - 1u);
        movement_.cancel_goto(head);
        orders_.drop_current(head);
        const OrderQueue* nq = orders_.queue(head);
        const Order* nx = nq ? nq->current() : nullptr;
        if (nx && police_own_squad_kill(*nx)) {
            police_squad_hand(head);
        } else if (nx) {
            if (const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1)) {
                const std::vector<std::uint32_t> men = q->members;
                for (const std::uint32_t m1 : men)
                    if (m1 != 0 && m1 <= all.size() && all[m1 - 1].alive && !all[m1 - 1].custody)
                        orders_.drop_police_squad_copy(m1 - 1);
            }
        }
        return;
    }
    switch (o->phase()) {
        case 0: {
            // vt+0xD0 0x744FE0 false -> 0x40124E(1, 0) (goal 1, the wait) and vt+0x80.
            if (!police_squad_men_idle(head)) {
                movement_.cancel_goto(head);
                o->flags |= kOrderSquadWait;
                return;
            }
            // a class 28 / 31 target, or a class 29's +0xBC head: him and every man of
            // his +0x114 list +0x84 |= 0x40 (wanted).
            police_squad_crew_mark(t1);
            // LABEL_32: order +0x20 := 0, phase 1, goal 6 = 0x401B77 = 0x565B00(the
            // target, his Pos, 3, the order's +0x0C bit 5 ? 4 : 1) (the recode's kOrderReport is
            // retail's 0x20; 0x74AB40 / 0x745E70 / 0x7496F0's records leave it clear).
            o->money = 0;
            o->set_phase(1);
            std::uint32_t f = o->flags & ~static_cast<std::uint32_t>(kOrderSquadGoals);
            f |= kOrderSquadPursuit;
            if ((o->flags & kOrderReport) != 0) f |= kOrderSquadMode4;
            o->flags = with_squad_goal_sub(f, 0);
            o->dest_col = t->fine_col;
            o->dest_row = t->fine_row;
            o->dest_sub_x = t->sub_x;
            o->dest_sub_y = t->sub_y;
            // the goal's sight bit is clear on a new goal, so vt+0xBC (0x51A550(16, 0,
            // him)) true -> the bit and order +0x20 := +0xA4 + 1 (the men count and himself).
            if (police_ring_sees(e, *t)) {
                o->flags |= kOrderSquadSight;
                const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
                o->money = static_cast<std::int32_t>((q ? q->members.size() : 0) + 1);
            }
            sim_log("police-look: squad %zu pursues %u (0x747B30 goal 6, +0x20 %d)", head, t1 - 1u,
                    o->money);
            police_squad_hand(head);   // vt+0xC8 0x747F90, then vt+0x80
            return;
        }
        case 1: {
            // (@0x747D7D-@0x747DB2): the target's cell a building (0x4080C6 = 0x6064C0 on
            // his Pos) and the squad on that cell -> his vt+0x30 (`call [eax+30h]`, no argument)
            // and phase 2. Lane squads r9: vt+0x30 is the class Die (vtables 0x77EF60 / 0x781878
            // / 0x77E848 +0x30 -> 0x4C7700 / 0x6F84B0 / 0x496FF0; the base 0x5DB940), the same
            // call the strike 0x4E0220 makes (@0x4E0288): OrderSystem::die, whose gate takes a
            // live or burning man only. The arm makes no credit, report or cascade.
            if (police_building_cell(t->fine_col, t->fine_row) && e.fine_col == t->fine_col &&
                e.fine_row == t->fine_row) {
                sim_log("police-look: squad %zu is on %u's building cell: his Die (0x747B30 "
                        "vt+0x30)",
                        head, t1 - 1u);
                if (orders_.die(t1 - 1, entities_, *rng_)) ++police_look_stats_.squad_dies;
                if (Order* o2 = orders_.current_mutable(head)) o2->set_phase(2);
                return;
            }
            if (o->money <= 0) {
                // dying -> phase 2 and the done bit; else 0x401B5E = 0x568870 (case 0x1A:
                // +0x20 := 0 and a new goal 6, a = 3, mode 4, on the target's Pos), vt+0xC8,
                // vt+0x80. The phase stays 1.
                if (!t->alive || t->burning) {
                    o->set_phase(2);
                    o->flags |= kOrderDone;
                    return;
                }
                o->money = 0;
                std::uint32_t f = o->flags & ~static_cast<std::uint32_t>(kOrderSquadGoals);
                f |= kOrderSquadPursuit | kOrderSquadMode4;
                o->flags = with_squad_goal_sub(f, 0);
                o->dest_col = t->fine_col;
                o->dest_row = t->fine_row;
                o->dest_sub_x = t->sub_x;
                o->dest_sub_y = t->sub_y;
                police_squad_hand(head);
                return;
            }
            // +0x20 > 0 -> phase 2, the order's kind := 3 for 0x568870 (case 3: +0x20 :=
            // 0 and the shoot goal 0x401FFF(target)) and for vt+0xC8 (each man a kind-3 copy with
            // that goal), vt+0x80, then kind := 26. The recode's goal 3 is the policeman's shoot
            // order (kOrderPoliceShoot) on top of the Kill, which resumes when it ends.
            o->set_phase(2);
            o->money = 0;
            Order sh = police_kill_order(t1 - 1);
            sh.flags |= kOrderPoliceShoot;
            sim_log("police-look: squad %zu and its men shoot at %u (0x747B30 phase 1)", head,
                    t1 - 1u);
            police_squad_hand_order(head, sh);
            orders_.suspend_install(head, sh, OrderSystem::SuspendRule::AsIs);
            // 0x747B30: the head follows the men.
            orders_.refresh_installed_shoot(head, movement_, entities_, *rng_);
            return;
        }
        case 2:
            // dying -> the done bit; else phase 0.
            if (!t->alive || t->burning) o->flags |= kOrderDone;
            else o->set_phase(0);
            return;
        default:
            // any other phase returns. The recode's former executor (execute_kill) left
            // phases 1-6 on an older save's squad Kill: it starts over at phase 0.
            o->set_phase(0);
            return;
    }
}

// 0x5DE910 (kind 0x1A; vt+0xE4 0x74ADB0 = +0xB8 car none) -> 0x5DF4C0 for class 18 (v57 = 15),
// read. REDUCTION (named): a squad with a car (+0xB8) runs the twin 0x5DE990 in retail;
// the recode's riding squad (the backup) does not reach here while it rides (the look pass
// skips riders), and on foot it takes 0x5DF4C0.
bool World::police_squad_pursuit(std::size_t head) {
    auto& all = entities_.all_mutable();
    Order* o = orders_.current_mutable(head);
    if (!o) return false;
    Entity& e = all[head];
    const auto pop = [&] {   // 0x4030D5 = 0x563150 and the goal destroyed (its walks with it)
        o->flags &= ~static_cast<std::uint32_t>(kOrderSquadPursuit | kOrderSquadGoalSubMask |
                                                kOrderSquadSight | kOrderSquadMode4);
        movement_.cancel_goto(head);
        return false;
    };
    const std::uint32_t t1 = o->target_index1;
    Entity* t = t1 != 0 && t1 <= all.size() ? &all[t1 - 1] : nullptr;
    // a dying target is re-found by id (0x4022FC; the recode keeps a re-made man at
    // his index, so it is the same man), still dying -> none; none -> the goal ends.
    if (!t || !t->alive || t->burning) return pop();
    // every (tick + 16) % (32 / speed) == 0, the goal's sight bit: on and vt+0x44
    // false -> off and vt+0x5C(this, this, 5); off and vt+0xBC(16, 0, him) -> on and
    // vt+0x5C(this, this, 2). 0x745E70 codes 2 / 5 recount order +0x20.
    const int per = std::max(1, 32 / std::max(1, orders_.tick_scale()));
    if ((police_t(e) + 16) % per == 0) {
        if ((o->flags & kOrderSquadSight) != 0) {
            if (!police_look_valid(e, *t)) {
                o->flags &= ~static_cast<std::uint32_t>(kOrderSquadSight);
                police_squad_recount(head);
            }
        } else if (police_ring_sees(e, *t)) {
            o->flags |= kOrderSquadSight;
            police_squad_recount(head);
        }
    }
    const bool bld = police_building_cell(t->fine_col, t->fine_row);
    const bool same = e.fine_col == t->fine_col && e.fine_row == t->fine_row;
    const auto at_target = [&] {   // the goal's dest := his Pos
        o->dest_col = t->fine_col;
        o->dest_row = t->fine_row;
        o->dest_sub_x = t->sub_x;
        o->dest_sub_y = t->sub_y;
    };
    const auto walk = [&](int col, int row, int sx, int sy, bool run) {
        police_squad_walk(head, col, row, sx, sy, run);
        return true;   // LABEL_170: vt+0xCC, vt+0x80, then 0x405312 runs the children
    };
    const auto set_sub = [&](unsigned v) { o->flags = with_squad_goal_sub(o->flags, v); };
    // (v61 is a gang hunter's: v57 == 15 leaves it 0). v62: order +0x20 > 0, or the
    // squad on his cell and that cell a building.
    const bool v62 = o->money > 0 || (same && bld);
    if (v62) {
        if (squad_goal_sub(o->flags) != 4) {
            // sub-state 4, 0x407FD1 = 0x5631B0 (the children go), vt+0xCC, vt+0x80.
            set_sub(4);
            movement_.cancel_goto(head);
            police_squad_copy_walks(head, false, 0, 0, 0, 0, false);
        }
    } else if (squad_goal_sub(o->flags) == 4 && bld) {
        // back to sub-state 2, a walk (speed 0) to his Pos.
        set_sub(2);
        at_target();
        return walk(t->fine_col, t->fine_row, t->sub_x, t->sub_y, false);
    }
    const bool walking = movement_.goto_active(head);
    switch (squad_goal_sub(o->flags)) {
        case 0:
            // mode (+0x18 bits 3-5) 1 -> a dest set -> sub-state 2 (no walk yet, no
            // children run); mode 4 with v57 == 15 -> LABEL_62: sub-state 2, dest := his Pos, the
            // walk at a run (0x407068 = 0x564060(Pos, dest, 1, 0)).
            if ((o->flags & kOrderSquadMode4) == 0) {
                if (o->dest_col == 0xFFFF) return pop();
                set_sub(2);
                return false;
            }
            if (o->dest_col == 0xFFFF) return pop();
            set_sub(2);
            at_target();
            movement_.cancel_goto(head);
            return walk(o->dest_col, o->dest_row, o->dest_sub_x, o->dest_sub_y, true);
        case 2:
            // children -> they run; none: on the dest cell -> sub-state 3 and a run
            // to 0x407144 = 0x60B2D0(his Pos, 20) from the squad's Pos; else LABEL_115, the run
            // to the goal's dest again.
            if (walking) return true;
            if (e.fine_col == o->dest_col && e.fine_row == o->dest_row) {
                set_sub(3);
                // 0x60B2D0: the point up to 20 cells from the squad toward him. REDUCTION
                // (named): within 20 cells it is his Pos (the 256-step angle table's rounding is
                // not made); the recode's targets are never 20 cells off the dest cell here.
                return walk(t->fine_col, t->fine_row, t->sub_x, t->sub_y, true);
            }
            return walk(o->dest_col, o->dest_row, o->dest_sub_x, o->dest_sub_y, true);
        case 3:
            // children -> they run; none -> mode 1 (<= 3) or 4 with v57 == 15 -> the
            // goal ends.
            if (walking) return true;
            return pop();
        case 4: {
            // . Not v62 -> sub-state 2, LABEL_169 (the children go, vt+0xCC).
            if (!v62) {
                set_sub(2);
                movement_.cancel_goto(head);
                police_squad_copy_walks(head, false, 0, 0, 0, 0, false);
                return true;
            }
            at_target();
            // a = 3 (0x747B30 / 0x568870 push 3): the point is his (a class 29's +0xBC head's;
            // 17 / 19 would be +0x88: no police target here); vt+0xC4 0x74AC10 (the squad's own
            // vt+0xC0 holds, and its men outvote it no) or the squad on his building cell -> the
            // goal ends.
            std::size_t pi = t1 - 1;
            if (person_class(*t, t1, &gang_boss_index1_) == 29 && t->head_index1 != 0 &&
                t->head_index1 <= all.size())
                pi = t->head_index1 - 1;
            if (police_squad_c4(head, pi) || (same && bld)) return pop();
            // The sight vote may fail even on the target's street cell. End only
            // a completed leg to that cell, leaving a cancelled or active run alone.
            if (same && !walking && movement_.goto_done(head)) {
                const auto leg = movement_.walk_probe(head);
                if (leg.has_agent && leg.dest_col == t->fine_col && leg.dest_row == t->fine_row)
                    return pop();
            }
            // no walk -> LABEL_158, the run to the dest; a walk heading the wrong way
            // on an axis (its sign byte against the dest's) -> LABEL_81, the run again.
            if (!walking)
                return walk(o->dest_col, o->dest_row, o->dest_sub_x, o->dest_sub_y, true);
            int wx = 0, wy = 0;
            if (movement_.walk_dir(head, wx, wy)) {
                const int ddx = 96 * (static_cast<int>(o->dest_col) - e.fine_col) +
                                o->dest_sub_x - e.sub_x;
                const int ddy = 96 * (static_cast<int>(o->dest_row) - e.fine_row) +
                                o->dest_sub_y - e.sub_y;
                if ((wx != 0 && sign_of(wx) + sign_of(ddx) == 0) ||
                    (wy != 0 && sign_of(wy) + sign_of(ddy) == 0)) {
                    movement_.cancel_goto(head);
                    return walk(o->dest_col, o->dest_row, o->dest_sub_x, o->dest_sub_y, true);
                }
            }
            return true;
        }
        default:
            return pop();
    }
}

// 0x407068 = 0x564060 on the squad (its goal 6's child walk), then vt+0xCC 0x744930.
void World::police_squad_walk(std::size_t head, int col, int row, int sx, int sy, bool run) {
    movement_.ensure_agent(head);
    movement_.set_controlled(head, true);
    if (movement_.order_goto(head, col, row)) {
        movement_.set_dest_sub(head, sx, sy);
        movement_.set_run(head, run);
    }
    police_squad_copy_walks(head, true, col, row, sx, sy, run);
}

// 0x562990's end-byte roll of a goal: up / down by 8 * (0..3) until the point lies on a street
// quadrant of the cell (25 tries).
int World::police_end_roll(int col, int row, int base, int other, bool y_axis) {
    int v = base;
    for (int tries = 0; tries < 25;) {
        const bool up = (rng_->next_u32() % 2u) != 0;
        const int k = 8 * static_cast<int>(rng_->next_u32() % 4u);
        const int nv = up ? base + k : base - k;
        if (nv < 0 || nv > 0x5F) continue;
        ++tries;
        v = nv;
        if (movement_.street_quadrant(col, row, y_axis ? other : nv, y_axis ? nv : other)) break;
    }
    return v;
}

// Lane squads r12 (the escort's men routed after the head). 0x746950
// phase 0 (LABEL_42, @0x746A..-@0x746C..): the order's dest := the captive's point, the squad's
// own route 0x401B5E, then for each +0x98 man his order's dest := the same point, kind 0, flag
// 0x10 cleared and 0x401B5E from his own Pos (a route of his own), vt+0x80; phases 1 / 2 send the
// squad to the station by 0x40131B and hand the head's goals to the men (vt+0xC8, 0x747F90). So
// every man walks to the same cell as the head, then has no goal and his Update parks him
// (0x516A70). Port: each man holding the squad's escort copy (the parked kind-4 Stand
// of police_squad_hand_order, or his walking copy of an earlier leg).
// 0x746950: separate routes to one Pos6.:
// 0x744A70 hands off the station route with vt+0xC8.
void World::police_squad_route_men(std::size_t head, int col, int row, bool copy) {
    auto& all = entities_.all_mutable();
    const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!q) return;
    Order c;
    c.kind = OrderKind::GoTo;
    c.flags = kOrderAutoIssued | kOrderSquadCopy | kOrderPoliceSquad;
    c.dest_col = static_cast<std::uint16_t>(col);
    c.dest_row = static_cast<std::uint16_t>(row);
    c.dest_sub_x = c.dest_sub_y = 48;
    if (!copy) {
        const auto* hq = orders_.queue(head);
        const auto* ho = hq ? hq->current() : nullptr;
        if (ho && ho->target_index1 && ho->target_index1 <= all.size()) {
            const auto& captive = all[ho->target_index1 - 1];
            if (captive.fine_col == col && captive.fine_row == row) {
                c.dest_sub_x = captive.sub_x;
                c.dest_sub_y = captive.sub_y;
                movement_.set_dest_sub(head, c.dest_sub_x, c.dest_sub_y);
            }
        }
    }
    std::vector<std::uint32_t> recipients;
    for (const std::uint32_t m1 : q->members) {
        if (m1 == 0 || m1 > all.size()) continue;
        const std::size_t mi = m1 - 1;
        const Entity& m = all[mi];
        if (!m.alive || m.custody || !m.on_map() || driving_.riding(mi)) continue;
        const OrderQueue* mq = orders_.queue(mi);
        const Order* mo = mq ? mq->current() : nullptr;
        if (!mo || (mo->flags & kOrderSquadCopy) == 0 ||
            (mo->kind != OrderKind::Stand && mo->kind != OrderKind::GoTo))
            continue;
        if ((mo->flags & kOrderPoliceSquad) == 0 && mo->kind == OrderKind::GoTo) continue;
        if (copy)
            recipients.push_back(m1 - 1);
        else
            orders_.suspend_install(mi, c, OrderSystem::SuspendRule::AsIs);
        police_mark_pulled(mi);
    }
    if (!recipients.empty())
        orders_.police_post_hand_off(head, c, true, movement_, entities_, *rng_, &recipients);
}

// Lane squads r15 (the escort car, 0x746950 phase 0 @0x7469C7-@0x746C14).
// With the squad's own car (+0xB8) retail calls 0x617010 on it (ecx kept from @0x7469C7) with the
// captive's point; with none 0x408D3C = 0x5737D0 makes one (new 0x168, vt+0x3C onto the station
// point city+0xEE8 = the department's +3816 ring, +0x54 |= 4: the investigation former's car,
// police_issue_investigation_car) and sends it to the same point; the squad is appended to the
// car's rider list +0x28 either way (the recode's riders are the mover's calls to every car).
// 0x746950 tests no driver. 0x617090 decides whether the
// existing journey accepts a new destination.
bool World::police_escort_car_send(std::size_t head, int col, int row) {
    auto& all = entities_.all_mutable();
    if (head >= all.size()) return false;
    PoliceSquad* sq = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!sq) return false;
    if (sq->car_index1 == 0) police_issue_investigation_car(static_cast<std::uint32_t>(head) + 1);
    sq = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!sq || sq->car_index1 == 0 || sq->car_index1 > all.size()) return false;
    const std::size_t car = sq->car_index1 - 1;
    if (!all[car].alive) return false;
    MoverPos6 dest{static_cast<std::uint16_t>(col), static_cast<std::uint16_t>(row), 48, 48};
    // An interrupted boarding goal can leave the car blocked by its own door.
    aux_close_all(all[car]);
    return traffic_.journey_617010(entities_, car, dest, *rng_);
}

// 0x6121F0's arrival call (code 6, vt+0x5C 0x745E70) reaches the squad through the car's rider list.
bool World::police_escort_car_arrived(std::size_t head) const {
    const PoliceSquad* sq = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!sq || sq->car_index1 == 0) return false;
    const auto& calls = car_arrivals_;   // the calls since the last person update (see run_sim_tick)
    return std::find(calls.begin(), calls.end(), sq->car_index1 - 1) != calls.end();
}

// 0x746950 case 2 @0x746E6C-@0x746E8E: class 26 +0xAC / 27 +0xEC / 28 and 31 +0x154 := the squad's +0xB8.
// Entity::car_slot1 holds this temporary destination on all four classes.
void World::police_escort_car_seat(std::size_t head, std::size_t captive) {
    auto& all = entities_.all_mutable();
    const PoliceSquad* sq = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!sq || captive >= all.size()) return;
    Entity& c = all[captive];
    if (c.raw_tag == 26 || c.raw_tag == 27 || c.raw_tag == 28 || c.raw_tag == 31)
        c.car_slot1 = sq->car_index1;
}

// Lane squads r17: the F.B.I. detail's escort car, 0x583DC0 phase 0 @0x583E37-@0x583E4F.
// Retail: the detail's own car (+0xB4, made with the detail at the F.B.I. station point,
// 0x4F6ED0: new 0x164, vt+0x3C onto +0x158, +0x54 |= 4) gets 0x617010 with the captive's
// point and the detail is appended to its rider list (0x406B0E = 0x4A1390); with none 0x4F73D0
// makes one at the station. The escorting officer's entry remains the
// per-order reference, including on old saves which carry only this entry.
bool World::fbi_escort_car_send(std::size_t head, int col, int row) {
    auto& all = entities_.all_mutable();
    if (head >= all.size()) return false;
    const auto head1 = static_cast<std::uint32_t>(head) + 1;
    auto it = fbi_detail_car1_.find(head1);
    if (it == fbi_detail_car1_.end() || !it->second) {
        // 0x583DC0: the assignment precedes the rider link. Only
        // a real detail can request a new car, not a scripted police escort.
        for (auto& d : justice_.fbi().details) {
            if (!d.raid || d.car_index1 ||
                std::find(d.bodies.begin(), d.bodies.end(), head1) == d.bodies.end()) continue;
            fbi_issue_car(d, false, *rng_);
            if (d.car_index1) it = fbi_detail_car1_.insert_or_assign(head1, d.car_index1).first;
            break;
        }
    }
    if (it == fbi_detail_car1_.end() || !it->second || it->second > all.size()) return false;
    const std::size_t car = it->second - 1;
    if (!all[car].alive) return false;
    MoverPos6 dest{static_cast<std::uint16_t>(col), static_cast<std::uint16_t>(row), 48, 48};
    // An interrupted boarding goal can leave the car blocked by its own door.
    aux_close_all(all[car]);
    return traffic_.journey_617010(entities_, car, dest, *rng_);
}

bool World::fbi_escort_car_arrived(std::size_t head) const {
    const auto it = fbi_detail_car1_.find(static_cast<std::uint32_t>(head) + 1);
    if (it == fbi_detail_car1_.end() || it->second == 0) return false;
    const auto& calls = car_arrivals_;
    return std::find(calls.begin(), calls.end(), it->second - 1) != calls.end();
}

// 0x583DC0 case 2 @0x58428B-@0x5842AD: class 26 +0xAC / 27 +0xEC / 28 and 31 +0x154 := +0xB4.
void World::fbi_escort_car_seat(std::size_t head, std::size_t captive) {
    auto& all = entities_.all_mutable();
    const auto it = fbi_detail_car1_.find(static_cast<std::uint32_t>(head) + 1);
    if (it == fbi_detail_car1_.end() || captive >= all.size()) return;
    Entity& c = all[captive];
    if (c.raw_tag == 26 || c.raw_tag == 27 || c.raw_tag == 28 || c.raw_tag == 31)
        c.car_slot1 = it->second;
}

// Both station helpers test the 1800-unit gap from the car or a
// river crossing (0x744A70 / 0x5821A0).
bool World::escort_ride(std::size_t head, std::size_t captive, bool fbi, int col, int row) {
    const auto& all = entities_.all();
    if (head >= all.size() || captive >= all.size()) return false;
    const auto head1 = static_cast<std::uint32_t>(head) + 1;
    if (fbi) {
        const auto it = fbi_detail_car1_.find(head1);
        if (it == fbi_detail_car1_.end() || !it->second || it->second > all.size()) return false;
        const auto car = it->second - 1;
        if (!driving_.vehicle_wanted(all[head], all[car], col, row) ||
            !driving_.start_squad_ride(entities_, head, car, static_cast<std::uint16_t>(col),
                                       static_cast<std::uint16_t>(row), movement_)) return false;
        // 0x582290: the detail's own +0x94 members.
        for (const auto& detail : justice_.fbi().details) {
            if (!detail.raid || detail.car_index1 != it->second) continue;
            for (const auto m1 : detail.bodies) {
                if (!m1 || m1 == head1 || m1 > all.size()) continue;
                const auto* q = orders_.queue(m1 - 1);
                if (q && q->current() && q->current()->kind != OrderKind::GoTo &&
                    q->current()->kind != OrderKind::Stand) continue;
                (void)driving_.start_squad_man_ride(entities_, m1 - 1, head, movement_);
            }
            break;
        }
    } else if (!police_squad_ride_start(head, col, row)) {
        return false;
    }
    // 0x747EC0 / 0x584EF0 copies the goals to the held man.
    // Both heads check his goal 10 before departure (0x743CE0,
    // 0x5815C0). A held-standing command has no follow.
    const Entity& target = all[captive];
    if (!target.held_standing && target.escort_officer == head1)
        (void)driving_.start_squad_man_ride(entities_, captive, head, movement_);
    return true;
}

// vt+0xCC 0x744930: every +0x98 man not dying has his goals popped down to a goal 6 (a new one,
// cloned from the squad's top goal, when he has none: 0x40515F(6), 0x401D84), the squad goal's
// children copied under it (0x40931D) and re-rooted at him (0x4081BB = 0x565F00), then vt+0x80.
// The recode: a man not on a goal-6 copy takes one of the squad's Kill (REDUCTION, named: the
// record's kind becomes the squad's 26 where retail keeps his record's kind 4 / 3 under the new
// goal 6). The +0xCC re-root below uses the still-uncut child list. No
// walk: his goal 6 keeps no child and he stops.
void World::police_squad_copy_walks(std::size_t head, bool walk, int col, int row, int sx, int sy,
                                    bool run) {
    auto& all = entities_.all_mutable();
    const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    const Order* ho = orders_.current_mutable(head);
    if (!q || !ho || !police_own_squad_kill(*ho)) return;
    Order c = *ho;
    const std::vector<std::uint32_t> men = q->members;
    const CivilianRouteArms arms(civilians_, movement_);
    std::vector<MovementSystem::WorldGoal> goals;
    const bool pushed = walk && head < all.size() &&
                        movement_.pushed_goals(head, all[head], *rng_, &arms, goals);
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size()) continue;
        const std::size_t mi = m1 - 1;
        const Entity& m = all[mi];
        if (!m.alive || m.burning || m.custody || m.falling) continue;   // +0x24 & 0x38000000
        // 0x744930: pop to goal 6, then 0x562F00 replaces the child list.
        driving_.end_ride(entities_, mi, movement_);
        const OrderQueue* mq = orders_.queue(mi);
        const Order* mo = mq ? mq->current() : nullptr;
        if (!mo || mo->kind != OrderKind::KillPerson ||
            (mo->flags & (kOrderSquadCopy | kOrderSquadPursuit)) !=
                (kOrderSquadCopy | kOrderSquadPursuit)) {
            Order mc = c;
            mc.flags = static_cast<std::uint32_t>(mc.flags | kOrderAutoIssued | kOrderSquadCopy);
            mc.flags &= ~static_cast<std::uint32_t>(kOrderSquadWait | kOrderSquadGoalSubMask);
            mc.set_phase(0);
            orders_.suspend_install(mi, mc, OrderSystem::SuspendRule::AsIs);
            police_mark_pulled(mi);
        }
        movement_.ensure_agent(mi);
        movement_.set_controlled(mi, true);
        movement_.cancel_goto(mi);
        if (pushed) {
            movement_.copy_goals(mi, m, *rng_, &arms, goals, run);
        } else if (walk && movement_.order_goto(mi, col, row)) {
            // Legacy mover only, no signed goals.
            movement_.set_dest_sub(mi, sx, sy);
            movement_.set_run(mi, run);
        }
        (void)rng_->next_u32();   // 0x744930 L48, 0x519470 -> 0x5D7110 L86
    }
    if (pushed) movement_.set_goals(head, all[head], goals, true);   // 0x744930 L51
}

// vt+0xD0 0x744FE0: every +0x98 man (no life test) idle: his +0x54 none or of kind 4, or his
// top goal a Stop with +10 set, a goal 12, or a goal 6 whose own top is such a Stop (a man
// standing under his goal-6 copy, 0x5E0160's Stop(1, 0)).
bool World::police_squad_men_idle(std::size_t head) const {
    const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!q) return true;
    for (const std::uint32_t m1 : q->members) {
        if (m1 == 0 || m1 > entities_.all().size()) continue;
        const OrderQueue* mq = orders_.queue(m1 - 1);
        const Order* mo = mq ? mq->current() : nullptr;
        if (mo && mo->kind == OrderKind::Patrol && mo->target_index1 == q->head_index1 &&
            !movement_.goto_active(m1 - 1) && !driving_.riding(m1 - 1))
            continue;
        if (!mo || (mo->kind == OrderKind::Stand && mo->money <= 0)) continue;
        if (mo->kind == OrderKind::KillPerson &&
            (mo->flags & (kOrderSquadCopy | kOrderSquadPursuit)) ==
                (kOrderSquadCopy | kOrderSquadPursuit) &&
            !movement_.goto_active(m1 - 1))
            continue;
        return false;
    }
    return true;
}

// 0x743CE0: every +0x98 man's +0x54 none or of kind 4.
bool World::police_squad_men_free(std::size_t head) const {
    const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!q) return true;
    for (const std::uint32_t m1 : q->members) {
        if (m1 == 0 || m1 > entities_.all().size()) continue;
        const OrderQueue* mq = orders_.queue(m1 - 1);
        const Order* mo = mq ? mq->current() : nullptr;
        if (mo && mo->kind == OrderKind::Patrol && mo->target_index1 == q->head_index1 &&
            !movement_.goto_active(m1 - 1) && !driving_.riding(m1 - 1))
            continue;
        if (mo && mo->kind != OrderKind::Stand) return false;
    }
    return true;
}

// 0x745E70 codes 2 / 5: with an order, the goal-6 goals whose sight bit (+0x18 &
// 0x40) is on are counted, the squad's own and each +0x98 man's (no life test), into order +0x20.
// The squad's order is its Kill, current or under its goal 3 (the recode's shoot order on top).
void World::police_squad_recount(std::size_t head) {
    const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
    if (!q || !entities_.all()[head].alive) return;   // L103: dying -> nothing
    Order* k = orders_.current_mutable(head);
    if (k && !police_own_squad_kill(*k)) {
        Order* p = orders_.pending_front_mutable(head);
        k = (k->kind == OrderKind::KillPerson && (k->flags & kOrderPoliceShoot) != 0 && p &&
             police_own_squad_kill(*p))
                ? p
                : nullptr;
    }
    if (!k) return;
    const auto sees = [](const Order* x) {
        return x && x->kind == OrderKind::KillPerson &&
               (x->flags & (kOrderSquadPursuit | kOrderSquadSight)) ==
                   (kOrderSquadPursuit | kOrderSquadSight);
    };
    std::int32_t n = sees(k) ? 1 : 0;
    for (const std::uint32_t m1 : q->members) {
        if (m1 == 0 || m1 > entities_.all().size()) continue;
        const OrderQueue* mq = orders_.queue(m1 - 1);
        if (sees(mq ? mq->current() : nullptr)) ++n;
    }
    k->money = n;
}

// vt+0xBC 0x51A550(16, 0, x) on a constable / squad: nothing when his own cell is a building
// (its vt+0x20); else the rings 0..9 round him (the loop ends at 10 whatever a2 says)
// over street cells for x himself: class 26..31 (0x712D30), not dying, a clear line from him
// (0x407C1B(x's Pos, 0)). A rider is in no cell chain.
bool World::police_ring_sees(const Entity& o, const Entity& x) const {
    if (!grid_ || x.aboard || !person_26_31(x) || !x.alive || x.burning) return false;
    const Cell* oc = grid_->at(o.fine_col, o.fine_row);
    if (!oc || oc->type != 0) return false;
    const Cell* xc = grid_->at(x.fine_col, x.fine_row);
    if (!xc || xc->type != 0) return false;
    const int dx = std::abs(static_cast<int>(x.fine_col) - o.fine_col);
    const int dy = std::abs(static_cast<int>(x.fine_row) - o.fine_row);
    if (dx >= 10 || dy >= 10) return false;
    return los_clear(*grid_, o.fine_col, o.fine_row, o.sub_x, o.sub_y, x.fine_col, x.fine_row,
                     x.sub_x, x.sub_y);
}

// 0x6064C0 (thunk 0x4080C6): the cell at a Pos is a building (its vt+0x20 1..11).
bool World::police_building_cell(int col, int row) const {
    if (!grid_ || col < 0 || row < 0) return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    return c && c->type >= 1 && c->type <= 11;
}

// vt+0xC4 0x74AC10 at `pi`'s Pos: the squad's own vt+0xC0 false -> false; else yes = 1 and each
// +0x98 man (no life test) votes by his vt+0xC0; no < yes. vt+0xC0 is 0x51B220 for the squad and
// the constable alike: the line 0x407C1B and the hit table 0x40416F(weapon, distance / 96) > 0.
// REDUCTION (named, as the recode's shoot goal ports it): the table is read as reach within 7
// cells (its 8 bands) for any weapon.
bool World::police_squad_c4(std::size_t head, std::size_t pi) const {
    const auto& all = entities_.all();
    if (!grid_ || pi >= all.size()) return false;
    const Entity& p = all[pi];
    const auto c0 = [&](const Entity& s) {
        const int ddx = 96 * (static_cast<int>(p.fine_col) - s.fine_col) + p.sub_x - s.sub_x;
        const int ddy = 96 * (static_cast<int>(p.fine_row) - s.fine_row) + p.sub_y - s.sub_y;
        const double d = std::sqrt(static_cast<double>(ddx) * ddx + static_cast<double>(ddy) * ddy);
        if (static_cast<int>(d) / 96 > 7) return false;
        return los_clear(*grid_, s.fine_col, s.fine_row, s.sub_x, s.sub_y, p.fine_col, p.fine_row,
                         p.sub_x, p.sub_y);
    };
    if (!c0(all[head])) return false;
    int yes = 1, no = 0;
    if (const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1))
        for (const std::uint32_t m1 : q->members) {
            if (m1 == 0 || m1 > all.size()) continue;
            if (c0(all[m1 - 1])) ++yes;
            else ++no;
        }
    return no < yes;
}

// 0x747B30: the target class 28 / 31 (or a class 29's +0xBC head) is marked +0x84 |=
// 0x40 (wanted), and so is every man of his +0x114 list (crew_list).
void World::police_squad_crew_mark(std::uint32_t t1) {
    auto& all = entities_.all_mutable();
    if (t1 == 0 || t1 > all.size()) return;
    const Entity& t = all[t1 - 1];
    const int cls = person_class(t, t1, &gang_boss_index1_);
    std::uint32_t v8 = 0;
    if (cls == 28 || cls == 31) v8 = t1;
    else if (cls == 29) v8 = t.head_index1;
    if (v8 == 0 || v8 > all.size()) return;
    all[v8 - 1].wanted = true;
    for (const std::uint32_t m1 : crew_list(all, v8)) all[m1 - 1].wanted = true;
}

// 0x516A70 case 6 on a man holding his squad's goal-6 copy: (tick % 12) == 0 ->
// vt+0x48 (and 0x51A430: nothing for a goal 6); ((tick + 8) & 0xF) == 0 -> vt+0x58 (0x516A40);
// then 0x405FBA = 0x5DE7D0: his goal's target, a dying one re-found by id (the same man in the
// recode) else none; every (tick + 16) % (32 / speed) == 0 the sight bit: on and vt+0x44 false
// -> off and his squad (+0x88)'s vt+0x5C(him, 5); off and vt+0xBC(16, 0, him) -> on and
// vt+0x5C(him, 2); then 0x405312 = 0x5E0160 runs his goal's children (the look pass's arms).
void World::police_squad_man_pursuit(std::size_t man) {
    auto& all = entities_.all_mutable();
    Entity& m = all[man];
    if (police_t(m) % 12 == 0) police_look_prune(man);
    if (((police_t(m) + 8) & 0xF) == 0) police_latch_flush(man);
    Order* mo = orders_.current_mutable(man);
    if (!mo || mo->kind != OrderKind::KillPerson ||
        (mo->flags & (kOrderSquadCopy | kOrderSquadPursuit)) !=
            (kOrderSquadCopy | kOrderSquadPursuit))
        return;
    const std::uint32_t t1 = mo->target_index1;
    const Entity* x = t1 != 0 && t1 <= all.size() ? &all[t1 - 1] : nullptr;
    if (x && (!x->alive || x->burning)) x = nullptr;
    const int per = std::max(1, 32 / std::max(1, orders_.tick_scale()));
    if ((police_t(m) + 16) % per != 0) return;
    const PoliceSquad* sq = police_squads_.of_member(m);
    const std::size_t head = sq ? sq->head_index1 - 1 : SIZE_MAX;
    if ((mo->flags & kOrderSquadSight) != 0) {
        if (!x || !police_look_valid(m, *x)) {
            mo->flags &= ~static_cast<std::uint32_t>(kOrderSquadSight);
            if (head != SIZE_MAX) police_squad_recount(head);
        }
    } else if (x && police_ring_sees(m, *x)) {
        mo->flags |= kOrderSquadSight;
        if (head != SIZE_MAX) police_squad_recount(head);
    }
}

// D: a policeman's answer to an Assault (target.vt+0xA8(attacker), 0x4D6060 f.487).
// Constable 0x51B5C0 / agent 0x429A30 (f.12-f.16 each): his +0x88 squad / detail ? its vt+0xA8 :
// 0. The squad's 0x74AB40 (the detail's 0x5874F0 is the same shape): its vt+0xB4 (0x5DE530, the
// gang its Shoot goal targets) -1 -> a new order record, +0x10 = 26 (KillPerson), +0x1C = the
// attacker, +0x14 / +0x18 his id word and position, installed by 0x406B77 = 0x74A4C0 (replaces
// the squad's order block: orders_.clear + assign, as police_look_shoot's kind-3 goal); else its
// vt+0xFC 0x7457B0: 0x404EC6 = 0x516770 on the head, then each +0x98 member's vt+0xFC 0x516770.
// Return 2 either way. No policeman takes goal 13. A class-18 / class-20 head is the squad /
// detail object itself (police_squad.h). The F.B.I.'s details are records with no street link
// (fbi_pool.h): a street agent (19) has no +0x88 detail and answers 0; a detail head (20)
// answers through its own arm, which has no members to hand the shoot to.
int World::police_answer_assault(std::size_t ti, std::size_t ai) {
    auto& all = entities_.all_mutable();
    if (ti >= all.size() || ai >= all.size()) return 0;
    std::size_t head = ti;
    switch (all[ti].raw_tag) {
        case 17: {
            const std::uint32_t h1 = all[ti].squad_index1;
            if (h1 == 0 || h1 > all.size() || police_squads_.find(h1) == nullptr) return 0;
            head = h1 - 1;
            break;
        }
        case 19:
            return 0;
        case 18:
        case 20:
            break;
        default:
            return 0;
    }
    if (street_look_attack_gang(head, nullptr) == -1) {
        // Lane squads: 0x406B77 = 0x74A4C0 (0x406EF1 = 0x587310 for the detail): the current
        // order is suspended and the Kill handed to the whole squad.
        police_squad_take(head, police_kill_order(ai));
        sim_log("police: squad %zu takes a Kill on assailant %zu (0x74AB40)", head, ai);
        return 2;
    }
    police_squad_shoot(head, ai);
    return 2;
}

// The squad's vt+0xFC 0x7457B0: 0x404EC6 = 0x516770 on the head, then each +0x98 man's vt+0xFC
// (0x516770), list order.
void World::police_squad_shoot(std::size_t head, std::size_t mi) {
    auto& all = entities_.all_mutable();
    police_vt_fc(head, mi);
    if (const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1)) {
        const std::vector<std::uint32_t> men = q->members;   // police_vt_fc never edits the list
        for (const std::uint32_t m1 : men)
            if (m1 != 0 && m1 <= all.size()) police_vt_fc(m1 - 1, mi);
    }
}

// Lane squads (1): a constable's +0x88 is his squad link (Entity::squad_index1 naming a live
// class-18 head on the department's lists); SIZE_MAX for none.
std::size_t World::police_member_squad(std::size_t oi) const {
    const auto& all = entities_.all();
    if (oi >= all.size()) return SIZE_MAX;
    const PoliceSquad* q =
        all[oi].squad_index1 == 0 ? nullptr : police_squads_.find(all[oi].squad_index1);
    if (!q) {
        // CHOICE (named, recode-only): the no-Economics-table fallback beat (police_form_details'
        // `2 + rand(5)` Patrol men per station, a fixture path the app never takes; checks14) is a
        // class-17 man with a Patrol of his own and no +0x88. He stands for a single-man beat
        // squad (0x575F40's heads with n = 0) and challenges as his own squad. Promoting him to a
        // head instead lets the persisting Patrol squads pile up week on week in that path.
        if (all[oi].raw_tag == 17 && all[oi].squad_index1 == 0 && police_look_squad(oi) == oi)
            return oi;
        return SIZE_MAX;
    }
    if (q->head_index1 == 0 || q->head_index1 > all.size()) return SIZE_MAX;
    const Entity& h = all[q->head_index1 - 1];
    if (!h.alive || h.custody) return SIZE_MAX;
    return q->head_index1 - 1;
}

// Fallback Patrol order lookup. A named target identifies the
// head, otherwise a lone beat man stands for himself. The payroll mean
// separately walks the department's actual +0x138 list.
std::size_t World::police_look_squad(std::size_t oi) const {
    const auto& all = entities_.all();
    const OrderQueue* q = orders_.queue(oi);
    const Order* o = q ? q->current() : nullptr;
    if (!o || o->kind != OrderKind::Patrol) return SIZE_MAX;
    if (o->target_index1 != 0) {
        const std::size_t h = o->target_index1 - 1;
        if (h < all.size() && all[h].alive && !all[h].custody) return h;
        return SIZE_MAX;
    }
    return oi;
}

bool World::police_challenge(std::size_t head, std::size_t mi) {
    auto& all = entities_.all_mutable();
    if (head >= all.size() || mi >= all.size()) return false;
    const Entity& h = all[head];
    const Entity& m = all[mi];
    // 0x60ACF0 between the squad and the man: 96 px a cell plus the sub offsets.
    {
        const double ddx = 96.0 * (static_cast<int>(m.fine_col) - static_cast<int>(h.fine_col)) -
                           h.sub_x + m.sub_x;
        const double ddy = 96.0 * (static_cast<int>(m.fine_row) - static_cast<int>(h.fine_row)) -
                           h.sub_y + m.sub_y;
        if (static_cast<int>(std::sqrt(ddx * ddx + ddy * ddy)) > 192) return false;
    }
    // No captive (+0xBC) and no order or one of kind 14: the squad is on its beat.
    const OrderQueue* hq = orders_.queue(head);
    const Order* ho = hq ? hq->current() : nullptr;
    if (ho && ho->kind != OrderKind::Patrol) return false;
    if (h.aboard) return false;   // 0x745E70's vt+0xA4 switch has no case 7
    const bool gang_man = person_26_31(m);
    if (gang_man && !held(m) && gang_code(m) != 15 && police_sighting_ignores(h, m))
        return false;
    // Sound 10 at the squad (0x401F32, the squad's +0x28 bit 0 voice), on the raid's queue.
    if (raid_barks_.size() < 64) raid_barks_.push_back({static_cast<std::uint32_t>(head), 10});
    if (!gang_man || held(m)) return false;
    // Stage 3: 0x7496F0: the squad's old +0x68's 0x521E00 and
    // vt+4, +0x68 := 0; a new 0x68 record (mode 0) as its +0x68 at the man's Pos (0x5214F0),
    // listed on city +0x2A8, the squad's vt+8 (a class-18 squad: itself and its +0x98 men); then
    // the man's vt+0x104.
    std::uint32_t rec = 0;
    {
        const PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(head) + 1);
        rec = challenge_record(head, mi, q ? q->members : std::vector<std::uint32_t>{});
    }
    ++police_look_stats_.challenges;
    // Lane squads r4 (5): a gang command answers by his vt+0x104 0x4616D0
    // (command vtable 0x781428): not held (the gate above) -> +0x84 |= 0x80, +0xA4 := the squad,
    // for a gang man 0x409584 = 0x480E30 ("I've been arrested!") and, for a class 30, nothing
    // more: 1. Case 0x1E: the squad's order phase-cleared and pushed (0x404A5C), a
    // kind-32 record (+0x0C bit 4 clear), vt+0xC8 / vt+0x80, +0xBC := the command; then on him
    // 0x403BF2, his order's kind := 0, 0x407FD1 and Stop(0, 10000) (OrderSystem::command_hold).
    // He is held standing (the raid's representation, held_standing / held_by1): never cuffed or
    // led, so the escort waits at the station (execute_arrest) and the weekly 0x7425E0 banks him
    // on the map only when a police docket crime names him. Reductions (named): 0x403BF2 (not
    // read); the escort is handed to the men as a parked copy (lane squads r10).
    const bool command = is_gang_command(m, static_cast<std::uint32_t>(mi) + 1, &gang_boss_index1_);
    if (command && !fix_original_bugs_) {
        Entity& c = all[mi];
        c.arrested = true;
        c.held_standing = true;
        c.held_by1 = static_cast<std::uint32_t>(head) + 1;
        if (c.gang >= 0) {
            TelegramRawEvent ev;
            ev.kind = TelegramKind::Arrested;   // 0x480E30
            ev.reporter_index1 = static_cast<std::uint32_t>(mi) + 1;
            telegram_feed_.push_raw(ev);
        }
        Order o;
        o.kind = OrderKind::ArrestEscort;
        o.flags = kOrderAutoIssued | kOrderPoliceSquad;
        o.target_id = c.id;
        o.target_index1 = static_cast<std::uint32_t>(mi) + 1;
        orders_.suspend_install(head, o, OrderSystem::SuspendRule::PhaseClear);
        police_mark_pulled(head);
        police_squad_hand(head);   // vt+0xC8 (0x7496F0 case 0x1E)
        movement_.cancel_goto(mi);
        orders_.command_hold(mi, 10000);
        ++police_look_stats_.submits;
        sim_log("police-look: squad %zu holds command %zu of g%d (0x4616D0 / 0x7496F0 case 0x1E)",
                head, mi, c.gang);
        return true;
    }
    // The man's vt+0x104(squad). Class 29: 0x6F8F90 hands it to his +0xBC (the crew head,
    // head_index1), else re-makes him (stage 2) and asks the new
    // class; the squad then reads the class it finds by his id (0x4022FC).
    std::size_t who = mi;
    if (m.raw_tag == 29) {
        const std::uint32_t l1 = m.head_index1;
        if (l1 != 0 && l1 <= all.size() && all[l1 - 1].alive)
            who = l1 - 1;
        else
            reclass_hood_for_submit(mi);
    }
    int agents = 0;   // the squad's live men: the head and the backup men naming him
    const std::uint32_t head1 = static_cast<std::uint32_t>(head) + 1;
    for (std::size_t k = 0; k < all.size(); ++k) {
        if (!all[k].alive || all[k].custody || all[k].detached || !police_look_officer(all[k])) continue;
        if (k == head) { ++agents; continue; }
        const OrderQueue* q = orders_.queue(k);
        const Order* o = q ? q->current() : nullptr;
        // C: a member of the head's squad (+0x88 == head, Entity::squad_index1) counts too.
        if ((o && o->kind == OrderKind::Patrol && o->target_index1 == head1) ||
            all[k].squad_index1 == head1)
            ++agents;
    }
    const bool yes = command || surrenders_to(who, agents, head1, false);
    if (yes) {
        // Goal 32 with the captive (a class 29's +0xBC: `who`). Lane squads: the current order's
        // phase is cleared and 0x404A5C (0x568F20) puts it in front of the queue (case 0x1A
        // and its twins); a new record, +0x10 = 32, +0x0C bit 4 cleared, then
        // vt+0xC8 / vt+0x80 and +0xBC := the captive. Lane squads r10: the men get the parked
        // copy (police_squad_hand_order). The recode's escort holds its crew (raid_hold_crew).
        Order o;
        o.kind = OrderKind::ArrestEscort;
        o.flags = kOrderAutoIssued | kOrderPoliceSquad;   // C4
        o.target_id = all[who].id;
        o.target_index1 = static_cast<std::uint32_t>(who) + 1;
        orders_.suspend_install(head, o, OrderSystem::SuspendRule::PhaseClear);
        police_mark_pulled(head);
        police_squad_hand(head);   // vt+0xC8 / vt+0x80 (0x7496F0, the goal-32 push)
        if (all[who].raw_tag == 28 || all[who].raw_tag == 31) raid_hold_crew(who, head, rec);
        ++police_look_stats_.submits;
        sim_log("police-look: squad %zu takes %zu (challenged %zu, 0x7496F0)", head, who, mi);
        return true;
    }
    if (all[mi].alive && !held(all[mi])) {
        // Goal 26 on the man (v30, the man himself) through 0x406B77 = 0x74A4C0 (lane squads:
        // the current order suspended, the Kill handed to the whole squad).
        police_squad_take(head, police_kill_order(mi));
        ++police_look_stats_.refusals;
        sim_log("police-look: squad %zu hunts %zu (refused, 0x7496F0)", head, mi);
        return true;
    }
    return false;
}

// Stages 3 / 4: the challenge's 0x68 record (0x7496F0, 0x585CB0):
// the owner's old +0x68's 0x521E00 then vt+4, +0x68 := 0; operator new(0x68) + 0x4025A9 (mode 0)
// as its +0x68, onto city +0x2A8 unless listed, 0x4029CD = 0x5214F0 on the man's Pos (the snap's
// draws, the serial), the owner's vt+8 (0x521BE0: a class-18 squad or the detail adds itself and
// its men's list). The man's vt+0x104 then reads it (0x4D9FB0 / 0x49A530 LABEL_102,
// OrderSystem::hold_detail_crew). Returns the record (index + 1).
std::uint32_t World::challenge_record(std::size_t owner, std::size_t man,
                                      const std::vector<std::uint32_t>& members) {
    auto& all = entities_.all_mutable();
    if (owner >= all.size() || man >= all.size()) return 0;
    Entity& o = all[owner];
    const auto owner1 = static_cast<std::uint32_t>(owner) + 1;
    if (o.marker1 != 0) {
        movement_.record_set_done(o.marker1);
        movement_.record_remove(o.marker1, owner1);
        o.marker1 = 0;
    }
    const Entity& m = all[man];
    const std::uint32_t r =
        movement_.record_new(MovementSystem::kRecordOrder, m.fine_col, m.fine_row, m.sub_x,
                             m.sub_y, *rng_);
    o.marker1 = r;
    movement_.record_add(r, owner1);
    for (const std::uint32_t p1 : members)
        if (p1 != 0 && p1 <= all.size() && p1 != owner1) movement_.record_add(r, p1);
    return r;
}

// The per-heavy-tick pass, after the gang look (whose occupant index it reads).
void World::police_look_one(std::size_t i) {
    const DrawScope draw_scope(i, DrawSys::PoliceLook);
    auto& all = entities_.all_mutable();
    Entity& e = all[i];
    // Lane squads (1): a class-18 head is the squad object, whose
    // tick 0x743CE0 runs the constable Update 0x516A70 (thunk 0x404AC0, LABEL_36) whenever
    // its top goal is not a car ride (type 10) or the pursuit (type 6, below): the same sight
    // slots and sweeps (vtable 0x782360 shares vt+0x40 / 0x44 / 0x48 with the constable's
    // 0x77F530),
    // its own vt+0xFC 0x7457B0 (the whole squad shoots) and vt+0x100 0x7496F0 (the
    // challenge itself).
    const bool head =
        e.kind == EntityKind::Person && e.raw_tag == 18 &&
        police_squads_.find(static_cast<std::uint32_t>(i) + 1) != nullptr;
    // A journey can be a child of the pursuit. 0x5DE990,
    // 123-136, 160-195 calls vt+EC on loss, entering engagement or
    // giving up without a destination. 0x74ADC0 / 0x587770 first
    // call 0x5E0780. Choose the first 10, even behind a walk. A
    // boarding child refuses. Otherwise promote it and call its car
    // once. Keep the pursuit underneath until the journey ends.
    if ((head || e.raw_tag == 20) && e.alive && !e.detached && !e.custody) {
        Order* hunt = orders_.current_mutable(i);
        if (hunt && police_own_squad_kill(*hunt) && (hunt->flags & kOrderSquadPursuit)) {
            std::uint32_t car = 0;
            const int phase = driving_.car_goal_sub_state(i, &car);
            if (phase == 0) {
                hunt->flags &= ~static_cast<std::uint32_t>(kOrderSquadWait);
            } else if (!(hunt->flags & kOrderSquadWait)) {
                const auto target = hunt->target_index1;
                const Entity* t = target && target <= all.size() ? &all[target - 1] : nullptr;
                const bool lost = !t || !t->alive || t->falling || t->burning;
                const unsigned sub = squad_goal_sub(hunt->flags);
                const bool engage = !lost && sub != 4 && (hunt->money > 0 ||
                    (t->fine_col == e.fine_col && t->fine_row == e.fine_row &&
                     police_building_cell(e.fine_col, e.fine_row)));
                if (phase != 1 && (lost || engage || (sub == 0 && hunt->dest_col == 0xffff))) {
                    if (engage) hunt->flags = with_squad_goal_sub(hunt->flags, 4);
                    hunt->flags |= kOrderSquadCarOverPursuit;
                    if (car && car <= all.size() && rng_ &&
                        traffic_.arrive_615730(entities_, car - 1, *rng_))
                        ++police_look_stats_.squad_car_stops;
                    return;
                }
            }
        }
    }
    if ((!police_look_officer(e) && !head) || !e.alive || e.custody || e.detached) return;
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    // 0x425A90 -> 0x429690 (@0x4296BC onward):
    // with an order, before ticking, OR every +0x54C turf at this block.
    // For class 19 the +0x90 byte records visits, never payroll (0x428060).
    // This precedes the goal dispatch, including goal 10.
    if (e.raw_tag == 19 && o && !(e.look_tick & 31) && grid_) {
        if (const auto* claims = grid_->block_claims(e.fine_col / 5u, e.fine_row / 5u))
            for (int g = 0; g < kMaxGangs; ++g)
                if ((*claims)[static_cast<std::size_t>(g)])
                    e.payroll_flags = static_cast<std::uint16_t>(e.payroll_flags | payroll_bit(g));
    }
    // 0x516A70, 0x425A90 /1654 and 0x743CE0
    // /438-448: both door waits bypass the ride's +44 tick
    // and latch drain. Boarding starts before aboard is set, and
    // alighting ends after the last ride tick. Keep legacy seated men
    // without a journey on the old ride path below.
    if (e.vehicle_index1) {
        const int state = driving_.car_goal_sub_state(i);
        if (state == 1 || state == 3) return;
    }
    if (e.aboard) {
        // Goal 10 (the car ride). Lane squads r6: its riding sub-state 2 (0x516A70
        // the agent's 0x425A90, read): ++tick, every 32nd vt+0x48
        // (the sweep under it keys on the top goal, the ride itself: none), then on
        // ((tick + 8) & 0xF) == 0 vt+0x58: 0x516A40 / 0x425A60 play the latch to vt+0x5C,
        // which in a car (vt+0xA4) is nothing, and clear it. So a rider's latched code 0 is
        // dropped on the way.
        // Lane squads r9: a class-17 man of a squad then takes the squad car's Pos (L2580-
        // L2590: +0x88's +0xB8, its +4 / +8). The squad itself (the recode's riding squad is
        // the backup squad, its car the head's journey car): 0x743CE0's goal 10, sub-state 2
        //runs 0x404AC0 = 0x516A70, whose case 10 is the same riding arm with the
        // squad's vt+0x58 = 0x745DE0 (its drain: a queued code 0 / 3 / 4 meets the in-car
        // switch, police_squad_message), then with a car 0x404192 = 0x6152B0 (every door
        // shut) and the squad's Pos := the car's. Sub-states 1 and 3 run no 0x516A70.
        std::uint32_t car1 = 0;
        if (!head) {
            ++e.look_tick;
            if ((police_t(e) & 31) == 0) police_look_prune(i);
            if (((police_t(e) + 8) & 0xF) == 0) police_latch_flush(i);
            if (e.raw_tag == 17) {
                // Lane squads r11: a man with his own car goal takes the car's Pos in his own
                // sub-state 2 only; a man seated by the old model (no goal of
                // his own: an older save, or no route to the door) keeps the head's car.
                if (driving_.riding(i)) {
                    if (driving_.car_goal_sub_state(i, &car1) != 2) car1 = 0;
                } else if (const PoliceSquad* sq = police_squads_.of_member(e);
                           sq && sq->head_index1 != 0) {
                    (void)driving_.car_goal_sub_state(sq->head_index1 - 1, &car1);
                }
            }
        } else if (driving_.car_goal_sub_state(i, &car1) == 2) {
            ++e.look_tick;
            if ((police_t(e) & 31) == 0) police_look_prune(i);
            if (((police_t(e) + 8) & 0xF) == 0) police_squad_drain(i);
            if (car1 != 0 && car1 <= all.size()) aux_close_all(all[car1 - 1]);
        } else {
            car1 = 0;
        }
        if (car1 != 0 && car1 <= all.size() && e.alive) {
            const Entity& c = all[car1 - 1];
            e.fine_col = c.fine_col;
            e.fine_row = c.fine_row;
            e.sub_x = c.sub_x;
            e.sub_y = c.sub_y;
        }
        return;
    }
    int dx = 0, dy = 0;
    bool walking = movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0);
    // No goal: the think vt+0x80 alone (LABEL_594), no tick.
    if (!o && !walking) return;
    // Lane squads r8: the squad's own Kill is 0x743CE0 over 0x747B30 and its goals
    // (police_squad_kill_update): the kind tick alone runs no 0x516A70 and no ++tick; the
    // wait (goal 1) and goal 6's children (a walk, else its Stop(1, 0)) go on to the
    // 0x516A70 arms below. A man holding his squad's goal-6 copy runs 0x516A70 case 6 and
    // 0x5DE7D0 (police_squad_man_pursuit), then his goal's children the same way.
    if (head && o && police_own_squad_kill(*o)) {
        if (!police_squad_kill_update(i)) return;
        o = q ? q->current() : nullptr;
        dx = dy = 0;
        walking = movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0);
        if (!o && !walking) return;
    } else if (!head && o && o->kind == OrderKind::KillPerson &&
               (o->flags & (kOrderSquadCopy | kOrderSquadPursuit)) ==
                   (kOrderSquadCopy | kOrderSquadPursuit)) {
        police_squad_man_pursuit(i);
        o = q ? q->current() : nullptr;
        dx = dy = 0;
        walking = movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0);
        if (!o && !walking) return;
    }
    // Lane squads r2: the policeman's own shoot goal (0x516770's kind 3) is case 3 whatever
    // the Kill exec walks: ++tick (+0x44), then every 8th update the retarget.
    if (o && o->kind == OrderKind::KillPerson && (o->flags & kOrderPoliceShoot) != 0) {
        ++e.look_tick;
        if (!o->target_index1 || (police_t(e) & 7) == 0) police_shoot_retarget(i);
        return;
    }
    // Goal 3 (shooting) as the squad's goal-26 Kill stands in for it: the tick runs. Lane
    // squads r8: not the squad's own Kill nor a man's copy of it (their goals are above).
    if (o && (o->kind == OrderKind::Shoot ||
              (o->kind == OrderKind::KillPerson && !movement_.goto_active(i) &&
               (o->flags & kOrderSquadCopy) == 0 && !(head && police_own_squad_kill(*o))))) {
        ++e.look_tick;
        return;
    }
    if (!walking) {   // goal 1: ++tick, every 32nd vt+0x48 then the ring
        ++e.look_tick;
        if ((police_t(e) & 31) == 0) {
            police_look_prune(i);
            police_look_sweep(i, true, 0, 0);
        }
        // 0x516A70 case 1: ((tick + 8) & 0xF) == 0 -> vt+0x58 (the squad's drain).
        if (((police_t(e) + 8) & 0xF) == 0) {
            if (head) police_squad_drain(i);
            else police_latch_flush(i);   // lane squads r5: 0x516A40 (the agent's 0x425A60)
        }
        return;
    }
    // Goal 2 (walk): the cone 16 ticks off the scan; every 64th the pick.
    if (((police_t(e) + 16) & 31) == 0) {
        police_look_prune(i);
        police_look_sweep(i, false, dx, dy);
    }
    // 0x516A70 case 2: (tick & 0xF) == 0 -> vt+0x58, before the pick.
    if ((police_t(e) & 0xF) == 0) {
        if (head) police_squad_drain(i);
        else police_latch_flush(i);   // lane squads r5: 0x516A40 (the agent's 0x425A60)
    }
    if ((police_t(e) & 63) == 0) {
        const std::uint32_t p1 = police_look_pick(i);
        if (p1 != 0) {
            ++police_look_stats_.picks;
            const std::size_t mi = p1 - 1;
            const Entity& m = all[mi];
            const int cls = person_class(m, p1, &gang_boss_index1_);
            const bool gang_cls = cls == 29 || cls == 28 || cls == 31 || cls == 27 || cls == 26;
            if (e.raw_tag == 19) {
                if (gang_cls && m.arrest_on_sight) police_look_shoot(i, mi);   // 0x425790
            } else if (head) {
                if (gang_cls && m.arrest_on_sight) {
                    police_squad_shoot(i, mi);   // vt+0xFC 0x7457B0
                    ++police_look_stats_.shoots;
                } else {
                    (void)police_challenge(i, mi);   // vt+0x100 0x7496F0
                }
            } else if (gang_cls && m.arrest_on_sight) {
                police_look_shoot(i, mi);   // vt+0xFC 0x516770
            } else {
                // vt+0x100 0x51AFF0: his +0x88 squad (this[34]), and his own order none or
                // one of kind 14.
                const std::size_t sq = police_member_squad(i);
                if (sq != SIZE_MAX && (!o || o->kind == OrderKind::Patrol)) {
                    // The squad's vt+0x60 0x745E30(man, 7): not the squad itself, not
                    // while it is dying; delivered at the head's next 16th tick
                    // (2: it was challenged on the same tick).
                    ++police_look_stats_.forwards;
                    if (PoliceSquad* sqo =
                            police_squads_.find(static_cast<std::uint32_t>(sq) + 1)) {
                        if (sq != mi && all[sq].alive)
                            sqo->inbox.push_back({static_cast<std::uint32_t>(mi) + 1, 7});
                    } else {
                        // The fallback beat man (police_member_squad's CHOICE) has no
                        // squad object to queue on: 0x745E70 case 7 at once.
                        police_squad_message(sq, static_cast<std::uint32_t>(mi) + 1, 7);
                    }
                }
            }
        }
    }
    ++e.look_tick;

}

// vt+0x58 0x745DE0: while the squad is not dying, pop each {man, code} node in order and run
// vt+0x5C 0x745E70 on it (a node appended meanwhile is drained in the same loop).
void World::police_squad_drain(std::size_t head) {
    auto& all = entities_.all_mutable();
    const std::uint32_t h1 = static_cast<std::uint32_t>(head) + 1;
    for (int guard = 0; guard < 256; ++guard) {
        if (head >= all.size() || !all[head].alive) return;
        PoliceSquad* q = police_squads_.find(h1);
        if (!q || q->inbox.empty()) return;
        const PoliceSquad::Msg msg = q->inbox.front();
        q->inbox.erase(q->inbox.begin());
        police_squad_message(head, msg.man_index1, msg.code);
    }
}

// vt+0x5C 0x745E70 for the codes the recode makes.: dying, or the man the squad itself
// (codes 2 / 5 aside) -> nothing. vt+0xA4 0x5DDD60 true (in a car) -> the first switch, which has
// no case 7. Else, the squad not in phase 2 of an escort (+0x10 32, L504), case 7: no
// captive (+0xBC; the recode's captive is its escort's) and the man not held (+0x84 & 0x80) ->
// vt+0x100 0x7496F0.
void World::police_squad_message(std::size_t head, std::uint32_t man1, std::uint8_t code) {
    auto& all = entities_.all_mutable();
    if (man1 == 0 || man1 > all.size() || head >= all.size()) return;
    const std::size_t mi = man1 - 1;
    if (mi == head || !all[head].alive) return;
    const OrderQueue* sqq = orders_.queue(head);
    const Order* so = sqq ? sqq->current() : nullptr;
    // Lane squads r9: the in-car switch. vt+0xA4 = 0x5DDD60 (vtable 0x782360): the
    // top goal 10 (or a 6 over a 10) not in sub-state 3, i.e. the squad's boarding door wait (1)
    // or its ride (2); the recode's car goal is the head's journey (DrivingSystem: Board / Drive;
    // its walk leg is a type-2 walk on top, so not in the car). Codes 0 / 3 / 4, unless the
    // order is an escort (+0x10 32) in phase 2 or 3 (+0x0C & 0x7C00 = 0x800 / 0xC00): the car
    // +0xB8's vt+0x40 = 0x615730 (TrafficSystem::arrive_615730), which turns the car to the
    // kerb; it parks and calls its riders (code 6), and they alight (0x743CE0 sub-state 3). Code
    // 6 (case 6) is that call, the DrivingSystem's; every other code: nothing (no default arm).
    std::uint32_t car1 = 0;
    const int ss = driving_.car_goal_sub_state(head, &car1);
    if (ss == 1 || ss == 2) {
        if (code != 0 && code != 3 && code != 4) return;
        if (so && so->kind == OrderKind::ArrestEscort && (so->phase() == 2 || so->phase() == 3))
            return;
        if (car1 != 0 && car1 <= all.size() && traffic_.arrive_615730(entities_, car1 - 1, *rng_)) {
            ++police_look_stats_.squad_car_stops;
            sim_log("police-look: squad %zu in car %u hears code %u from %zu: the car pulls in "
                    "(0x745E70 L113, vt+0x40 0x615730)",
                    head, car1 - 1u, static_cast<unsigned>(code), mi);
        }
        return;
    }
    // 0x5DDD60 excludes sub-state 3 even before the rider steps
    // out. 0x745E70 L115,509-531 then uses the street switch. A rider
    // without a represented car goal cannot be identified as alighting.
    if (all[head].aboard && ss != 3) return;
    // Lane squads r5 (3): 0x745E70's street switch, skipped
    // in phase 2 of an escort (L501). Codes 0 / 3 / 4: a police sender -> the squad's vt+0xFC
    // 0x7457B0 on its pick 0x402A63(0); anyone else -> a kind-26 Kill on him by 0x406B77 =
    // 0x74A4C0 unless the squad's order is one already. Code 0xA: the default arm 0x401B95, the
    // constable's 0x516450 on the squad object.
    if (code == 0 || code == 3 || code == 4 || code == 0xA) {
        if (so && so->kind == OrderKind::ArrestEscort && so->phase() == 2) return;
        if (code == 0xA) {
            police_receive(head, man1, code);
            return;
        }
        const Entity& snd = all[mi];
        if (snd.kind == EntityKind::Person && snd.raw_tag >= 17 && snd.raw_tag <= 20) {
            const std::uint32_t p1 = police_look_pick(head);
            if (p1 != 0) {
                police_squad_shoot(head, p1 - 1);
                ++police_look_stats_.heard_acted;
            }
        } else if (!so || so->kind != OrderKind::KillPerson) {
            police_squad_take(head, police_kill_order(mi));
            ++police_look_stats_.heard_acted;
            sim_log("police-look: squad %zu takes a Kill on %zu (heard code %u, 0x745E70)", head,
                    mi, static_cast<unsigned>(code));
        }
        return;
    }
    if (code != 7) return;
    if (so && so->kind == OrderKind::ArrestEscort) return;
    if (held(all[mi])) return;
    (void)police_challenge(head, mi);
}

// Lane squads r5 (3): vt+0x88 0x5DD630(r, mask, code, now) runs vt+0x8C
// 0x5DD420 over the (2r + 1)^2 square around the sender, x outer, y inner (@0x5DD655-@0x5DD69A).
// Lane squads r6: the whole of 0x5DD420's delivery, for the police receivers:
//  - a street cell (GetType 0) with mask 2: every person of class >= 0x10 on its chain but the
//    sender, and for a car (class 12 / 13) on the chain each of its +0x28 passengers of class
//    > 0x10; the recode's rider is `aboard` and indexed at his car's cell;
//  - a building cell (GetType 1..11) with mask 1: every person of class >= 0x10 on its chain,
//    the sender included (each receiver drops a message from himself), then the
//    cell's vt+0xA8 occupier;
//  - vt+0x5C (now) or vt+0x60 (the constable's / agent's 0x5A40C0 latch, the squad's 0x745E30
//    queue). 0x5A40C0 and 0x745E30 have no car test: a rider is latched / queued and plays it
//    once out of the car (his goal-1 / 2 flush); vt+0x5C in a car (vt+0xA4) is nothing for the
//    constable 0x516450 and the agent 0x4255A0.
// The chain order is the occupant index's (newest placement first, EntityStore::chain_sort).
// 0x745E70,509-531 uses the head's car goal in police_squad_message.
// The F.B.I. detail (class 20, 0x583400) still has no street entity (fbi_pool.h).
void World::police_broadcast(std::size_t sender, int r, unsigned mask, std::uint8_t code,
                             bool now, bool scan) {
    if (!grid_ || (mask & 3u) == 0 || r < 0) return;
    auto& all = entities_.all_mutable();
    if (sender >= all.size()) return;
    const std::uint32_t s1 = static_cast<std::uint32_t>(sender) + 1;
    const int sc = all[sender].fine_col, sr = all[sender].fine_row;
    const int side = 2 * r + 1;
    // The chain walk (street_look_index's filter): people of class >= 0x10 not in custody, a
    // rider at his car's cell. The look pass's latched broadcasts (the shoot loops, vt+0x60)
    // read the occupant index it built this heavy tick (nobody moves between); an immediate one
    // (vt+0x5C: the order executors' crime broadcasts, mid-tick) reads the store, in the same
    // order, without rebuilding the shared index (look_police_watch_at reads it mid-tick).
    const bool from_store = now || scan;
    std::vector<std::size_t> order;
    std::vector<int> rank_of(all.size(), -1);
    if (!from_store) {
        const std::size_t w = grid_->width() * 5u;
        for (int dx = -r; dx <= r; ++dx)
            for (int dy = -r; dy <= r; ++dy) {
                const int col = sc + dx, row = sr + dy;
                if (col < 0 || row < 0 || static_cast<std::size_t>(col) >= w) continue;
                const std::size_t key =
                    static_cast<std::size_t>(row) * w + static_cast<std::size_t>(col);
                if (key >= look_cell_head_.size()) continue;
                for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0; k1 = look_cell_next_[k1 - 1])
                    if (k1 - 1 < all.size()) {
                        rank_of[k1 - 1] = (dx + r) * side + (dy + r);
                        order.push_back(k1 - 1);
                    }
            }
    }
    for (std::size_t i = 0; from_store && i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag < 0x10 || e.custody) continue;
        int col = e.fine_col, row = e.fine_row;
        if (e.aboard) {
            if (e.vehicle_index1 == 0 || e.vehicle_index1 > all.size()) continue;
            col = all[e.vehicle_index1 - 1].fine_col;
            row = all[e.vehicle_index1 - 1].fine_row;
        }
        const int dx = col - sc, dy = row - sr;
        if (dx < -r || dx > r || dy < -r || dy > r) continue;
        rank_of[i] = (dx + r) * side + (dy + r);
        order.push_back(i);
    }
    if (order.empty()) return;
    if (from_store) {
        entities_.chain_sort(order);
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t a, std::size_t b) { return rank_of[a] < rank_of[b]; });
    }
    std::vector<std::size_t> hear;
    for (const std::size_t k : order) {
        const int rk = rank_of[k];
        const int col = sc + rk / side - r, row = sr + rk % side - r;
        if (col < 0 || row < 0) continue;
        const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!c) continue;
        const Entity& o = all[k];
        if (c->type == 0) {
            if ((mask & 2u) == 0 || k == sender) continue;
            if (o.aboard) {   // a car's passenger: the car class 12 / 13, he > 0x10
                const Entity& v = all[o.vehicle_index1 - 1];
                if ((v.raw_tag != 12 && v.raw_tag != 13) || o.raw_tag <= 0x10) continue;
            }
        } else if (c->type >= 1 && c->type <= 11) {
            if ((mask & 1u) == 0 || o.aboard) continue;   // a car is no person (< 0x10) here
        } else {
            continue;
        }
        hear.push_back(k);
    }
    for (const std::size_t k : hear) {
        Entity& o = all[k];
        if (!o.alive) continue;   // 0x5A40C0 / 0x745E30 / vt+0x5C: not dying
        const bool sq = o.raw_tag == 18 &&
                        police_squads_.find(static_cast<std::uint32_t>(k) + 1) != nullptr;
        // Carry r9: every other person class (civilians, officials, the command,
        // ...) is a receiver too (0x5DD420: class >= 0x10): vt+0x5C at once (the base 0x5D6B70) or
        // vt+0x60 = 0x5A40C0 (the slot, played by 0x5D2740 L505). The F.B.I. senior / a sergeant
        // outside a squad (18, 20) and class 23 have no arm here.
        bool gang_receiver = false;
        bool base_receiver = false;
        if (!sq && o.raw_tag != 17 && o.raw_tag != 19) {
            const int rc = person_class(o, static_cast<std::uint32_t>(k) + 1, &gang_boss_index1_);
            gang_receiver = rc == 28 || rc == 29 || rc == 31;
            base_receiver = !gang_receiver && rc != 18 && rc != 20 && rc != 23;
            if (!gang_receiver && !base_receiver) continue;
        }
        if (k == sender) continue;   // 0x5A40C0 / 0x745E30 / 0x516450 / 0x4255A0: a2 == this
        if (gang_receiver || base_receiver) {
            if (now) {
                // 0x4C9A60,401-406 handles gang 15 itself.
                if (o.alive && !o.burning) person_message(k, sender, code);
            } else {
                person_mail_post(k, sender, code);
            }
            continue;
        }
        ++police_look_stats_.heard;
        if (now) {
            if (sq) police_squad_message(k, s1, code);
            else police_receive(k, s1, code);
        } else if (sq) {
            if (PoliceSquad* q = police_squads_.find(static_cast<std::uint32_t>(k) + 1))
                q->inbox.push_back({s1, code});   // 0x745E30
        } else {
            if (police_latch_.size() < all.size()) police_latch_.resize(all.size());
            police_latch_[k] = {s1, code};   // 0x5A40C0: the last writer wins
        }
    }
}

// The shoot loops' broadcast: 0x516A70 case 3 (constable, squad), 0x425A90
// (agent) and the hood's goal runner 0x6F22D0 (classes 28 / 29 / 31) in the shoot
// goal's firing sub-state (goal type 3, +0xC == 3), on the update whose +0x44 tick is a
// multiple of 16: vt+0x88(10, 3, 0, 0). Lane squads r6: the recode's shoot goal is
// OrderSystem::shoot_goal, run by the Kill (kind 0x1A) and the Shoot order (kind 3, the
// reactive kill goal ports as 0x6F22D0's goal 3); its sub-state is the action its
// SetPhase writes (0x6F63F0 / 0x5192D0 / 0x427810: 6 draw, 8 aim, 7 FIRE, 10 put away), so
// firing = action 7 under one of those orders (it was the Kill's whole strike window, draw and
// aim included). The bouts are goal 13: neither 0x6F22D0's goal-13 arm nor any bout routine
// calls vt+0x88 (the corpus's five-argument vt+0x88 callers are the three shoot loops, the four
// crime execs, 0x4C5D70 code 20, 0x4D9FB0 / 0x49A530 codes 24 / 25 and 0x6F22D0's goal-2 code
// 9), so a bout is not firing. The tick is the look pass's per-id byte (police_t).
void World::police_gunfire_broadcasts() {
    const auto& all = entities_.all();
    std::vector<std::size_t> shooters;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.custody || e.aboard || !e.on_map())
            continue;
        const bool police = e.raw_tag >= 17 && e.raw_tag <= 19;
        const bool gang = e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31;
        if (!police && !gang) continue;
        if (gang && is_gang_command(e, static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_))
            continue;
        const OrderQueue* q = orders_.queue(i);
        const Order* o = q ? q->current() : nullptr;
        if (!o || (o->kind != OrderKind::KillPerson && o->kind != OrderKind::Shoot) ||
            e.action != 7)
            continue;
        if ((police_t(e) & 0xF) != 0) continue;
        shooters.push_back(i);
    }
    for (const std::size_t i : shooters) police_broadcast(i, 10, 3, 0, false);
}

// vt+0x58 0x516A40 (the agent's 0x425A60, read in lane squads r6: the same body): not dying and a sender latched -> vt+0x5C(sender,
// code), then +0x48 := 0.
void World::police_latch_flush(std::size_t oi) {
    if (oi >= police_latch_.size() || police_latch_[oi].sender1 == 0) return;
    const PoliceLatch l = police_latch_[oi];
    if (entities_.all()[oi].alive) police_receive(oi, l.sender1, l.code);
    police_latch_[oi].sender1 = 0;
}

// vt+0x5C 0x516450 codes 0 / 0xA (the agent's 0x4255A0: its differences below; the class-18
// squad reaches 0x516450 through 0x745E70's default arm). Dying, the sender himself or in a car (vt+0xA4)
// -> nothing. A gang sender whose top goal is the shoot on a gang man, while this officer is on
// the sender gang's payroll (+0x90 bit g) -> nothing. No order, no goal, or a top goal of type
// 1 / 2 / 6 / 7 (the recode: anything but his own shoot goal): a police sender -> vt+0xFC on
// 0x402A63(the sender's shoot target, when he shoots a gang man) else 0x402A63(0); anyone else
// in sight (vt+0x44) -> vt+0xFC on him. The other codes (1 / 4) are not sent here.
void World::police_receive(std::size_t oi, std::uint32_t s1, std::uint8_t code) {
    auto& all = entities_.all_mutable();
    if (oi >= all.size() || s1 == 0 || s1 > all.size() || s1 - 1 == oi) return;
    if (code != 0 && code != 0xA) return;
    Entity& o = all[oi];
    // 0x516450,109-117 / 0x4255A0,62-69. Goal 10
    // blocks 0/A even at the alighting door (not in the 1/2/6/7 set).
    // State 1 already counts before the boarding animation hides him.
    if (!o.alive || o.aboard || driving_.car_goal_sub_state(oi) != 0) return;
    const Entity& snd = all[s1 - 1];
    const OrderQueue* sq = orders_.queue(s1 - 1);
    const Order* so = sq ? sq->current() : nullptr;
    std::uint32_t snd_target = 0;   // the sender's shoot goal's man, a gang person
    if (so && so->kind == OrderKind::KillPerson && so->target_index1 != 0 &&
        so->target_index1 <= all.size() && person_26_31(all[so->target_index1 - 1]))
        snd_target = so->target_index1;
    // Lane squads r6: the agent's vt+0x5C 0x4255A0 (read, not assumed) has no payroll arm
    // (0x516450 has no twin there), calls vt+0x100 0x425790 (the agent's 0x516770) and,
    // for a police sender, always picks 0x403620(0) = 0x428E70(0): no "the
    // sender's own man" arm (0x516450). The rest (dying, himself, vt+0xA4, the goal
    // types 1 / 2 / 6 / 7, vt+0x44 = 0x427FE0) is the constable's.
    const bool agent = o.raw_tag == 19;
    if (!agent && person_26_31(snd) && snd_target != 0 && snd.gang >= 0 && snd.gang < kMaxGangs &&
        on_payroll_of(o, snd.gang))
        return;
    const OrderQueue* q = orders_.queue(oi);
    const Order* cur = q ? q->current() : nullptr;
    if (cur && cur->kind == OrderKind::KillPerson && (cur->flags & kOrderPoliceShoot) != 0)
        return;   // his own shoot goal (type 3): the switch's default
    const bool head = o.raw_tag == 18;
    const auto fc = [&](std::uint32_t t1) {
        if (t1 == 0 || t1 > all.size()) return;
        if (head) police_squad_shoot(oi, t1 - 1);   // the squad's vt+0xFC 0x7457B0
        else police_vt_fc(oi, t1 - 1);
        ++police_look_stats_.heard_acted;
        sim_log("police-look: tag-%u %zu heard code %u from %u and shoots %u (0x516450)",
                o.raw_tag, oi, static_cast<unsigned>(code), s1, t1);
    };
    const bool snd_police = snd.raw_tag >= 17 && snd.raw_tag <= 20;
    if (snd_police) {
        fc(!agent && cur && snd_target != 0 ? police_look_pick(oi, snd_target)
                                            : police_look_pick(oi));
    } else if (police_look_valid(o, snd)) {
        fc(s1);
    }
}

// The police victims' vt+0x5C for a gunshot (code 4; the squad's 0 / 3 and the shared
// default arm are police_squad_message / police_receive).
//  - constable 0x516450: dying, the sender himself or in a car (vt+0xA4) ->
//    nothing; a police sender -> vt+0xFC on his pick 0x402A63(0) = 0x51A8E0(0); anyone else in sight
//    (vt+0x44 = 0x5199B0) -> vt+0xFC = 0x516770 on him (it refuses a man already shooting); then
//    his squad (+0x88) vt+0x5C(sender, 3).
//  - squad head 0x745E70: codes 0 / 3 / 4 are police_squad_message's (a police sender -> the pick, else a
//    Kill order unless his order is one).
//  - F.B.I. agent 0x4255A0: in a car -> nothing; code 4 only forwards to his
//    detail (+0x88) vt+0x5C(sender, 3); the recode's details are records with no street place
//    (fbi_pool.h), so there is nothing to forward to. Senior 0x583400 the same record.
void World::police_person_message(std::size_t vi, std::size_t si, std::uint8_t code) {
    auto& all = entities_.all_mutable();
    if (vi >= all.size() || si >= all.size() || vi == si) return;
    const Entity& v = all[vi];
    if (!v.alive || v.burning) return;
    street_look_index_fresh();
    const std::uint32_t s1 = static_cast<std::uint32_t>(si) + 1;
    if (v.raw_tag == 18) {
        police_squad_message(vi, s1, code);
        return;
    }
    if (v.raw_tag != 17 || code != 4) return;
    // 0x516450,159-175: code 4 only checks vt+A4. The door
    // wait at the end of a ride passes it (0x5DDD60).
    const int car_state = driving_.car_goal_sub_state(vi);
    if (car_state == 1 || car_state == 2 || (v.aboard && car_state != 3)) return;
    const Entity& snd = all[si];
    const auto fc = [&](std::uint32_t t1) {
        if (t1 == 0 || t1 > all.size()) return;
        police_vt_fc(vi, t1 - 1);
        ++police_look_stats_.heard_acted;
        sim_log("police-look: tag-%u %zu shot at by %u and shoots %u (0x516450 case 4)",
                v.raw_tag, vi, s1, t1);
    };
    if (snd.kind == EntityKind::Person && snd.raw_tag >= 17 && snd.raw_tag <= 20)
        fc(police_look_pick(vi));
    else if (police_look_valid(v, snd))
        fc(s1);
    const std::size_t head = police_member_squad(vi);
    if (head != SIZE_MAX && head != vi && head != si) police_squad_message(head, s1, 3);
}

void World::debug_police_broadcast(std::size_t sender, int r, unsigned mask, std::uint8_t code,
                                   bool now) {
    street_look_index();
    police_broadcast(sender, r, mask, code, now);
}

std::uint32_t World::debug_police_look_pick(std::size_t i, std::uint32_t about1) {
    street_look_index();
    return police_look_pick(i, about1);
}

bool World::debug_police_challenge(std::size_t i, std::size_t man) {
    std::size_t sq = police_member_squad(i);
    if (sq == SIZE_MAX) sq = police_look_squad(i);
    return police_challenge(sq == SIZE_MAX ? i : sq, man);
}

}  // namespace goc::core
