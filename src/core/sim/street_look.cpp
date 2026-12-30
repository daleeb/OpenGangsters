// The gang-member street look. Retail anchors, all read for this port:
//   0x6F66E0  StreetLook(cand)       — the per-candidate body (thunk 0x405A88)
//   0x6F69A0  CellVisit(x, y)        — road cells only; the chain occupants of
//                                      kind >= 0x10 and tag-12/13 passengers
//   0x6F6B10  RingScan               — own cell + square rings radius 1..9
//   0x6F6BE0  LookAhead(dx, dy)      — the walk-direction ray family
//   0x6F6E20  LookNow                — goal switch: 2 → LookAhead, 1/3/6/7 or
//                                      no goal → RingScan, else nothing
//   0x5A3F10  vt+0x48 prune          — drop dead / invalid threat slots
//   0x6F6AC0  vt+0x40 isWitnessOf    — gang classes (28/29/31)
//   0x6F6660 / 0x5A4000 vt+0x44      — the slot validity tests
//   0x5DE530 / 0x4E0A20 vt+0xB4      — "the gang I am attacking" (goal 3)
//   0x6F76B0  AcquireTarget(0)       — prune + look + filter + nearest
//   0x6F22D0  hood tick              — the goal-1 / goal-2 / goal-6 cadences
//   0x6F84B0 → 0x4C9A60 case 21      — "one of my men died" (the boss looks)
// Reductions (each named at its site): the goal is read off the recode's
// order/movement state; the look's rolls are draws on the shared stream (3.I; the
// order-end tell 0x4C9A60 case 20 since round 11); the witness counters
// gang+0x520/+0x524 (vt+0x94/+0x98's 0x462620/0x462720 tails) are kept on the
// slot store, the prune and the hood / head death (no game decision
// reads them); the event book type-2 record (0x4386E0) is booked for the human
// gang's looker (unbounded 3.T). Ports the event-0/21 consumers (0x4CA5E0
// consider-attack, 0x4CA710 the interaction dispatch, the 0x4C8520 engage
// builder, the 0x4CB790 flee) — see the block below.
#include "core/sim/world.h"

#include <algorithm>

#include "core/combat/combat.h"
#include "core/entity/person_arms.h"    // roster_staff
#include "core/entity/person_class.h"
#include "core/police/payroll.h"
#include "core/sim/look_geometry.h"
#include "core/sim/sim_log.h"

namespace goc::core {

namespace {

// The +0x44 tick byte: retail rolls it at Mobile_init2 (rand(0x1B9), person_init.h) or reads it from
// the scenario's M base, steps it in 0x5D2740 L505 and saves it (0x5A3440); the recode reads the
// byte itself (carry r10, 3.B: the per-id phase hash is gone).
std::uint8_t look_t(const Entity& e) { return e.look_tick; }

// The class byte of entity i (person_class): the gang's command
// object reads 30 (the recode's raw_tag-31 boss), a raw-28 lieutenant record 31.
int cls_at(const std::vector<Entity>& all, std::size_t i, const GangCommands& commands) {
    return person_class(all[i], static_cast<std::uint32_t>(i) + 1, &commands);
}

// Classes 28 / 29 / 31 (the command, 30, is not one).
bool gang_class(const std::vector<Entity>& all, std::size_t i, const GangCommands& commands) {
    return field_class(cls_at(all, i, commands));
}

bool is_person_class(const Entity& e) {   // entity_is_person 0x712D30
    return e.kind == EntityKind::Person && e.raw_tag >= 26 && e.raw_tag <= 31;
}

int gang_code(const Entity& e) {   // +0x84 & 0x1F (15 = none)
    return e.gang >= 0 && e.gang < kMaxGangs ? e.gang : 15;
}

}  // namespace

// vt+0xB4: 0x5DE530 (persons) — in a Shoot goal (type 3) with a target:
// the target's gang when it is a person (26..31), 15 otherwise; no such
// goal → -1. 0x4E0A20 (owners / lieutenants / the boss): their own answer,
// else the first staff member (+0x114 list) whose answer is not -1.
// Reduction: goal 3 = a current Shoot order, or a KillPerson order whose
// approach walk has ended (the recode exec shoots from where it stops).
int World::street_look_attack_gang(std::size_t index,
                                   std::uint32_t* target1) const {
    const auto& all = entities_.all();
    const auto own = [&](std::size_t k, std::uint32_t* t1) -> int {
        // 0x5DE530: the top goal is a Shoot (type 3) with a target (3.A: the shadow, so a
        // fleeing / burning / bout man is not "attacking").
        std::uint32_t tt = 0;
        if (look_goal(k, &tt) != 3 || tt == 0 || tt > all.size()) return -1;
        if (t1) *t1 = tt;
        const Entity& t = all[tt - 1];
        return is_person_class(t) ? gang_code(t) : 15;
    };
    const int r = own(index, target1);
    if (r != -1) return r;
    // The command's vt+0xB4 is 0x5DE530, the person's own answer
    // alone (vtable off_781428); 28 / 31's 0x4E0A20 adds the staff fallback.
    const int cls = cls_at(all, index, gang_boss_index1_);
    if (cls != 28 && cls != 31) return -1;
    if (index < look_staff_.size()) {
        for (auto k = look_staff_[index]; k; k = look_staff_next_[k - 1]) {
            const int s = own(k - 1, nullptr);
            if (s != -1) return s;
        }
        return -1;
    }
    const std::uint32_t me1 = static_cast<std::uint32_t>(index) + 1;
    for (std::size_t k = 0; k < all.size(); ++k) {
        if (all[k].kind != EntityKind::Person || all[k].head_index1 != me1)
            continue;
        const int s = own(k, nullptr);
        if (s != -1) return s;
    }
    return -1;
}

// vt+0x44: hoods 0x6F6660 — alive, |dx| < 10, |dy| < 10 and a clear line;
// tags 28/31 0x4DCC10 — on the returning-home leg (+0x150 bit 0, the
// recode's ReturnToBase order) 0x5A4000 (alive, both deltas <= 3), else
// 0x6F6660.
bool World::street_look_valid(const Entity& looker, const Entity& x) const {
    if (!x.alive) return false;
    const int dx = std::abs(static_cast<int>(x.fine_col) - looker.fine_col);
    const int dy = std::abs(static_cast<int>(x.fine_row) - looker.fine_row);
    // The command's vt+0x44 is 0x5A4000 itself (both deltas <= 3,
    // no line test), not 28 / 31's 0x4DCC10.
    if (is_gang_command(looker, index1_in(looker, entities_.all()), &gang_boss_index1_))
        return dx <= 3 && dy <= 3;
    if (looker.raw_tag == 28 || looker.raw_tag == 31) {
        const auto& all = entities_.all();
        const std::size_t li = static_cast<std::size_t>(&looker - all.data());
        const OrderQueue* q = li < all.size() ? orders_.queue(li) : nullptr;
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::ReturnToBase) return dx <= 3 && dy <= 3;
    }
    if (dx >= 10 || dy >= 10) return false;
    return !grid_ || los_clear(*grid_, looker.fine_col, looker.fine_row,
                               looker.sub_x, looker.sub_y, x.fine_col,
                               x.fine_row, x.sub_x, x.sub_y);
}

// 0x5A3F10 vt+0x48: walk the slots; a null / dead / vt+0x44-failing slot is
// dropped (a dropped non-null slot of class 26..31 takes vt+0x94(gang 0) = 0x462620:
// a person's +0x51 is written only by the mobile base's zeroes and the keeper's record, so the
// decrement is always for gang 0, @0x5A3F4C-@0x5A3F67, and its +0x524 when his +0x98 == 0),
// the following dwords shift down by one (memcpy, the last slot keeps its
// stale copy) and the count drops — and the walk ADVANCES past the
// shifted-in slot (++v4 / ++v3 after the compaction), kept as read.
void World::street_look_prune(std::size_t li) {
    auto& all = entities_.all_mutable();
    Entity& l = all[li];
    unsigned v3 = 0;
    while ((l.threat_count & 3u) > v3) {
        const std::uint32_t s1 = l.threat[v3];
        const bool drop = s1 == 0 || s1 > all.size() ||
                          !street_look_valid(l, all[s1 - 1]);
        if (drop) {
            if (s1 != 0 && s1 <= all.size() && look_witness_class(all[s1 - 1], s1))
                WitnessSystem::on_witness_cleared(all[s1 - 1], 0, gangs_);
            for (unsigned k = v3; k < 3; ++k) l.threat[k] = l.threat[k + 1];
            l.threat_count = static_cast<std::uint8_t>((l.threat_count - 1) & 3u);
        }
        ++v3;
    }
}

// The 0x6F66E0 slot store (LABEL_32): slot[count] = cand; count = (count +
// 1) & 3 (bits 5-6 wrap — no bound check); cand.vt+0x98(looker gang): the
// civ16 cooldown +0x5C[g] = 0xA6 (0x5D24F0). A candidate of class 26..31 is on
// 0x462720's switch, which also counts him for the LOOKER's gang (gang +0x520 / +0x524;
// WitnessSystem::on_witnessed does the cooldown and both counters); another class takes the
// cooldown alone.
void World::street_look_slot(std::size_t li, std::size_t ci) {
    auto& all = entities_.all_mutable();
    Entity& l = all[li];
    l.threat[l.threat_count & 3u] = static_cast<std::uint32_t>(ci) + 1;
    l.threat_count = static_cast<std::uint8_t>((l.threat_count + 1) & 3u);
    const int g = gang_code(l);
    if (look_witness_class(all[ci], static_cast<std::uint32_t>(ci) + 1))
        WitnessSystem::on_witnessed(all[ci], g, gangs_);
    else if (g < kMaxGangs)
        all[ci].seen_cooldown[static_cast<std::size_t>(g)] = 0xA6;
}

// A person of retail class 26..31 (the witness pair 0x462620 / 0x462720 is on every one,
// the command included).
bool World::look_witness_class(const Entity& e, std::uint32_t index1) const {
    if (e.kind != EntityKind::Person) return false;
    const int cls = person_class(e, index1, &gang_boss_index1_);
    return cls >= 26 && cls <= 31;
}

// 3.D: vt+0xB0 (0x4E0A60 for class 28 / 31): his own 0x5DE500 (the top goal is a bout)
// or any man of his +0x114 staff (`head_index1`) whose vt+0xB0 is true.
bool World::look_cc_busy(std::size_t i) const {
    const auto& all = entities_.all();
    if (i >= all.size()) return false;
    if (orders_.in_close_combat(i)) return true;
    const int cls = person_class(all[i], static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_);
    if (cls != 28 && cls != 31) return false;
    const auto i1 = static_cast<std::uint32_t>(i) + 1;
    for (std::size_t k = 0; k < all.size(); ++k)
        if (all[k].kind == EntityKind::Person && all[k].head_index1 == i1 &&
            orders_.in_close_combat(k))
            return true;
    return false;
}

