// (JT1) - the street policeman's sight memory, his scan and
// the police squad's challenge. Retail anchors, all read for this port:
//   0x516A70  constable Update (class 17, vtable 0x77F530): goal 1 (stand) ++tick, every
//             32nd vt+0x48 then the goal's sweep; goal 2 (walk) ((tick + 16) & 31) == 0 vt+0x48
//             then the sweep, (tick & 63) == 0 the pick 0x402A63(0) and its arms (@0x516C7F-
//             @0x516CE9); goal 3 the shoot (case 3, its retarget not ported here)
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
// Reductions (each named at its site): the squad is the recode's Patrol order (a beat man
// heads his own squad, a backup man's squad is the head his order names; the 0xCC head is a
// plain constable); the squad's queue is delivered on the same tick; the latched
// +0x48 subject has no producer (the area broadcasts' codes 0 / 0xA, S22, are not ported)
// and the 16-tick deliver is not run; the goal-3 retarget (case 3) is not ported; the 0x68
// group record of the challenge (this[26] on city+0x2A8) is not modelled; the command
// (class 30) is not challenged (its 0x4616D0 answer and case 0x1E's goal deletes are the
// raid's, raid_hold_command); the slot drop's vt+0x94 witness decrement has no recode
// counter (as the gang look); "dying" (+0x24 & 0x38000000) reads Entity::alive.
#include "core/sim/world.h"

#include <cmath>
#include <cstdlib>

#include "core/combat/combat.h"
#include "core/entity/person_class.h"
#include "core/police/payroll.h"
#include "core/sim/look_geometry.h"
#include "core/sim/sim_log.h"