// 0x6F66E0 (06F/006F66E0.txt, whole body; disasm 0x6F66E0-0x6F6997).
void World::street_look_candidate(std::size_t li, std::size_t ci) {
    auto& all = entities_.all_mutable();
    const Entity& l = all[li];
    const Entity& c = all[ci];
    const int lg = gang_code(l);
    if (lg == 15 || !c.alive) return;
    // vt+0x40 isWitnessOf 0x6F6AC0: a cand whose cooldown for my gang still
    // runs is NOT a witness (re-processed); otherwise a slot hit is.
    if (c.seen_cooldown[static_cast<std::size_t>(lg)] == 0)
        for (unsigned k = 0; k < (l.threat_count & 3u); ++k)
            if (l.threat[k] == ci + 1) return;
    if (grid_ && !los_clear(*grid_, l.fine_col, l.fine_row, l.sub_x, l.sub_y,
                            c.fine_col, c.fine_row, c.sub_x, c.sub_y))
        return;   // 0x609200(cand+4, 0) from the looker's position
    std::uint32_t tgt1 = 0;
    const int cg = street_look_attack_gang(ci, &tgt1);
    // A fight not aimed at my gang: Msg_Fight 0x480700 from the looker at
    // the candidate (the 0x6F6743 goal-3 target read — persons only, the
    // tag-28/31 staff fallback carries no target).
    if (cg != 15 && cg != -1 && cg != lg && tgt1 != 0) {
        TelegramRawEvent ev;
        ev.kind = TelegramKind::Fight;
        ev.reporter_index1 = static_cast<std::uint32_t>(li) + 1;
        ev.cell_c = c.fine_col;
        ev.cell_r = c.fine_row;
        telegram_feed_.push_raw(ev);
        ++street_look_stats_.fights;
    }
    if (cg == lg) {   // attacking my gang: always a threat
        street_look_slot(li, ci);
        return;
    }
    // The psycho-mode flag game+0x23EC (the debug page's PSYCHO MODE) slots
    // everyone; it is never set in play and the recode has no such mode.
    // 0x6F66E0 compares 1Ch / 1Dh / 1Fh (@0x6F67D9-@0x6F67E3): the
    // command (class 30) is never spotted as a rival.
    if (!gang_class(all, ci, gang_boss_index1_)) return;
    const int cgang = gang_code(c);
    if (cgang == 15 || cgang == lg) return;
    // Person_IsIdentityKnownToGang 0x461600 on the CANDIDATE (+0x84 bits
    // 8-11): the look only ever spots rivals the gang already knows by
    // face — it reads identity knownness, it does not write it (review
    // the "writer of person knownness" corrected).
    if (!(c.identity_known_mask & (1u << static_cast<unsigned>(lg)))) return;
    // intelligence(+0x80) + rand % 63 (0x712500, call tag 0x186) > the
    // candidate's stealth (+0xB0).
    // Carry r10 (3.I): 0x6F66E0 f.61 draws rand(0x186) % 63 here, after the class, gang and
    // known-face gates (the hash stand-in is gone).
    const std::uint32_t h = rng_->next_u32();
    const int roll = static_cast<int>(l.intelligence) + static_cast<int>(h % 63u);
    if (roll <= static_cast<int>(c.stealth)) return;
    if (c.seen_cooldown[static_cast<std::size_t>(lg)] == 0) {
        // Msg_SeenSomeone 0x481000 into the looker's gang inbox (the recode
        // models the human one: the builder's inbox gate drops the rest).
        TelegramRawEvent ev;
        ev.kind = TelegramKind::SeenRival;
        ev.reporter_index1 = static_cast<std::uint32_t>(li) + 1;
        ev.seen_gang = static_cast<std::int8_t>(cgang);
        ev.seen_index1 = static_cast<std::uint32_t>(ci) + 1;   // the name line is his (0x481000)
        ev.cell_c = c.fine_col;
        ev.cell_r = c.fine_row;
        telegram_feed_.push_raw(ev);
        ++street_look_stats_.tips;
        // OrdersBook_AddType2or21 0x4386E0(looker, cand, 0): for the human
        // gang a type-2 event-book node {looker id, cand cell, cand id}
        // (AI gangs: nothing — the a4 = 0 path frees the block and returns).
        // The Other Gangs report reads it.
        if (lg < static_cast<int>(gangs_.size()) && gangs_[static_cast<std::size_t>(lg)].human)
            orders_.book_seen_rival(static_cast<std::uint32_t>(li) + 1,
                                    static_cast<std::uint32_t>(ci) + 1, c.fine_col, c.fine_row);
        // The bark: employer == the human gang (game+0x210 == looker+0x74)
        // → 0x401F32(pos, rand % 2 + 2, gender +0x28 bit 0) Enemyspotted.
        if (lg < static_cast<int>(gangs_.size()) && gangs_[static_cast<std::size_t>(lg)].human) {
            // 0x6F66E0 f.73-f.76: the Enemyspotted bark abs(rand()) % 2 + 2, a draw taken for the
            // human gang's looker only (carry r10, 3.I); the queue's cap only drops the cue.
            const auto bark = static_cast<std::uint8_t>(2u + (rng_->next_u32() & 0x7FFFFFFFu) % 2u);
            if (street_look_barks_.size() < 64)
                street_look_barks_.push_back({static_cast<std::uint32_t>(li), bark});
        }
        sim_log("look: g%d tag-%u id %u spotted g%d id %u at %u,%u", lg,
                l.raw_tag, l.id, cgang, c.id, c.fine_col, c.fine_row);
    }
    street_look_slot(li, ci);
}

// 0x6F69A0 CellVisit: a road cell (GetType 0) only; every chain occupant
// of kind >= 0x10, and the passengers of the tag-12/13 cars standing there
// (the recode's riders, bound by vehicle_index1). Chain order = retail's, newest
// placement first (street_look_index: EntityStore::chain_sort
// closed the stale "entity order" note).
void World::street_look_visit(std::size_t li, int col, int row) {
    if (!grid_ || col < 0 || row < 0) return;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col),
                              static_cast<std::uint32_t>(row));
    if (!c || c->type != 0) return;
    const std::size_t w = grid_->width() * 5u;
    const std::size_t key = static_cast<std::size_t>(row) * w +
                            static_cast<std::size_t>(col);
    if (key >= look_cell_head_.size()) return;
    for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
         k1 = look_cell_next_[k1 - 1])
        street_look_candidate(li, k1 - 1);
    ++street_look_stats_.looks;
}

// The per-heavy-tick occupant index: persons standing on the map (alive or
// not — the look tests alive itself) plus riders at their car's cell.
void World::street_look_index() {
    if (!grid_) return;
    const auto& all = entities_.all();
    const std::size_t w = grid_->width() * 5u;
    const std::size_t h = grid_->height() * 5u;
    look_cell_head_.assign(w * h, 0);
    look_cell_next_.assign(all.size(), 0);
    // 0x6F69A0 walks one cell at a time (0x61EF40 / 0x61EF60).
    // Sync placements at the same point as chain_sort. Only people sharing
    // a cell need sorting, including riders at their vehicle's position.
    entities_.sync_chains();
    std::vector<std::size_t> shared;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag < 0x10 || e.custody) continue;
        std::uint16_t col = e.fine_col, row = e.fine_row;
        if (e.aboard) {
            if (e.vehicle_index1 == 0 || e.vehicle_index1 > all.size()) continue;
            const Entity& v = all[e.vehicle_index1 - 1];
            col = v.fine_col;
            row = v.fine_row;
        }
        if (col >= w || row >= h) continue;
        const std::size_t key = static_cast<std::size_t>(row) * w + col;
        const auto head = look_cell_head_[key];
        if (head && !look_cell_next_[head - 1]) shared.push_back(key);
        look_cell_next_[i] = head;
        look_cell_head_[key] = static_cast<std::uint32_t>(i) + 1;
    }
    std::vector<std::uint32_t> chain;
    for (const auto key : shared) {
        chain.clear();
        for (auto j = look_cell_head_[key]; j; j = look_cell_next_[j - 1])
            chain.push_back(j);
        std::sort(chain.begin(), chain.end(), [&](std::uint32_t a, std::uint32_t b) {
            const auto sa = entities_.chain_stamp(a - 1);
            const auto sb = entities_.chain_stamp(b - 1);
            return sa != sb ? sa > sb : a > b;
        });
        auto* link = &look_cell_head_[key];
        for (auto j : chain) {
            *link = j;
            link = &look_cell_next_[j - 1];
        }
        *link = 0;
    }
    look_index_tick_ = scheduler_.tick_count();
}

void World::street_look_index_fresh() {
    if (look_index_tick_ == scheduler_.tick_count() && look_cell_next_.size() == entities_.size())
        return;
    street_look_index();
}

// 0x6F6E20 LookNow after the vt+0x48 prune; `ring` picks 0x6F6B10, else
// 0x6F6BE0(dx, dy). The coordinate words are i16 like retail's.
void World::street_look_scan(std::size_t li, bool ring, int dx, int dy) {
    street_look_prune(li);
    const Entity& l = entities_.all()[li];
    // 0x6F6B10 / 0x6F6BE0 (look_geometry.h, shared with the police twins).
    look_cells(l.fine_col, l.fine_row, ring, dx, dy,
               [&](int cx, int cy) { street_look_visit(li, cx, cy); });
}

// 0x6F76B0 phase C keep test. Kept: a slot attacking the
// looker's gang (vt+0xB4 == looker gang); a gang PERSON (26..31, gang !=
// 15) scored `0x5A4400(h) - (loyalty >> 3) + 16` on the looker's own
// attitude pair, against the employer's stance toward h (+0x4BB[h]):
// cease-fire → > 50 on the employer's turf (0x411D30 on +0x54C), else >
// 200; aggression → > 50; war → always; alliance / peace → dropped.
bool World::threat_kept(const Entity& looker, const Entity& s) const {
    const auto& all = entities_.all();
    const std::size_t si = static_cast<std::size_t>(&s - all.data());
    if (si < all.size() && street_look_attack_gang(si, nullptr) == gang_code(looker))
        return true;
    if (!is_person_class(s)) return false;
    const int h = gang_code(s);
    if (h == 15) return false;
    const int lg = gang_code(looker);
    if (lg >= gang_slots() || static_cast<std::size_t>(lg) >= gangs_.size()) return false;
    const int res =
        static_cast<std::uint8_t>(
            (static_cast<int>(looker.attitude_hostility[static_cast<std::size_t>(h)]) -
             static_cast<int>(looker.attitude_fear[static_cast<std::size_t>(h)]) +
             256) >> 1);
    const int score = res - (looker.loyalty >> 3) + 16;
    const std::uint8_t war =
        gangs_[static_cast<std::size_t>(lg)].stance[static_cast<std::size_t>(h)];
    if (war == kStanceCeaseFire) {
        bool turf = false;
        if (grid_)
            if (const auto* bc = grid_->block_claims(s.fine_col / 5u, s.fine_row / 5u))
                turf = (*bc)[static_cast<std::size_t>(lg)] > 0;
        return turf ? score > 50 : score > 200;
    }
    if (war == kStanceAggression) return score > 50;
    return war == kStanceWar;
}

// 0x6F76B0 with a2 = 0 (phase A, the seeded group, is shoot_pick_6F76B0's). Phase B: vt+0x48 +
// the LookNow shape; C: the keep filter; D: the nearest kept slot by |dx| + |dy| under 10, alive.
std::uint32_t World::acquire_target(std::size_t li) {
    street_look_index();
    return street_look_acquire(li);
}

// (lane gaps1to1 r3): 0x6F76B0(a2), the shoot goal's pick (0x404EB2) from
// 0x6F22D0 goal 3. Phase A (a2 != 0): every threat slot takes vt+0x94(the looker's gang)
// (@0x6F76E3-@0x6F7724; 0x462620 for a man of class 26..31, the civilian's 0x5D24E0 a nullsub) and
// the count bits +0x28 & 0x60 are cleared. The group is read off a2's class byte +0xA (jumptable
// @0x6F7748): 0x11 his +0x88 (the squad head), 0x12 himself; 0x13 his +0x88, 0x14 himself (the
// F.B.I. detail); 0x1C himself, 0x1D his +0xBC, 0x1F himself when +0xC0 is himself else +0xBC; any
// other class (the command 0x1E, the civilians) no group. A gang head: himself when vt+0x44 holds,
// then his +0x114 men in list order that pass vt+0x44 (+0x11C cursor); a squad head the same over
// its +0x98, an F.B.I. detail over +0x94; no group: a2 alone when vt+0x44 holds. The gather runs to
// ten (the bound @0x6F7868 is the frame's var_28 + 0x28); the slot loop (@0x6F7A56-@0x6F7AFA) takes
// the first four (var_18): slot[count] := him, count + 1 wrapping in the two bits (a fourth leaves
// the count 0, as the look's own store), vt+0x98(the looker's gang). Its 0x40186B / 0x4025B8 tail
// is reached only when the man's +0x5C[gang] is 0 after that vt+0x98, which 0x462720 sets first
// (0x404B10 = 0x5D24F0), and the class-16..20 men fail 0x401BCC: no man reaches it. Then LABEL_85,
// the a2 = 0 pick (street_look_acquire). REDUCTION (named): the F.B.I. detail is a record with no
// street members in the recode (fbi_pool.h), so an agent / detail target stands alone; the +0x114
// list is the roster walk in entity order (roster_staff, as the bout's 0x4E0C90).
std::uint32_t World::shoot_pick_6F76B0(std::size_t li, std::uint32_t t1) {
    auto& all = entities_.all_mutable();
    if (li >= all.size()) return 0;
    street_look_index();
    if (t1 != 0 && t1 <= all.size()) {
        Entity& l = all[li];
        const int g = gang_code(l);
        for (unsigned k = 0; k < (l.threat_count & 3u); ++k) {
            const std::uint32_t s1 = l.threat[k];
            if (s1 != 0 && s1 <= all.size() && look_witness_class(all[s1 - 1], s1))
                WitnessSystem::on_witness_cleared(all[s1 - 1], g, gangs_);
        }
        l.threat_count = 0;
        const Entity& t = all[t1 - 1];
        const int tcls =
            t.kind == EntityKind::Person ? person_class(t, t1, &gang_boss_index1_) : -1;
        std::uint32_t head1 = 0;
        std::vector<std::uint32_t> list;
        switch (tcls) {
            case 17:
            case 18: {
                const PoliceSquad* q =
                    tcls == 18 ? police_squads_.find(t1) : police_squads_.of_member(t);
                if (q) {
                    head1 = q->head_index1;
                    list = q->members;
                }
                break;
            }
            case 28: head1 = t1; break;
            case 29: head1 = t.head_index1; break;
            case 31:
                head1 = t.crew_leader_index1 == 0 || t.crew_leader_index1 == t1 ? t1
                                                                                : t.head_index1;
                break;
            default: break;
        }
        if (head1 > all.size()) head1 = 0;
        if (head1 != 0 && (tcls == 28 || tcls == 29 || tcls == 31))
            list = roster_staff(all, head1);
        std::vector<std::uint32_t> got;
        const auto take = [&](std::uint32_t m1) {
            if (m1 == 0 || m1 > all.size() || got.size() >= 10) return;
            if (street_look_valid(all[li], all[m1 - 1])) got.push_back(m1);
        };
        if (head1 != 0) {
            take(head1);
            for (const std::uint32_t m1 : list) take(m1);
        } else {
            take(t1);
        }
        for (std::size_t k = 0; k < got.size() && k < 4; ++k) street_look_slot(li, got[k] - 1);
    }
    return street_look_acquire(li);
}

// (lane gaps1to1 r3): 0x6F22D0 goal 3, the target test the
// update makes when its ++(+0x44) is a multiple of 8 (L655). A dead / held target (+0x24 &
// 0x38000000) is re-found by id (0x4022FC on the city list; the recode keeps a man at his index,
// so it is the same man) and, still so, replaced by 0x404EB2(him); a target vt+0x44 fails
// (0x6F6660: alive, |dx| < 10, |dy| < 10, the line) is replaced by 0x404EB2(him). The exec side
// (phase arms, the null target) is OrderSystem::hood_shoot_retarget.
void World::street_shoot_retarget(std::size_t li) {
    orders_.hood_shoot_retarget(li, movement_, entities_);
}

std::uint32_t World::street_look_acquire(std::size_t li) {
    auto& all = entities_.all_mutable();
    if (li >= all.size()) return 0;
    int dx = 0, dy = 0;
    (void)movement_.walk_dir(li, dx, dy);
    // 0x6F76B0 phase B (f.308-f.330), 3.A: vt+0x48 (the prune), then the switch on the top
    // goal: none / 1 / 3 / 6 / 7 -> the ring (0x6F6B10); 2 -> the look-ahead along the Walk goal's
    // +8 / +9 (0x6F6BE0); any other (flee, throw, bout, riding, burning, ...) -> nothing scanned.
    // The keep filter and the nearest pick below run on whatever the slots hold.
    switch (look_goal(li, nullptr)) {
        case 0: case 1: case 3: case 6: case 7:
            street_look_scan(li, true, 0, 0);
            break;
        case 2:
            street_look_scan(li, false, dx, dy);
            break;
        default:
            street_look_prune(li);
            break;
    }
    const Entity& l = all[li];
    std::uint32_t best = 0;
    int best_d = 10;
    for (unsigned k = 0; k < (l.threat_count & 3u); ++k) {
        const std::uint32_t s1 = l.threat[k];
        if (s1 == 0 || s1 > all.size()) continue;
        const Entity& s = all[s1 - 1];
        if (!threat_kept(l, s)) continue;
        const int d = std::abs(static_cast<int>(s.fine_col) - l.fine_col) +
                      std::abs(static_cast<int>(s.fine_row) - l.fine_row);
        if (d < best_d && s.alive) {
            best = s1;
            best_d = d;
        }
    }
    return best;
}

// 0x4C5D70 @0x4C5EA9. A tag 28 / 31 whose order of these kinds ends tells every
// cell within 5 (vt+0x88(5, 3, 20, 1), 0x5DD630). 0x4C9A60 case 20: a person of another gang
// who beats his Stealth, +0x80 + rand % 64 > +0xB0, books the sighting with the order copy
// (0x4386E0's a4). Only the human gang's book keeps a node (L73), and the case's AI half
// 0x407BC1 is the unported 0x4CA710. Carry r11 (the case-20 roll): the `+0x80 +
// rand(0x156) % 64` (0x4C9A60 L561, sub_408D96(0x156)) is one draw on the shared stream per
// receiver past the gates (already so at the r11 base; the dead FNV helper
// street_look_hash is deleted).
void World::street_look_order_ended(const EndedOrder& eo) {
    switch (static_cast<int>(eo.kind)) {
        case 1: case 2: case 6: case 7: case 8: case 9: case 0xA: case 0xC: case 0xE: case 0xF:
        case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x17: case 0x18: case 0x19:
        case 0x1A: case 0x1B: case 0x1C: case 0x1F:
            break;
        default:
            return;
    }
    const auto& all = entities_.all();
    if (eo.entity_index >= all.size()) return;
    const Entity& sender = all[eo.entity_index];
    // 0x4C5D70 (thunk 0x4067D0) is reached from the class-28 / 31
    // methods only, so the command (class 30, raw_tag 31 here) tells nobody; and a
    // receiver is reached through vt+0x5C, which on the command is 0x5D6B70, not
    // 0x4C9A60.
    if (!sender.alive || (sender.raw_tag != 28 && sender.raw_tag != 31)) return;
    if (is_gang_command(sender, static_cast<std::uint32_t>(eo.entity_index) + 1,
                        &gang_boss_index1_))
        return;
    if (sender.gang < 0 || human_count() == (human_gang(sender.gang) ? 1u : 0u)) return;   // no human but his own
    for (std::size_t ri = 0; ri < all.size(); ++ri) {
        const Entity& r = all[ri];
        if (!r.alive || r.gang == sender.gang || !human_gang(r.gang) || (r.raw_tag != 28 && r.raw_tag != 31)) continue;
        if (is_gang_command(r, static_cast<std::uint32_t>(ri) + 1, &gang_boss_index1_)) continue;
        if (r.aboard || r.custody) continue;
        if (std::abs(static_cast<int>(r.fine_col) - sender.fine_col) > 5 ||
            std::abs(static_cast<int>(r.fine_row) - sender.fine_row) > 5)
            continue;
        const OrderQueue* q = orders_.queue(ri);
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) continue;
        if (o && o->kind == OrderKind::ReturnToBase) continue;
        // 0x4C9A60 case 20's `+0x80 + rand % 64` is a draw on the shared stream, one per
        // receiver past the gates, inside the sender's update (run_person_updates drains his ended order).
        const std::uint32_t h = rng_->next_u32();
        if (static_cast<int>(r.intelligence) + static_cast<int>(h % 64u) <= static_cast<int>(sender.stealth))
            continue;
        SeenRival seen;
        seen.looker_index1 = static_cast<std::uint32_t>(ri) + 1;
        seen.seen_index1 = eo.entity_index + 1;
        seen.col = sender.fine_col;
        seen.row = sender.fine_row;
        seen.has_order = true;
        seen.kind = eo.kind;
        seen.dest_col = eo.dest_col;
        seen.dest_row = eo.dest_row;
        seen.target_index1 = eo.target_index1;
        seen.money = eo.money;
        // 0x4C9A60 case 20 @0x4CA446 (L560): after the roll and the AI half 0x4CA710,
        // before the book node (L561 0x4386E0): Msg_SeenSomeone 0x481000 into the
        // looker's gang inbox, Location / Pos6 = the SEEN man's (L100). The
        // looker's gang is the human one here (!= 15); the colour mute on the seen gang
        // is 0x481000 (the composer). Part B.
        {
            TelegramRawEvent ev;
            ev.kind = TelegramKind::SeenRival;
            ev.reporter_index1 = static_cast<std::uint32_t>(ri) + 1;
            ev.seen_gang = static_cast<std::int8_t>(sender.gang);
            ev.seen_index1 = eo.entity_index + 1;
            ev.cell_c = sender.fine_col;
            ev.cell_r = sender.fine_row;
            telegram_feed_.push_raw(ev);
        }
        orders_.book_seen_rival(seen);
    }
}