namespace goc::core {

namespace {

// The +0x44 tick byte's per-id phase (retail rolls it at init and saves it): the same pure
// byte the gang look uses (street_look.cpp street_look_phase).
std::uint8_t police_look_phase(std::uint32_t id) {
    return static_cast<std::uint8_t>((id * 2654435761u) >> 24);
}

std::uint8_t police_t(const Entity& e) {
    return static_cast<std::uint8_t>(e.look_tick + police_look_phase(e.id));
}

int gang_code(const Entity& e) { return e.gang >= 0 && e.gang <= 3 ? e.gang : 15; }

bool person_26_31(const Entity& e) {   // 0x401BCC = 0x712D30
    return e.kind == EntityKind::Person && e.raw_tag >= 26 && e.raw_tag <= 31;
}

bool held(const Entity& e) { return e.arrested || e.custody; }   // +0x84 & 0x80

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
    while ((o.threat_count & 3u) > v3) {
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
        for (unsigned k = 0; k < (o.threat_count & 3u); ++k)
            if (o.threat[k] == m1) return true;
        return false;
    };
    const auto los = [&] {
        return !grid_ || los_clear(*grid_, o.fine_col, o.fine_row, o.sub_x, o.sub_y,
                                   m.fine_col, m.fine_row, m.sub_x, m.sub_y);
    };
    const auto slot = [&] {
        o.threat[o.threat_count & 3u] = m1;
        o.threat_count = static_cast<std::uint8_t>((o.threat_count + 1) & 3u);
        ++police_look_stats_.remembered;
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
    if (g <= 3 && on_payroll_of(o, g)) return;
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

// 0x51A8E0(0) / 0x428E70(0): vt+0x48, the goal's sweep, then the nearest slot. The latched
// +0x48 subject has no producer in the recode (reduction, the file head).
std::uint32_t World::police_look_pick(std::size_t oi) {
    auto& all = entities_.all_mutable();
    if (oi >= all.size()) return 0;
    police_look_prune(oi);
    int dx = 0, dy = 0;
    const bool walking = movement_.walk_dir(oi, dx, dy) && (dx != 0 || dy != 0);
    police_look_sweep(oi, !walking, dx, dy);   // goal 2 the cone, 1 / 3 / 7 the ring
    const Entity& o = all[oi];
    std::uint32_t best = 0;
    int best_d = 10;
    for (unsigned k = 0; k < (o.threat_count & 3u); ++k) {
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
    auto& all = entities_.all_mutable();
    if (street_look_attack_gang(oi, nullptr) != -1) return;
    orders_.clear(oi);
    Order k;
    k.kind = OrderKind::KillPerson;
    k.flags = kOrderAutoIssued;
    k.target_id = all[mi].id;
    k.target_index1 = static_cast<std::uint32_t>(mi) + 1;
    k.dest_col = all[mi].fine_col;
    k.dest_row = all[mi].fine_row;
    orders_.assign(oi, k);
    police_mark_pulled(oi);
    ++police_look_stats_.shoots;
    sim_log("police-look: tag-%u %zu shoots arrest-on-sight %zu (0x516770)", all[oi].raw_tag,
            oi, mi);
}

// The constable's +0x88 as the recode keeps it (reduction): the Patrol order (kind 14). A
// beat man heads his own squad; a backup squad's man is in the squad of the head his order
// names. Any other order or none: no squad.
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
    if (is_gang_command(m, static_cast<std::uint32_t>(mi) + 1, &gang_boss_index1_))
        return false;   // reduction (the file head): the command is the raid's
    const bool gang_man = person_26_31(m);
    if (gang_man && !held(m) && gang_code(m) != 15 && police_sighting_ignores(h, m))
        return false;
    // Sound 10 at the squad (0x401F32, the squad's +0x28 bit 0 voice), on the raid's queue.
    if (raid_barks_.size() < 64) raid_barks_.push_back({static_cast<std::uint32_t>(head), 10});
    if (!gang_man || held(m)) return false;
    ++police_look_stats_.challenges;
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
        if (!all[k].alive || all[k].custody || !police_look_officer(all[k])) continue;
        if (k == head) { ++agents; continue; }
        const OrderQueue* q = orders_.queue(k);
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::Patrol && o->target_index1 == head1) ++agents;
    }
    const bool yes = surrenders_to(who, agents, head1, false);
    if (yes) {
        // Goal 32 with the captive (a class 29's +0xBC: `who`).
        orders_.clear(head);
        Order o;
        o.kind = OrderKind::ArrestEscort;
        o.flags = kOrderAutoIssued;
        o.target_id = all[who].id;
        o.target_index1 = static_cast<std::uint32_t>(who) + 1;
        orders_.assign(head, o);
        police_mark_pulled(head);
        if (all[who].raw_tag == 28 || all[who].raw_tag == 31) raid_hold_crew(who, head);
        ++police_look_stats_.submits;
        sim_log("police-look: squad %zu takes %zu (challenged %zu, 0x7496F0)", head, who, mi);
        return true;
    }
    if (all[mi].alive && !held(all[mi])) {
        // Goal 26 on the man (v30, the man himself), the squad's current goal.
        orders_.clear(head);
        Order k;
        k.kind = OrderKind::KillPerson;
        k.flags = kOrderAutoIssued;
        k.target_id = all[mi].id;
        k.target_index1 = static_cast<std::uint32_t>(mi) + 1;
        k.dest_col = all[mi].fine_col;
        k.dest_row = all[mi].fine_row;
        orders_.assign(head, k);
        police_mark_pulled(head);
        ++police_look_stats_.refusals;
        sim_log("police-look: squad %zu hunts %zu (refused, 0x7496F0)", head, mi);
        return true;
    }
    return false;
}

// The per-heavy-tick pass, after the gang look (whose occupant index it reads).
void World::run_police_looks() {
    if (!grid_) return;
    auto& all = entities_.all_mutable();
    // The occupant index is run_street_looks' of this same heavy tick (nobody moves between).
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (!police_look_officer(e) || !e.alive || e.custody) continue;
        if (e.aboard) continue;   // goal 10
        const OrderQueue* q = orders_.queue(i);
        const Order* o = q ? q->current() : nullptr;
        int dx = 0, dy = 0;
        const bool walking = movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0);
        // No goal: the think vt+0x80 alone (LABEL_594), no tick.
        if (!o && !walking) continue;
        // Goal 3 (shooting): case 3's retarget is not ported; the tick runs.
        if (o && (o->kind == OrderKind::Shoot ||
                  (o->kind == OrderKind::KillPerson && !movement_.goto_active(i)))) {
            ++e.look_tick;
            continue;
        }
        if (!walking) {   // goal 1: ++tick, every 32nd vt+0x48 then the ring
            ++e.look_tick;
            if ((police_t(e) & 31) == 0) {
                police_look_prune(i);
                police_look_sweep(i, true, 0, 0);
            }
            continue;
        }
        // Goal 2 (walk): the cone 16 ticks off the scan; every 64th the pick.
        if (((police_t(e) + 16) & 31) == 0) {
            police_look_prune(i);
            police_look_sweep(i, false, dx, dy);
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
                } else if (gang_cls && m.arrest_on_sight) {
                    police_look_shoot(i, mi);   // vt+0xFC 0x516770
                } else {
                    // vt+0x100 0x51AFF0: a squad, and no order or one of kind 14.
                    const std::size_t sq = police_look_squad(i);
                    if (sq != SIZE_MAX && (!o || o->kind == OrderKind::Patrol)) {
                        ++police_look_stats_.forwards;
                        const OrderQueue* sqq = orders_.queue(sq);
                        const Order* so = sqq ? sqq->current() : nullptr;
                        // 0x745E70 case 7: no captive (+0xBC) and the man not held.
                        if (!(so && so->kind == OrderKind::ArrestEscort) && !held(m))
                            (void)police_challenge(sq, mi);
                    }
                }
            }
        }
        ++e.look_tick;
    }
}

std::uint32_t World::debug_police_look_pick(std::size_t i) {
    street_look_index();
    return police_look_pick(i);
}

bool World::debug_police_challenge(std::size_t i, std::size_t man) {
    const std::size_t sq = police_look_squad(i);
    return police_challenge(sq == SIZE_MAX ? i : sq, man);
}

}  // namespace goc::core