// vt+0x5C of tags 28/31 = 0x4C9A60 (raw vtable reads); the
// gates ahead of its switch: receiver alive; not the sender
// itself; not a GoTo carrying the no-distract bit (+0x100); not on the
// returning-home leg (+0x150 bit 0); vt+0xB0 (0x4E0A60 via 0x402748: look_cc_busy, 3.D:
// a bout of his own or of a man of his +0x114 staff skips the switches); vt+0xA4 (0x5DDD60, in a car) = aboard.
void World::street_look_event(std::size_t ri, std::size_t sender,
                              std::uint32_t target1, int event) {
    auto& all = entities_.all_mutable();
    if (ri >= all.size()) return;
    const Entity& r = all[ri];
    if (!r.alive || (r.raw_tag != 28 && r.raw_tag != 31)) return;
    // The command's vt+0x5C is 0x5D6B70 (vtable off_781428), not
    // 0x4C9A60: none of this runs for the boss.
    if (is_gang_command(r, static_cast<std::uint32_t>(ri) + 1, &gang_boss_index1_)) return;
    if (ri == sender) return;
    const OrderQueue* q = orders_.queue(ri);
    const Order* o = q ? q->current() : nullptr;
    if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) return;
    if (o && o->kind == OrderKind::ReturnToBase) return;
    if (look_cc_busy(ri)) return;   // 0x4C9A60 f.54-f.98: vt+0xB0 true -> no event arm
    if (r.aboard) {
        // vt+0xA4 true: codes 3 / 4 only (4 files the telegram first, gang != 15); then
        // (LABEL_42) not held (+0x84 bit 7) and vt+0x148 (0x4E0950, look_armed) -> his +0x154 car's
        // vt+0x40 = 0x615730 (every vehicle class's slot, 3.2 / 3.3), which turns the car to
        // the kerb to park (carry r10: the gang car arm, no longer a named reduction).
        if (event == 4 && gang_code(r) != 15)
            orders_.telegram_under_attack(static_cast<std::uint32_t>(ri) + 1);
        if ((event == 3 || event == 4) && !r.arrested && !r.custody && look_armed(ri)) {
            std::uint32_t car1 = 0;
            (void)driving_.car_goal_sub_state(ri, &car1);
            if (car1 != 0 && car1 <= all.size() &&
                traffic_.arrive_615730(entities_, car1 - 1, *rng_)) {
                ++street_look_stats_.head_car_stops;
                sim_log("look: aboard head id %u hears code %d: his car pulls in (0x4C9A60 L143-L155, "
                        "vt+0x40 0x615730)", r.id, event);
            }
        }
        return;
    }
    // The tag switch both cases end in (disasm 0x4CA49E-0x4CA4D1 /
    // 0x4CA4B6-0x4CA4D1): 17-20 → 0x4CA5E0(cop) consider-attack, 28/31 →
    // 0x4CA710(t, 0, event), 29 → 0x4CA710(t+0xBC, 0, event).
    // Both jumptables (@0x4CA497 / @0x4C9FB6, range checks @0x4CA487 /
    // @0x4C9FA2) send class 30 to def_4C9B8E: a boss target dispatches nothing.
    const auto dispatch = [&](std::size_t t, std::size_t police_arg, int a4) {
        const Entity& te = all[t];
        const int tcls = cls_at(all, t, gang_boss_index1_);
        if (te.raw_tag >= 17 && te.raw_tag <= 20) {
            look_consider_attack(ri, police_arg);
        } else if (tcls == 28 || tcls == 31) {
            look_dispatch(ri, t, a4);
        } else if (tcls == 29) {
            if (te.head_index1 != 0 && te.head_index1 <= all.size())
                look_dispatch(ri, te.head_index1 - 1, a4);
        }
    };
    if (event == 21) {
        // Case 21: vt+0x48 + LookNow, then t = AcquireTarget(0)
        // (a second prune + look), dispatched on t's tag.
        street_look_scan(ri, true, 0, 0);
        const std::uint32_t t1 = street_look_acquire(ri);
        if (t1 == 0) return;
        ++street_look_stats_.event21;
        const Entity& t = all[t1 - 1];
        if (t.raw_tag >= 17 && t.raw_tag <= 20) {
            // 0x4CA5E0(esi): esi = arg_0 = THE DEAD MAN (the
            // register flow runtime-confirmed at the case entry
            // §8) — the boss acts on the corpse's position, kept as read.
            ++street_look_stats_.event21_police;
            sim_log("look: boss id %u event 21 police pick id %u -> consider "
                    "attack on dead id %u", r.id, t.id, all[sender].id);
        }
        dispatch(t1 - 1, fix_original_bugs_ ? t1 - 1 : sender, 0);   // OB-4
        return;
    }
    // Codes 3 / 4 (LABEL_101): held (+0x84 bit 7) -> nothing; code 4
    // files Msg_UnderAttack (0x401F3C, gang != 15) after that test; then the same class switch with
    // the code as 0x4CA710's a4 (a police shooter -> 0x4CA5E0 consider-attack).
    if (event == 3 || event == 4) {
        if (r.arrested || r.custody) return;
        if (event == 4 && gang_code(r) != 15)
            orders_.telegram_under_attack(static_cast<std::uint32_t>(ri) + 1);
        if (event == 3) ++street_look_stats_.event3;
        else ++street_look_stats_.event4;
        dispatch(sender, sender, event);
        return;
    }
    // (lane misc14, -MISC14): 0x4C9A60 case 12 (the turf odds
    // 0x4C72E0, then a kind-0 retreat or a kind-0x1A Kill) is not ported because nothing in retail
    // sends a person code 12: the direct vt+0x5C calls, the queued vt+0x60 (0x4C9A20 -> +0x158,
    // drained by 0x4C99D0), the tile broadcast vt+0x8C (0x5DD420) and the radius broadcast vt+0x88
    // (0x5DD630) carry only the codes 0..7, 9, 0xA, 0xB, 0xD, 0x11..0x19.
    if (event != 0) return;
    // Case 0 "threat spotted" (disasm 0x4C9F03-0x4C9FB6), sender
    // = the threat the hood's AcquireTarget kept.
    (void)target1;
    ++street_look_stats_.event0;
    if (o && o->kind == OrderKind::GuardLocation) return;   // kind 1 holds
    if (r.arrested) return;                                 // +0x84 bit 7
    const int g = gang_code(r);
    const Entity& a = all[sender];
    if (g != 15) {
        const int v31 = street_look_attack_gang(sender, nullptr);
        // A fight aimed at somebody else: Msg_Fight 0x480700 into my gang's
        // inbox (game+0x24D4[g]) at the threat — persons of another gang
        // and non-persons alike need a clear line from me (0x609200).
        if (v31 != -1 && v31 != g &&
            !(is_person_class(a) && gang_code(a) == g) && look_los(r, a)) {
            TelegramRawEvent ev;
            ev.kind = TelegramKind::Fight;
            ev.reporter_index1 = static_cast<std::uint32_t>(ri) + 1;
            ev.cell_c = a.fine_col;
            ev.cell_r = a.fine_row;
            telegram_feed_.push_raw(ev);
            ++street_look_stats_.fights;
        }
    }
    dispatch(sender, sender, 0);
}

// vt+0x5C(sender, code) of the victim's class, the notify a gunshot sends before its roll
// (0x6F7490 / 0x516860 / 0x425880 L22, code 4). Retail's classes: the hood 0x6F1DD0, the head and
// lieutenant 0x4C9A60, the constable 0x516450, the squad 0x745E70, the F.B.I. agent 0x4255A0 and
// senior 0x583400; the civilian, the officials, the command and (forwarding codes 0 and 4) the
// accountant and lawyer share the base 0x5D6B70. Class 23 has no read arm (nothing).
void World::person_message(std::size_t vi, std::size_t si, std::uint8_t code) {
    const auto& all = entities_.all();
    if (vi >= all.size() || si >= all.size()) return;
    const Entity& v = all[vi];
    if (v.kind != EntityKind::Person) return;
    const int cls = person_class(v, static_cast<std::uint32_t>(vi) + 1, &gang_boss_index1_);
    switch (cls) {
        case 29:
            hood_message(vi, si, code);
            return;
        case 28:
        case 31:
            street_look_index_fresh();
            street_look_event(vi, si, static_cast<std::uint32_t>(si) + 1, code);
            return;
        case 17:
        case 18:
        case 19:
        case 20:
            police_person_message(vi, si, code);
            return;
        case 23:
            return;
        default:
            orders_.base_person_message(entities_, vi, si, code);
            return;
    }
}

// ---- (carry r8): the gang persons' mailbox ---------------------------------------------
// vt+0x60 (post) and vt+0x58 (drain) of the gang classes. Head (class 28 / 31): 0x4C9A20 (this !=
// sender and not dying: a node {sender +0, code byte +4} onto the +0x158 list by 0x514AF0, at the
// FRONT); 0x4C99D0 (not dying: 0x514AB0 pops the front node until the list is empty, vt+0x5C(sender,
// code) on each, the node freed), so the newest message plays first. Hood (class 29): 0x5A40C0 (this
// != sender, not dying: +0x48 := sender, +0x4C := code, the last writer wins), played by 0x6F7680
// (not dying, a sender stored: vt+0x5C(sender, code), then +0x48 := 0, so a message posted by the
// call itself is wiped). Not saved, and the save frees the head queue (see World::mail_).
// Carry r9: the base classes share the hood's single slot (0x5A40C0, played by 0x5A3C70 at
// 0x5D2740), including civilians, reporters, spies and the
// command. The class-28/31 queue also accepts an unassigned head.
World::MailBox& World::mail_box(std::size_t i) {
    if (mail_.size() < entities_.all().size()) mail_.resize(entities_.all().size());
    MailBox& b = mail_[i];
    if (b.id != entities_.all()[i].id) {
        b.id = entities_.all()[i].id;
        b.stack.clear();
        b.slot = MailNode{};
    }
    return b;
}

void World::person_mail_post(std::size_t ri, std::size_t si, std::uint8_t code) {
    const auto& all = entities_.all();
    if (ri >= all.size() || si >= all.size() || ri == si) return;
    const Entity& r = all[ri];
    if (r.kind != EntityKind::Person || !r.alive || r.burning) return;   // +0x24 & 0x38000000
    const int cls = person_class(r, static_cast<std::uint32_t>(ri) + 1, &gang_boss_index1_);
    const MailNode n{static_cast<std::uint32_t>(si) + 1, code};
    if (cls == 28 || cls == 31) {
        // 0x4C9A20: no employer gate. It is the message
        // handler that tests gang 15 (0x4C9A60 405-406).
        mail_box(ri).stack.push_back(n);
    } else if (cls == 29) {
        mail_box(ri).slot = n;   // a gang-15 hood too: drained at the base 16th (carry r9)
    } else if (cls == 30 || r.raw_tag == 16 ||
               r.raw_tag == 25 || r.raw_tag == 35 || r.raw_tag == 36) {
        // Carry r9: the base classes' single slot 0x5A40C0, played by 0x5D2740 L505
        // (the civilians through CivilianDirector::step_tick, the command in street_look_one).
        // Carry r10: the reporters (25 / 35) and spies (36) have their +0x44 steppers now; the officials are
        // static (no goal ever on their stack), the rest hear the immediate vt+0x5C only.
        mail_box(ri).slot = n;
    } else {
        return;
    }
    ++police_look_stats_.mail_posted;
}

void World::person_mail_drain(std::size_t i) {
    const auto& all = entities_.all();
    if (i >= all.size() || i >= mail_.size()) return;
    const Entity& r = all[i];
    if (r.kind != EntityKind::Person || !r.alive || r.burning) return;
    if (mail_[i].id != r.id) return;
    const int cls = person_class(r, static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_);
    if (cls == 28 || cls == 31) {
        for (;;) {
            if (i >= mail_.size() || mail_[i].stack.empty()) break;
            const MailNode n = mail_[i].stack.back();
            mail_[i].stack.pop_back();
            ++police_look_stats_.mail_played;
            if (n.sender1 != 0 && n.sender1 <= all.size())
                person_message(i, n.sender1 - 1, n.code);
        }
    } else {   // the hood 0x6F7680 / the base 0x5A3C70 (+0x48 set: vt+0x5C, then +0x48 := 0)
        const MailNode n = mail_[i].slot;
        if (n.sender1 == 0) return;
        ++police_look_stats_.mail_played;
        if (n.sender1 <= all.size()) person_message(i, n.sender1 - 1, n.code);
        if (i < mail_.size()) mail_[i].slot = MailNode{};
    }
}

std::size_t World::debug_mail_count(std::size_t i) const {
    if (i >= mail_.size()) return 0;
    return mail_[i].stack.size() + (mail_[i].slot.sender1 != 0 ? 1u : 0u);
}

std::uint32_t World::debug_mail_top(std::size_t i, std::uint8_t* code) const {
    if (i >= mail_.size()) return 0;
    const MailNode n = !mail_[i].stack.empty() ? mail_[i].stack.back() : mail_[i].slot;
    if (code) *code = n.code;
    return n.sender1;
}

// 0x6F1DD0 (06F/006F1DD0.txt, whole body): the hood's vt+0x5C. Dying or the sender himself ->
// nothing (L20); gang 15 -> the base 0x5D6B70; a GoTo carrying the no-distract bit (host
// kind 0, +0x0C & 0x100) -> nothing (L29); vt+0xB0 (goal 13) -> only 13 / 17-19 go to the base;
// vt+0xA4 (in a car) -> code 4 only: Msg_UnderAttack, then (not held, armed vt+0x148) his head's
// vt+0x5C(sender, 3). On foot: code 4 files Msg_UnderAttack and joins code 0; code 0: held -> nothing;
// with no goal or a top goal of 1 / 2 / 6 / 7 and a sender of class 28 / 29 / 31: the sender of his own
// gang (+0x74) -> his head's vt+0x5C(sender, 0); another gang's, a head and code 4 (class 29) -> the
// head's vt+0x5C(sender, 3). Any other top goal, a police sender, a civilian: nothing. He never
// engages on his own. 13 / 17-19 -> the base (the bout notifies, order_bout.cpp's). Code 1 (
// the goal word of a type 1 / 12 top goal := 1) has no sender here.
// CHOICE (named): a hood with no head (+0xBC == 0) does nothing where retail's LABEL_52 would call
// through a null pointer; every hood of a gang has one.
void World::hood_message(std::size_t vi, std::size_t si, std::uint8_t code) {
    const auto& all = entities_.all();
    if (vi >= all.size() || si >= all.size() || vi == si) return;
    const Entity& v = all[vi];
    if (!v.alive || v.burning) return;
    if (gang_code(v) == 15) {
        orders_.base_person_message(entities_, vi, si, code);
        return;
    }
    const OrderQueue* q = orders_.queue(vi);
    const Order* o = q ? q->current() : nullptr;
    if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) return;
    const bool bout_code = code == 13 || (code >= 17 && code <= 19);
    if (orders_.in_close_combat(vi)) {
        if (bout_code) orders_.base_person_message(entities_, vi, si, code);
        return;
    }
    const std::uint32_t h1 = v.head_index1;
    const bool has_head = h1 != 0 && h1 <= all.size();
    const bool held = v.arrested || v.custody;
    const std::uint32_t v1 = static_cast<std::uint32_t>(vi) + 1;
    const std::uint32_t s1 = static_cast<std::uint32_t>(si) + 1;
    if (v.aboard) {
        if (code != 4) return;
        orders_.telegram_under_attack(v1);
        if (held || !look_armed(vi) || !has_head) return;
        street_look_index_fresh();
        street_look_event(h1 - 1, si, s1, 3);
        return;
    }
    if (bout_code) {
        orders_.base_person_message(entities_, vi, si, code);
        return;
    }
    if (code != 0 && code != 4) return;
    if (code == 4) orders_.telegram_under_attack(v1);
    if (held) return;
    const int goal = look_goal(vi, nullptr);
    if (goal != 0 && goal != 1 && goal != 2 && goal != 6 && goal != 7) return;
    const Entity& snd = all[si];
    const int scls = cls_at(all, si, gang_boss_index1_);
    if (scls != 28 && scls != 29 && scls != 31) return;
    if (!has_head) return;
    if (snd.gang == v.gang) {
        street_look_index_fresh();
        street_look_event(h1 - 1, si, s1, 0);
    } else if (code == 4) {
        street_look_index_fresh();
        street_look_event(h1 - 1, si, s1, 3);
    }
}

// ---- the event-0 / event-21 consumers ------------------------------
// 0x4CA5E0 consider-attack, 0x4CA710 the interaction dispatch and its
// leaves 0x4CA9D0 / 0x4CABD0 / 0x4CACE0, the tag-28/31 engage builder
// 0x4C8520 over the hood engage 0x6F7360, the counts 0x4C6600 / 0x4C6E00 /
// 0x4C6A10, the armed tests vt+0x148 (0x6F9AA0 hoods / 0x4E0950 heads) and
// the 0x4CB790 → 0x5DBF30 flee (vt+0xF8 is 0x5DBF30 in all three gang
// vtables 0x781878 / 0x77EF60 / 0x77E848, raw reads). Reductions, each
// named at its site: the goal byte comes off the recode's order state; a
// police "group" (+0x88 / the tag-18/20 head's +0x98 / +0x94 list) is the
// live raid squad the officer serves in; the flee goal 5 is the
// OrderSystem::start_flee (0x5DBF30); a crew's +0x114 staff list is the persons
// whose +0xBC (head_index1) names the head, in entity order.

namespace {

bool is_gun(std::uint8_t w) {   // 0x6F9AA0: weapon class +0xC4
    return w == 1 || w == 2 || w == 3 || w == 9 || w == 10;
}

}  // namespace

// The goal byte (sub_4033EB()+5) the dispatch family reads off the current
// order (REDUCTION, the mapping): no order → 0 (no goal); aboard →
// 10; Shoot, or a KillPerson whose approach walk ended → 3; KillPerson
// still closing in → 6 (kind 0x1A compiles Tail mode 3
// §3.5); TailPerson → 6; walking → 2; else 1. Goal 5 (Flee) is the
// 0x5DBF30 flee goal (Entity::flee_from1, OrderSystem::start_flee).
// `goal_target1` gets the goal's +8 target (Shoot / Tail).
//
// Carry r11 (3.A, the goal shadow): the type is the top of the goal stack read off the
// executors' state, highest row first (spec 3.A): 4 dying; 9 burning
// (0x5DC080); 13 a bout (vt+0xB0); 10 aboard; 5 the flee goal (start_flee's run, above any
// order); 8 the Throw goal (0x5659F0, throw_start .. its pop); 3 a Shoot executor (a Shoot
// order, or the Kill in its shoot phase); 6 a Kill / Tail closing in; 12 the Stop-12 wait
// (Slot::stop12); 2 a walk leg; 1 else a Stop. Not modelled: row 15 (the post-fire linger, 0x5666C0)
// stays inside goal 3 (the shoot machine's put-away), and row 2's door-board leg is the walk.
int World::look_goal(std::size_t i, std::uint32_t* goal_target1) const {
    const auto& all = entities_.all();
    if (goal_target1) *goal_target1 = 0;
    if (i >= all.size()) return 0;
    const Entity& e = all[i];
    if (e.burning) return 9;   // `alive` is false while burning
    if (!e.alive && e.kind == EntityKind::Person) return 4;
    if (orders_.in_close_combat(i)) return 13;
    if (e.aboard) return 10;
    if (e.flee_from1 != 0) return 5;   // the 0x5DBF30 goal (start_flee)
    if (orders_.throw_goal_of(i)) return 8;
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o && o->kind == OrderKind::KillPerson && orders_.kill_shoot_goal(i, goal_target1))
        return 3;
    if (o && (o->kind == OrderKind::Shoot ||
              (o->kind == OrderKind::KillPerson && !movement_.goto_active(i)))) {
        if (goal_target1) *goal_target1 = o->target_index1;
        return 3;
    }
    if (o && (o->kind == OrderKind::KillPerson || o->kind == OrderKind::TailPerson)) {
        if (goal_target1) *goal_target1 = o->target_index1;
        return 6;
    }
    {
        int c12 = 0;
        std::uint32_t t12 = 0;
        if (orders_.stop12_of(i, c12, t12)) return 12;   // the held man's Stop(0, 12000): no order needed
    }
    if (!o) return 0;
    int dx = 0, dy = 0;
    if (movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0)) return 2;
    return 1;
}

bool World::look_los(const Entity& a, const Entity& b) const {   // 0x609200
    return !grid_ || los_clear(*grid_, a.fine_col, a.fine_row, a.sub_x, a.sub_y,
                               b.fine_col, b.fine_row, b.sub_x, b.sub_y);
}

// vt+0x148. Hoods 0x6F9AA0: a gun in hand. Heads 0x4E0950: armed himself
// (the 0x4071A3 short-circuit), else more than half of {him + his staff}
// armed: `(1 + staff) / 2 < armed staff`.
bool World::look_armed(std::size_t i) const {
    const auto& all = entities_.all();
    if (i >= all.size()) return false;
    const Entity& e = all[i];
    if (is_gun(e.weapon)) return true;
    // vt+0x148 is 0 on the command's vtable (off_781428), so retail
    // never asks him; 0x4E0950's staff majority belongs to 28 / 31 alone.
    const int cls = cls_at(all, i, gang_boss_index1_);
    if (cls != 28 && cls != 31) return false;
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    int n = 1, armed = 0;
    for (const Entity& m : all) {
        if (m.kind != EntityKind::Person || !m.alive || m.head_index1 != me1)
            continue;
        ++n;
        if (is_gun(m.weapon)) ++armed;
    }
    return n / 2 < armed;
}

// 0x4C6600 (ecx = the counter): gang-g men (tags 28/29/31) around me. My
// cell a building (GetType 1..10) → the occupants of my own cell only;
// else the road cells (GetType 0) of the 21x21 square with a clear line
// from each man to me. I am counted too. Gang 15 → 0. The dead are out
// of the tag set (the corpse conversion, goal 4); riders
// are off the cell chains (0x712810).
int World::look_gang_near(std::size_t i, int g) const {
    if (g == 15 || !grid_) return 0;
    const auto& all = entities_.all();
    const Entity& me = all[i];
    const std::size_t w = grid_->width() * 5u;
    int n = 0;
    const auto chain = [&](int col, int row, bool los) {
        if (col < 0 || row < 0) return;
        const std::size_t key = static_cast<std::size_t>(row) * w +
                                static_cast<std::size_t>(col);
        if (static_cast<std::size_t>(col) >= w || key >= look_cell_head_.size())
            return;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
             k1 = look_cell_next_[k1 - 1]) {
            const Entity& c = all[k1 - 1];
            if (c.aboard || !c.alive) continue;
            // 0x4C6600 compares 1Ch / 1Dh / 1Fh (@0x4C667E-@0x4C6688,
            // @0x4C671D-@0x4C6727): the command is not counted.
            if (!gang_class(all, k1 - 1, gang_boss_index1_)) continue;
            if (los && !look_los(c, me)) continue;
            if (gang_code(c) == g) ++n;
        }
    };
    const Cell* mc = grid_->at(me.fine_col, me.fine_row);
    if (!mc) return 0;
    if (mc->type >= 1 && mc->type <= 10) {
        chain(me.fine_col, me.fine_row, false);
        return n;
    }
    for (int x = me.fine_col - 10; x <= me.fine_col + 10; ++x)
        for (int y = me.fine_row - 10; y <= me.fine_row + 10; ++y) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
            if (c && c->type == 0) chain(x, y, true);
        }
    return n;
}

// The lawyer exemption both police counts carry: with a lawyer at
// employer+0x48C (the gang's tag-27 man) an officer on the gang's payroll
// (0x75D390 → the officer's flag A, core/police/payroll.h) is not counted.
bool World::look_lawyer_shields(int g, const Entity& officer) const {
    if (g < 0 || g >= kMaxGangs || !(officer.payroll_flags & payroll_bit(g)))
        return false;
    for (const Entity& e : entities_.all())
        if (e.kind == EntityKind::Person && e.raw_tag == 27 && e.alive &&
            e.gang == g)
            return true;
    return false;
}

// The officer's group: +0x88 on a tag-17/19 man, the tag-18/20 head
// itself. Carry r11 (3.F, audited): the retail groups are two records here. A class-17
// constable's +0x88 is the former's squad (Entity::squad_index1 -> police_squads_, C; its
// head is the class-18 man, its +0x98 list the members: look_police_near / _watch_at / look_engage
// read it at their sites), and the class-19 / 20 details and the raid-sent squads are the live raid
// squads (retail's details are off the pool while +0x88 is set - raid_squad.h), which this helper
// returns. No further record is needed for 3.F.
const RaidSquad* World::look_police_group(std::size_t i) const {
    for (const RaidSquad& sq : raid_squads_.squads())
        for (const RaidSquadMember& m : sq.members)
            if (m.index1 == i + 1) return &sq;
    return nullptr;
}

// 0x4C6E00(pos = my +4): police around me, radius 5 — tags 17/19 only in a
// group (+0x88), 18/20 always; a clear line from the officer; the lawyer
// exemption on 17/18 (FBI 19/20 never). My cell a building → my own cell
// with no line test.
int World::look_police_near(std::size_t i) const {
    if (!grid_) return 0;
    const auto& all = entities_.all();
    const Entity& me = all[i];
    const int g = gang_code(me);
    const std::size_t w = grid_->width() * 5u;
    int n = 0;
    const auto chain = [&](int col, int row, bool los) {
        if (col < 0 || row < 0 || static_cast<std::size_t>(col) >= w) return;
        const std::size_t key = static_cast<std::size_t>(row) * w +
                                static_cast<std::size_t>(col);
        if (key >= look_cell_head_.size()) return;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
             k1 = look_cell_next_[k1 - 1]) {
            const Entity& c = all[k1 - 1];
            if (c.aboard || !c.alive || c.raw_tag < 17 || c.raw_tag > 20) continue;
            // +0x88 != 0: a raid squad's man, or a former's squad member (C, Entity::squad_index1).
            const bool in_group = c.raw_tag == 18 || c.raw_tag == 20 ||
                                  look_police_group(k1 - 1) != nullptr || c.squad_index1 != 0;
            if (!in_group) continue;
            if (c.raw_tag <= 18 && look_lawyer_shields(g, c)) continue;
            if (los && !look_los(c, me)) continue;
            ++n;
        }
    };
    const Cell* mc = grid_->at(me.fine_col, me.fine_row);
    if (!mc) return 0;
    if (mc->type >= 1 && mc->type <= 10) {
        chain(me.fine_col, me.fine_row, false);
        return n;
    }
    for (int x = me.fine_col - 5; x <= me.fine_col + 5; ++x)
        for (int y = me.fine_row - 5; y <= me.fine_row + 5; ++y) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
            if (c && c->type == 0) chain(x, y, true);
        }
    return n;
}

// 0x4C6A10(my pos): is any officer watching me? My current order
// aggressive (+0x0C bit 1) → no. The group my current order targets (the
// order +0x1C target's +0x88 / itself) is ignored, and so is a shielded
// officer; my cell a building → my own cell; else radius 10 with a clear
// line. Officers outside a group carry +0x88 == 0, which equals the "no
// police target" group value — so a lone constable is never a watcher
// (kept as read).
bool World::look_police_watch(std::size_t i) const {
    if (!grid_ || i >= entities_.size()) return false;
    const Entity& me = entities_.all()[i];
    return look_police_watch_at(i, me.fine_col, me.fine_row, me.sub_x, me.sub_y);
}

// 0x4C6A10 (thunk 0x403F44) takes the position as its argument; the
// business execs' walk-in arrivals pass the order's dest +0x14 (0x4D3290 L84, 0x4D3AB0 L89,
// 0x4D2950 L85), the throw arms the man's own +4. The line test runs from the officer to that
// point (0x407C1B = 0x609200).
bool World::look_police_watch_at(std::size_t i, int col, int row, int sub_x, int sub_y) const {
    if (!grid_ || i >= entities_.size()) return false;
    const auto& all = entities_.all();
    Entity me = all[i];
    me.fine_col = static_cast<std::uint16_t>(col);
    me.fine_row = static_cast<std::uint16_t>(row);
    me.sub_x = static_cast<std::int8_t>(sub_x);
    me.sub_y = static_cast<std::int8_t>(sub_y);
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o && (o->flags & kOrderAggressive)) return false;
    // The group value (+0x88): a raid squad's leader (index + 1) or the former's squad head the man
    // serves (Entity::squad_index1, C); 0 = no group, retail's "no police target".
    const auto group_value = [&](std::size_t k) -> std::uint32_t {
        const RaidSquad* grp = look_police_group(k);
        if (grp && !grp->members.empty()) return grp->members.front().index1;
        return all[k].squad_index1;
    };
    std::uint32_t ignore = 0;
    std::size_t ignore_head = static_cast<std::size_t>(-1);
    if (o && o->target_index1 != 0 && o->target_index1 <= all.size()) {
        const Entity& t = all[o->target_index1 - 1];
        if (t.raw_tag == 17 || t.raw_tag == 19)
            ignore = group_value(o->target_index1 - 1);
        else if (t.raw_tag == 18 || t.raw_tag == 20)
            ignore_head = o->target_index1 - 1;
    }
    const int g = gang_code(me);
    const std::size_t w = grid_->width() * 5u;
    const auto watcher = [&](std::size_t k, bool los) {
        const Entity& c = all[k];
        if (c.aboard || !c.alive || c.raw_tag < 17 || c.raw_tag > 20) return false;
        if (c.raw_tag == 17 || c.raw_tag == 19) {
            if (group_value(k) == ignore) return false;   // incl. both none
        } else if (k == ignore_head) {
            return false;
        }
        if (c.raw_tag <= 18 && look_lawyer_shields(g, c)) return false;
        return !los || look_los(c, me);
    };
    const auto chain = [&](int col, int row, bool los) {
        if (col < 0 || row < 0 || static_cast<std::size_t>(col) >= w) return false;
        const std::size_t key = static_cast<std::size_t>(row) * w +
                                static_cast<std::size_t>(col);
        if (key >= look_cell_head_.size()) return false;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
             k1 = look_cell_next_[k1 - 1])
            if (watcher(k1 - 1, los)) return true;
        return false;
    };
    const Cell* mc = grid_->at(me.fine_col, me.fine_row);
    if (!mc) return false;
    if (mc->type >= 1 && mc->type <= 10) return chain(me.fine_col, me.fine_row, false);
    for (int x = me.fine_col - 10; x <= me.fine_col + 10; ++x)
        for (int y = me.fine_row - 10; y <= me.fine_row + 10; ++y) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
            if (c && c->type == 0 && chain(x, y, true)) return true;
        }
    return false;
}

// 0x6F7360 (the hood vt+0x14C; also the head's own engage inside 0x4C8520):
// +0x84 bit 7 clear, alive, vt+0xB4 == -1 (not already in a Shoot goal), a
// target, a gun (0x6F9AA0's set), and the top goal neither Shoot (3) nor
// Vehicle (10) → the Shoot goal is pushed on the current order (a bare host
// order when there is none) and the walk restarts (vt+0x80).
void World::look_engage_one(std::size_t i, std::size_t target) {
    const auto& all = entities_.all();
    if (i >= all.size() || target >= all.size()) return;
    const Entity& e = all[i];
    if (e.arrested || !e.alive || e.kind != EntityKind::Person) return;
    if (street_look_attack_gang(i, nullptr) != -1) return;
    if (!is_gun(e.weapon)) return;
    const int goal = look_goal(i, nullptr);
    if (goal == 3 || goal == 10) return;
    orders_.engage(i, static_cast<std::uint32_t>(target) + 1, all[target].id);
    orders_.refresh_installed_shoot(i, movement_, entities_, *rng_);
    ++street_look_stats_.engages;
}

// vt+0x14C. Tag 29: 0x6F7360 directly. Tags 28/31: 0x4C8520 — +0x84 bit 7
// or no target → nothing; the candidate set is the target's GROUP (police
// 17/19: the +0x88 group's head and +0x98 / FBI +0x94 list; 18/20: itself
// as head; 28 itself, 29 its +0xBC boss, 31 itself when it heads its own
// crew else its +0xBC — each through my vt+0x44; any other target alone,
// untested), at most 10 (retail's local array; the bound check against the
// return address lets an 11th through, not kept). I engage the first; my
// staff are handed the candidates round-robin from the second.
void World::look_engage(std::size_t i, std::uint32_t target1) {
    auto& all = entities_.all_mutable();
    if (i >= all.size() || target1 == 0 || target1 > all.size()) return;
    const Entity& me = all[i];
    // vt+0x14C is 0 on the command's vtable (off_781428).
    if (is_gang_command(me, static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_)) return;
    if (me.raw_tag == 29) {
        look_engage_one(i, target1 - 1);
        return;
    }
    if (me.raw_tag != 28 && me.raw_tag != 31) return;
    if (me.arrested) return;
    const std::size_t a = target1 - 1;
    const Entity& t = all[a];
    // The jumptable @0x4C8562 lists class 30 with "default, cases
    // 21-27,30" (the target alone) and reads the class byte, so a raw-28 lieutenant
    // record is its case 31.
    const int tcls = cls_at(all, a, gang_boss_index1_);
    std::vector<std::size_t> cand;
    const auto add_valid = [&](std::size_t k) {
        if (cand.size() < 10 && street_look_valid(me, all[k])) cand.push_back(k);
    };
    // 0x4C8520 @0x4C8585-@0x4C8591: case 31 takes himself when his
    // +0xC0 names himself (the recode's lieutenant keeps crew_leader_index1 0 or himself),
    // else falls into case 29, +0xBC (head_index1); a zero head skips (@0x4C8599). The walk
    // is the head's +0x114 (@0x4C85B7).
    std::size_t head = static_cast<std::size_t>(-1);
    const auto a1 = static_cast<std::uint32_t>(a) + 1;
    if (tcls == 28) head = a;
    else if (tcls == 31 && (t.crew_leader_index1 == 0 || t.crew_leader_index1 == a1)) head = a;
    else if ((tcls == 29 || tcls == 31) && t.head_index1 != 0 && t.head_index1 <= all.size())
        head = t.head_index1 - 1;
    if (head != static_cast<std::size_t>(-1)) {
        add_valid(head);
        const std::uint32_t h1 = static_cast<std::uint32_t>(head) + 1;
        for (std::size_t k = 0; k < all.size(); ++k)
            if (all[k].kind == EntityKind::Person && all[k].head_index1 == h1)
                add_valid(k);
    } else if (t.raw_tag >= 17 && t.raw_tag <= 20) {
        const RaidSquad* grp = look_police_group(a);
        // C (0x4C8520 case 17 / 19: the +0x88 group's head, then its +0x98 list; 18: the head
        // and the list): the former's squad of the target.
        std::uint32_t head1 = 0;
        if (t.raw_tag == 18) head1 = static_cast<std::uint32_t>(a) + 1;
        else if (t.raw_tag == 17) head1 = t.squad_index1;
        const PoliceSquad* fsq = head1 != 0 ? police_squads_.find(head1) : nullptr;
        if (grp) {
            for (const RaidSquadMember& m : grp->members)
                if (m.index1 != 0 && m.index1 <= all.size()) add_valid(m.index1 - 1);
        } else if (fsq) {
            add_valid(fsq->head_index1 - 1);
            for (const std::uint32_t m1 : fsq->members)
                if (m1 != 0 && m1 <= all.size()) add_valid(m1 - 1);
        } else {
            cand.push_back(a);   // no group: the target alone, untested
        }
    } else {
        cand.push_back(a);
    }
    if (cand.empty()) return;
    look_engage_one(i, cand[0]);
    std::size_t k = cand.size() > 1 ? 1 : 0;
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    for (std::size_t s = 0; s < all.size(); ++s) {
        if (all[s].kind != EntityKind::Person || all[s].head_index1 != me1)
            continue;
        look_engage(s, static_cast<std::uint32_t>(cand[k]) + 1);
        if (++k >= cand.size()) k = 0;
    }
}

// The kind-26 order 0x4CA5E0 / 0x4CA9D0 case 9 / 0x4CACE0 build: +0x1C =
// the target, +0x14..+0x19 = his position, +0x0C |= 2 (aggressive), set
// through Person_SetOrder 0x4C8A70 (the current order is abandoned).
void World::look_kill_order(std::size_t i, std::size_t target) {
    const Entity& t = entities_.all()[target];
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = kOrderAggressive;
    o.dest_col = t.fine_col;
    o.dest_row = t.fine_row;
    o.dest_sub_x = t.sub_x;
    o.dest_sub_y = t.sub_y;
    o.target_id = t.id;
    o.target_index1 = static_cast<std::uint32_t>(target) + 1;
    orders_.set_order(i, o);
    ++street_look_stats_.kill_orders;
    sim_log("look: id %u kill order on id %u (tag %u) at %u,%u",
            entities_.all()[i].id, t.id, t.raw_tag, t.fine_col, t.fine_row);
}

// 0x4CA5E0 (this = the head, a = the officer; or, from case 21, the dead
// man): no clear line to a → nothing. Armed (vt+0x148) and 5*(my men near
// me / 4) > the police near me (0x4C6600 / 0x4C6E00) → a kind-26 Kill on a
// unless the current order already is one; otherwise 0x4CB790, the flee.
void World::look_consider_attack(std::size_t i, std::size_t a) {
    const auto& all = entities_.all();
    if (i >= all.size() || a >= all.size()) return;
    const Entity& me = all[i];
    if (!look_los(me, all[a])) return;
    if (look_armed(i) &&
        5 * (look_gang_near(i, gang_code(me)) / 4) > look_police_near(i)) {
        const OrderQueue* q = orders_.queue(i);
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::KillPerson) return;
        look_kill_order(i, a);
        return;
    }
    look_flee_crew(i, a);
}

// 0x4CB790: the current order a GoTo with the no-distract bit (+0x100) →
// nothing. Otherwise the host GoTo (+0x0C |= 0x110: planned + no-distract)
// takes the current slot, and unless I ride (vt+0xA4) I flee from a
// (0x5DBF30) and so does every man on my staff (their vt+0xF8 = the same
// 0x5DBF30). The flee goal is the OrderSystem::start_flee (The one 0x5DBF30 port): its gates
// (already fleeing,
// 0x6064C0 inside a building), the 0x608010 / 0x608050 away direction, the
// preempting goal over the current order and the 960-fine-unit end
// (tick_choreography). For me it lands on the host just set; for my staff
// on their current orders, which resume when the run ends.
// Carry r11 (3.E): retail's host dest words stay 0 (v8 = v9 = 0, nothing in 0x4CB790
// fills them) and the GoTo exec's 0x100 phase-0 arm (0x4CB870) backs the man off 15
// cells once the flee goal pops (OrderSystem::flee_host_point_4CB870, keyed on kOrderFleeHost).
// A man aboard (vt+0xA4) keeps the old reduction: the host is aimed at his own cell, so it
// completes at once (no car decision for the arm).
void World::look_flee_crew(std::size_t i, std::size_t a) {
    const auto& all = entities_.all();
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) return;
    Order h;
    h.kind = OrderKind::GoTo;
    h.flags = static_cast<std::uint32_t>(kOrderPlanned | kOrderNoDistract);
    if (all[i].aboard) {
        h.dest_col = all[i].fine_col;
        h.dest_row = all[i].fine_row;
    } else {
        h.flags |= kOrderFleeHost;   // dest words 0 / 0 (v8 = v9 = 0)
        h.dest_col = 0;
        h.dest_row = 0;
    }
    orders_.set_order(i, h);
    if (all[i].aboard) return;   // vt+0xA4: riding → the host only
    if (orders_.start_flee(i, a, entities_, movement_, rng_.get())) ++street_look_stats_.flees;
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    for (std::size_t s = 0; s < all.size(); ++s) {
        const Entity& m = all[s];
        if (m.kind != EntityKind::Person || !m.alive || m.head_index1 != me1)
            continue;
        if (orders_.start_flee(s, a, entities_, movement_, rng_.get())) ++street_look_stats_.flees;
    }
    sim_log("look: id %u flees id %u with his crew", all[i].id, all[a].id);
}

// The bias byte the three leaves share (0x4CA9D0 / 0x4CABD0 / 0x4CACE0):
// current order GoTo / Patrol → 2, any other → 1, none → 0; aggressive
// (+0x0C bit 1) → -1; my resistance toward the other gang (0x5A4400 >
// 0x80) → +1; intelligence +0x80 > 0x20 → -1; then min(·, 3) on the BYTE —
// 0 - 1 wraps to 255 and clamps to 3, kept as read.
std::uint8_t World::look_order_bias(std::size_t i, int other_gang) const {
    const Entity& me = entities_.all()[i];
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    std::uint8_t v = 0;
    if (o) {
        v = (o->kind == OrderKind::GoTo || o->kind == OrderKind::Patrol) ? 2 : 1;
        if (o->flags & kOrderAggressive) --v;
    }
    if (other_gang >= 0 && other_gang < kMaxGangs) {
        const std::size_t h = static_cast<std::size_t>(other_gang);
        const int res = (static_cast<int>(me.attitude_hostility[h]) -
                         static_cast<int>(me.attitude_fear[h]) + 256) >> 1;
        if (static_cast<std::uint8_t>(res) > 0x80u) ++v;
    } else {
        // 0x5A4400 on gang 15 reads past the four-entry pair — the recode
        // takes the neutral 128 (no bump).
    }
    if (me.intelligence > 0x20u) --v;
    if (v > 3u) v = 3;
    return v;
}

// 0x4CA710(this, a2, a3 = 0, a4) — both 0x4C9A60 sites pass a3 = 0 (so v17
// / v18 = 3 never arise) and a4 = 0 (case 0 pushes its event byte, 0;
// case 21 pushes 0 — disasm 0x4CA4AF / 0x4CA4C7), so the leaves run their
// a3 = 0 arm. v15 = no officer watching me (0x4C6A10) or a2
// is attacking my gang. My state v4: a kind-26 current order → 0, else
// goal 3 → 0, 5 → 1, 6 → 3 (v16 = tailing a2), anything else 2 (no order
// → 2). His state v18: goal 3 → 0, 5 → 1, else 2.
void World::look_dispatch(std::size_t i, std::size_t a2, int event) {
    auto& all = entities_.all_mutable();
    if (i >= all.size() || a2 >= all.size()) return;
    const Entity& me = all[i];
    const Entity& him = all[a2];
    const int v7 = street_look_attack_gang(a2, nullptr);
    bool v15 = !look_police_watch(i);
    if (v7 != 15 && gang_code(me) == v7) v15 = true;
    std::uint8_t v4 = 2;
    bool v16 = false;
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o) {
        if (o->kind == OrderKind::KillPerson) {
            v4 = 0;   // kind 26, read before the goal
        } else {
            std::uint32_t gt1 = 0;
            const int goal = look_goal(i, &gt1);
            if (goal == 3) v4 = 0;
            else if (goal == 5) v4 = 1;
            else if (goal == 6) {
                v4 = 3;
                v16 = gt1 == a2 + 1;
            }
        }
    }
    std::uint8_t v18 = 2;
    {
        const int hg = look_goal(a2, nullptr);
        if (hg == 3) v18 = 0;
        else if (hg == 5) v18 = 1;
    }
    if (!v15) return;
    if (gang_code(him) == gang_code(me)) {
        // My own man: busy (v4 != 0) → vt+0x14C(AcquireTarget(0)).
        if (v4 != 0) look_engage(i, street_look_acquire(i));
        return;
    }
    const auto leaf_9d0 = [&]() {   // 0x4CA9D0(a2, a3 = event)
        const int v5 = street_look_attack_gang(a2, nullptr);
        if (gang_code(me) != 15 && v5 != 15 && v5 != -1) {
            TelegramRawEvent ev;   // Msg_Fight 0x480700 at a2
            ev.kind = TelegramKind::Fight;
            ev.reporter_index1 = static_cast<std::uint32_t>(i) + 1;
            ev.cell_c = all[a2].fine_col;
            ev.cell_r = all[a2].fine_row;
            telegram_feed_.push_raw(ev);
            ++street_look_stats_.fights;
        }
        const int hgang = gang_code(all[a2]);
        const std::uint8_t b = look_order_bias(i, hgang);
        const std::uint8_t v8 = static_cast<std::uint8_t>(
            look_gang_near(i, gang_code(all[i])) + 1 + b -
            look_gang_near(i, hgang));
        // a3 = event: 0 → engage at >= 4; 3/4 → engage at >= 3 else flee;
        // 9 → a kind-26 Kill. Only events 0 / 21 reach here (21 = default:
        // nothing).
        if (event == 0) {
            if (v8 >= 4u && look_armed(i)) look_engage(i, static_cast<std::uint32_t>(a2) + 1);
        } else if (event == 3 || event == 4) {
            // v8 >= 3 and vt+0x148 -> vt+0x14C(a2); else 0x40704F = 0x4CB790.
            if (v8 >= 3u && look_armed(i)) look_engage(i, static_cast<std::uint32_t>(a2) + 1);
            else look_flee_crew(i, a2);
        }
    };
    const auto leaf_bd0 = [&]() {   // 0x4CABD0(a3 = a2): a fleeing target
        const std::uint8_t b = look_order_bias(i, gang_code(all[a2]));
        int followers = 0;   // a2 +0x120: his follower count
        const std::uint32_t h1 = static_cast<std::uint32_t>(a2) + 1;
        for (const Entity& m : all)
            if (m.kind == EntityKind::Person && m.alive && m.head_index1 == h1)
                ++followers;
        const std::uint8_t r = static_cast<std::uint8_t>(
            b - (followers + 1) + look_gang_near(i, gang_code(all[i])) + 1);
        if (r >= 3u) {   // a kind-29 Tail on him (no aggressive bit)
            Order t;
            t.kind = OrderKind::TailPerson;
            t.target_id = all[a2].id;
            t.target_index1 = static_cast<std::uint32_t>(a2) + 1;
            orders_.set_order(i, t);
            ++street_look_stats_.tail_orders;
        }
    };
    const auto leaf_ce0 = [&]() {   // 0x4CACE0(a2): neither side fighting
        const int hgang = gang_code(all[a2]);
        const int lg = gang_code(all[i]);
        if (lg >= gang_slots() || hgang >= gang_slots() || static_cast<std::size_t>(lg) >= gangs_.size())
            return;
        // employer +0x4BB[his gang] > 1: cease-fire, aggression or war.
        if (gangs_[static_cast<std::size_t>(lg)].stance[static_cast<std::size_t>(hgang)] <= 1)
            return;
        const std::uint8_t b = look_order_bias(i, hgang);
        const std::uint8_t v = static_cast<std::uint8_t>(
            b - look_gang_near(i, hgang) + look_gang_near(i, lg) + 1);
        if (v >= 3u && look_armed(i)) look_kill_order(i, a2);
    };
    switch (v4) {
    case 0:   // I am fighting
        if (v18 == 0) leaf_9d0();
        else if (v18 == 1) leaf_bd0();
        return;
    case 2:   // I am about something else
        if (v18 == 0) leaf_9d0();
        else if (v18 == 2) leaf_ce0();
        return;
    case 3:   // I am tailing: only a fighter I am not tailing
        if (!v16 && v18 == 0) leaf_9d0();
        return;
    default:  // v4 == 1 (fleeing): nothing
        return;
    }
}

void World::debug_street_look_ring(std::size_t li) {
    street_look_index();
    if (li < entities_.size()) street_look_scan(li, true, 0, 0);
}

void World::debug_street_look_order_ended(const EndedOrder& eo) {
    street_look_index();
    street_look_order_ended(eo);
}

void World::debug_street_look_event(std::size_t ri, std::size_t sender,
                                    int event) {
    street_look_index();
    if (ri < entities_.size() && sender < entities_.size())
        street_look_event(ri, sender, static_cast<std::uint32_t>(sender) + 1,
                          event);
}

// The per-heavy-tick pass (the person brains' cadence; the base executor
// 0x5D2740 runs for every person each such tick).
void World::run_street_looks() {
    if (!grid_) return;
    // Carry r9: the civilians whose 0x5D2740 L505 step landed on a 16th this tick
    // (CivilianDirector::step_tick) play their slot now: vt+0x58 = 0x5A3C70.
    {
        auto& req = civilians_.base_play_requests();
        for (const std::uint32_t k : req) person_mail_drain(k);
        req.clear();
    }
    // Carry r10: the spies' and reporters' 16th steps (SpyPatrol::tick_one, ReporterPatrol::step_walker).
    for (auto* reqs : {&spies_.base_play_requests(), &reporters_.base_play_requests()}) {
        for (const std::uint32_t k : *reqs) person_mail_drain(k);
        reqs->clear();
    }
    auto& all = entities_.all_mutable();
    // (1) 0x6F84B0: a hood's death sends boss.vt+0x5C(dead, 21)
    // after clearing the dead man's threat slots. The recode's death sites
    // are spread over several systems, so the death is swept here on the
    // same tick (the reap_dead_weapons precedent).
    if (look_alive_prev_.size() < all.size()) {
        const std::size_t old = look_alive_prev_.size();
        look_alive_prev_.resize(all.size());
        for (std::size_t i = old; i < all.size(); ++i)
            look_alive_prev_[i] = all[i].alive ? 1 : 0;
    }
    std::vector<std::pair<std::size_t, std::size_t>> deaths;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        const std::uint8_t now = e.alive ? 1 : 0;
        if (look_alive_prev_[i] && !now && e.kind == EntityKind::Person) {
            // 0x6F84B0 f.266-f.280 (class 29; class 28's 0x4C7700 tail-calls it): each
            // slot man's vt+0x94(the dead man's gang), then the count is cleared. Class 31's die
            // (0x496FF0) and the others neither notify nor clear.
            if (e.raw_tag == 28 || e.raw_tag == 29) {
                const int dg = gang_code(e);
                for (unsigned k = 0; k < (e.threat_count & 3u); ++k) {
                    const std::uint32_t s1 = e.threat[k];
                    if (s1 != 0 && s1 <= all.size() && look_witness_class(all[s1 - 1], s1))
                        WitnessSystem::on_witness_cleared(all[s1 - 1], dg, gangs_);
                }
                e.threat_count = 0;
            }
            if (e.raw_tag == 29 && e.head_index1 != 0 && e.head_index1 <= all.size())
                deaths.push_back({e.head_index1 - 1, i});   // 0x6F84B0 L279: +0xBC
        }
        look_alive_prev_[i] = now;
    }
    // (2) the cooldown decay (0x5D2740), every person.
    for (Entity& e : all) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        for (std::uint8_t& c : all_gangs(e.seen_cooldown))
            if (c) --c;
    }
    street_look_index();
    for (const auto& [boss, dead] : deaths)
        street_look_event(boss, dead, 0, 21);
    // (3) 0x4E0A20: the lookers' cadences can change goals but do not
    // reassign staff. Index those links once, preserving ascending store
    // order. The attack query still reads each goal at the point of use.
    look_staff_.assign(all.size(), 0);
    look_staff_next_.resize(all.size());
    for (std::size_t i = all.size(); i-- > 0;) {
        const auto h = all[i].head_index1;
        if (all[i].kind != EntityKind::Person || !h || h > all.size()) continue;
        look_staff_next_[i] = look_staff_[h - 1];
        look_staff_[h - 1] = static_cast<std::uint32_t>(i + 1);
    }
    for (std::size_t i = 0; i < all.size(); ++i) street_look_one(i);
    look_staff_.clear();
}

void World::street_look_one(std::size_t i) {
    const DrawScope draw_scope(i, DrawSys::StreetLook);
    auto& all = entities_.all_mutable();
    Entity& e = all[i];
    if (e.kind != EntityKind::Person || !e.alive || e.custody) return;
    // The command's vt+0x4C tick is 0x6D7C80 (the base executor
    // 0x460AE0, then his lists' members), with no street look of its own.
    // Carry r9: the base executor 0x5D2740 for the command (class 30:
    // 0x460AE0 falls through to it) and for a gang-15 hood (0x6F22D0's LABEL_964 -> 0x405795 = the
    // base executor; retail also drains him at his goal arms, named here as the 16th update): ++(+0x44)
    // and, on a multiple of 16, vt+0x58 (the slot's play, vt+0x5C -> the base 0x5D6B70 for both).
    {
        const int bc = cls_at(all, i, gang_boss_index1_);
        // 0x75E0E0 checks the old value before returning to 0x5D2740.
        // This post-order pass runs once per person update, even on a skipped search.
        if (bc == 27) {
            ++e.look_tick;
            return;
        }
        if (bc == 30 || (bc == 29 && gang_code(e) == 15)) {
            if (((look_t(e) + 1) & 0xF) == 0) person_mail_drain(i);
            ++e.look_tick;
            return;
        }
    }
    if (!gang_class(all, i, gang_boss_index1_)) return;
    // 0x4C99D0 0x4C3DD0,485-493 and
    // 0x6F22D0 L521,559-561,623-624. Use the same goal-specific
    // drains for a free head, without an employer's street scan.
    const bool assigned = gang_code(e) != 15;
    // Carry r11 (3.A / 3.C): the top goal (the shadow) picks the cadence. A head (class 28, a
    // class 31) runs the hood's 0x6F22D0 arms himself (0x4C3DD0's default; 0x496DF0 f.33-f.35 for a
    // class 31 in a crew), his pick going to his OWN vt+0x5C = 0x4C9A60 case 0 (f.546 / f.610).
    // `bsteps` = how many +0x44 steps the update makes in all (goal 1 and goal 12: the arm's own
    // ++ and the base executor's), so the base executor's 16th-update tests read the final value.
    const int top = look_goal(i, nullptr);
    const bool is_head = cls_at(all, i, gang_boss_index1_) == 28 || cls_at(all, i, gang_boss_index1_) == 31;
    const bool own_cadence = is_head && !e.aboard && (top == 0 || top == 1 || top == 2 || top == 12);
    const int bsteps = (!fix_original_bugs_ && is_head && !e.aboard && (top == 0 || top == 1 || top == 12)) ? 2 : 1;
    // 4DCC30-UPKEEP (round 9): 0x5D2740 steps +0x44 and, when the new
    // value & 0xF is 0 (every 16th update), calls vt+0xA0 before the goal switch. For a class
    // 28 / 31 that is 0x4DCC30 (the hood's 0x6F9A20 is a nullsub). Its no-holder arm:
    // no +0x68 (marker1, or a meeting on it, 0x6DA6D0 L774), bit 0x80 (arrested), +0xA4 == 0
    // (escort_officer / held_by1) and on neither police list (city+0x29C +0xB8, city+0x2A0
    // +0xF8: the recode's custody, skipped above) -> the release (release_no_holder_4DCC30).
    // A class 28 / 31 steps +0x44 once in every branch below (aboard, shooting, tailing,
    // raw_tag != 29), so the test reads the value the step will give. A man with a held
    // object (+0x68, marker1) takes the held-object arm (round 12, FG.22).
    if (const int c = cls_at(all, i, gang_boss_index1_);
        assigned && (c == 28 || c == 31) && ((look_t(e) + bsteps) & 0xF) == 0) {
        if (e.marker1 != 0) {
            orders_.held_object_4DCC30(i, movement_, entities_);
        } else if (e.arrested && e.escort_officer == 0 && e.held_by1 == 0) {
            const auto i1 = static_cast<std::uint32_t>(i) + 1;
            bool on_meeting = false;
            for (const Meeting& m : meetings_.meetings())
                if (m.host_index1 == i1 ||
                    std::find(m.en_route.begin(), m.en_route.end(), i1) != m.en_route.end() ||
                    std::find(m.arrived.begin(), m.arrived.end(), i1) != m.arrived.end())
                    on_meeting = true;
            if (!on_meeting) {
                orders_.release_no_holder_4DCC30(i, movement_, entities_);
                sim_log("upkeep: #%zu held with no holder, let go at his 16th update (0x4DCC30)", i);
            }
        }
    }
    // The head's drain points (0x4C3DD0): the returning-home leg (+0x150 bit 0, @0x4C3EA6:
    // every update, vt+0x58 then the rest of the update is skipped) and 0x5D2740 (the
    // 16th update after vt+0xA0: the upkeep above).
    const int mc = cls_at(all, i, gang_boss_index1_);
    if (mc == 28 || mc == 31) {
        const OrderQueue* hq = orders_.queue(i);
        const Order* ho = hq ? hq->current() : nullptr;
        if ((ho && ho->kind == OrderKind::ReturnToBase) ||
            (!own_cadence && ((look_t(e) + bsteps) & 0xF) == 0))
            person_mail_drain(i);   // (an own-cadence head drains at the end of his arm, below)
    }
    if (e.aboard) {
        // Goal 10, vehicle mode 2 (0x6F22D0): ++(+0x44); the 32nd vt+0x48 prune (LookNow
        // with the top 10 scans nothing); (+0x44 + 8) & 0xF vt+0x58 on the stepped value. The pre-r11
        // code skipped the prune and tested the drain on the value before the step.
        ++e.look_tick;
        if ((look_t(e) & 0x1F) == 0) street_look_prune(i);
        if (((look_t(e) + 8) & 0xF) == 0) person_mail_drain(i);
        return;
    }
    // Carry r10 (goal 12): a hood with a Stop-12 on top of his stack (Slot::stop12: the holders' /
    // crew Stop, 0x565790) runs 0x6F22D0 case 0xC, mode 0: ++(+0x44); on the 32nd the
    // vt+0x48 prune and nothing else (the top goal 12 is the LookNow switch's default); at
    // (+0x44 + 8) & 0xF vt+0x58; then the base executor's step and 16th-update drain (LABEL_964).
    // No ring look, no acquire, no hand-off to the head (the goal-1 / goal-2 arms' business).
    if (top == 12) {   // carry r11: heads too (0x4C3DD0 case 12 -> the hood executor, LABEL_7)
        ++e.look_tick;
        if ((look_t(e) & 0x1F) == 0) street_look_prune(i);
        if (((look_t(e) + 8) & 0xF) == 0) person_mail_drain(i);
        if (!fix_original_bugs_) ++e.look_tick;
        if ((look_t(e) & 0xF) == 0) person_mail_drain(i);
        return;
    }
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    const bool shoot = top == 3;
    if (shoot) {   // goal 3: ++(+0x44) (0x6F22D0)
        ++e.look_tick;
        // 0x6F22D0 tests the top goal's +8 under either host.
        if ((o->kind == OrderKind::Shoot || orders_.kill_shoot_goal(i)) && (look_t(e) & 7) == 0)
            street_shoot_retarget(i);
        return;
    }
    if (top == 6) {
        // Goal 6 (0x6F22D0 @0x6F590A / 0x4C3DD0 @0x4C402B): tick % 12.
        if (assigned && look_t(e) % 12 == 0) street_look_scan(i, true, 0, 0);
        // 0x6F22D0 L3674 / 0x4C3DD0 @0x4C4056: goal 6's (tick + 8) & 0xF vt+0x58.
        if (((look_t(e) + 8) & 0xF) == 0) person_mail_drain(i);
        ++e.look_tick;
        return;
    }
    if (top != 0 && top != 1 && top != 2) {
        // Goals 4 / 5 / 8 / 9 / 11 / 13 / 15: 0x6F22D0 has no look arm for them (flee, throw, burn and
        // the bout go to the base executor, LABEL_964): the base step, and its 16th-update drain.
        ++e.look_tick;
        if (e.raw_tag == 29 && (look_t(e) & 0xF) == 0) person_mail_drain(i);
        return;
    }
    int dx = 0, dy = 0;
    std::uint32_t pick = 0;
    bool drain8 = false, drain_base = false;   // The hood's vt+0x58 points, played after the pick
    if (top == 2 && movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0)) {
        // Goal 2: ((tick + 16) & 31) == 0 → look-ahead along
        // goal+8/+9; (tick & 63) == 0 → AcquireTarget(0); the base
        // executor's +1 follows (sub_405795).
        if (assigned && ((look_t(e) + 16) & 31) == 0) street_look_scan(i, false, dx, dy);
        if (assigned && (look_t(e) & 63) == 0) pick = street_look_acquire(i);
        // 0x6F22D0 L624 (goal 2): (tick + 8) & 0xF vt+0x58 after the pick (the hood's
        // slot); the base executor's step and its 16th-update drain (0x5D2740) follow.
        drain8 = ((look_t(e) + 8) & 0xF) == 0;
        ++e.look_tick;
        drain_base = (look_t(e) & 0xF) == 0;
    } else {
        // Goal 1: ++tick; & 31 → ring; & 63 → AcquireTarget;
        // the unchanged Stop goal falls to LABEL_964 → the base
        // executor's own ++ (0x5D2740 L505): +2 per person tick, kept.
        ++e.look_tick;
        if (assigned && (look_t(e) & 31) == 0) street_look_scan(i, true, 0, 0);
        if (assigned && (look_t(e) & 63) == 0) pick = street_look_acquire(i);
        // 0x6F22D0 L561 (goal 1): (tick + 8) & 0xF vt+0x58 after the pick, then the base
        // executor's step and 16th-update drain (0x5D2740).
        drain8 = ((look_t(e) + 8) & 0xF) == 0;
        if (!fix_original_bugs_) ++e.look_tick;
        drain_base = (look_t(e) & 0xF) == 0;
    }
    // A tag-29 hood hands the pick to his boss: boss.vt+0x5C(pick, 0)
    // (the sender slot carries the threat).
    if (pick != 0 && e.raw_tag == 29) {
        if (e.head_index1 != 0 && e.head_index1 <= all.size())
            street_look_event(e.head_index1 - 1, pick - 1, pick, 0);   // +0xBC
    } else if (pick != 0) {
        street_look_event(i, pick - 1, pick, 0);   // a head: his own vt+0x5C (0x6F22D0 f.546 / f.610)
    }
    if (drain8) person_mail_drain(i);
    if (drain_base) person_mail_drain(i);

}

}  // namespace goc::core
