// Goal 13, the close-combat exchange. The phase
// machine is 0x5D2740 the hood arm 0x6F22D0 case 0xD
// (L4001), the notifies 13/17/18/19 the interact 0x5D6B70, the starters 0x4E0C90
// (group brawl), 0x4E0620 (a gang person's vt+0xA8), 0x5DE3B0 (everyone else's)
// and the re-target 0x4E1260. It runs whenever the Cart and hit tables are loaded
// (bout_ready); without them bouts_ stays empty and tick_bouts never draws.
//
// Nothing here kills: the goal end only copies the outcome into p+0x64 bits
// 20-21 (Entity::beaten). A downed loser gets up and walks away.
#include <algorithm>
#include <cstdlib>
#include <functional>
#include <memory>

#include "core/entity/person_arms.h"
#include "core/entity/person_class.h"
#include "core/fire/fire_system.h"
#include "core/move/civilian_route.h"
#include "core/orders/order_system.h"
#include "core/police/police_squad.h"

namespace goc::core {
namespace {

using namespace bout_word;

// The recode's life-state read of the 0x38000000 mask at 0x5D2740 L2716: dead,
// burning, in custody and off the map all end the fight on the survivor's side.
// Stage 3: the mask carries no +0x84 bit 0x80, so a command the
// raid holds standing (arrested, no escort) still fights; the escorted man is frozen.
bool fighter_valid(const std::vector<Entity>& all, std::uint32_t index1) {
    if (index1 == 0 || index1 > all.size()) return false;
    const Entity& e = all[index1 - 1];
    return e.kind == EntityKind::Person && e.on_map() && (!e.arrested || e.held_standing) &&
           !e.burning;
}

// The classes whose vtables carry the gang-person slots (vt+0x80
// 0x6F65C0, vt+0xA8 0x4E0620, the 0x6F22D0 goal-13 arm). The command object (class
// 30, vtable off_781428) has the base person's: vt+0xA8 0x5DE3B0, vt+0x80 0x5D7110.
bool hood_class(const Entity& e, std::uint32_t index1, const GangCommands* cmd) {
    return field_class(person_class(e, index1, cmd));
}

// (carry r5): retail has NO cap on a record (0x5D2740 case 0xD keeps no per-record counter;
// the only increment is ++person+0x44, the update counter at f.2711 @0x5D542C-@0x5D5438). The recode's
// own 2048-update bound is gone; `age` stays as a saturating diagnostic nothing in the sim reads.

// A / D: a policeman (17-20) is never in goal 13 in retail (his vt+0xA8 never takes it:
// 0x51B5C0 / 0x429A30 answer through the squad object, part D, bout_target_reacts), so no
// retail path leaves him in phase 7 with nobody. The pop at phase 7 below stays only as a guard
// for a record no recode path makes any more.
bool police_class(int cls) { return cls >= 17 && cls <= 20; }

// B: 0x6F65C0 (vt+0x80 of classes 28 / 29 / 31) f.22-f.25: with a top goal other than
// Shoot, `if (+0xC4 == +0x58) +0x58 := (+0x64 & 0x40000) ? 7 : 0`. +0x64 bit 18 has no writer
// in the corpus (spec B), so the 7 arm is never taken. Every goal-13 exit ends in a
// vt+0x80 (notify 19 0x5D6B70 f.100-f.102, LABEL_706 f.3647-f.3651, the hood-arm pop 0x6F22D0
// f.4016-f.4019, 0x5DE580's own after its Stop push), so a hood whose weapon equals the set is
// put back there; any other set stays on him.
void hood_vt80_putback(Entity& e, int cls) {
    if (field_class(cls) && e.weapon == e.anim_set) e.anim_set = 0;
}

// B: 0x5E0670, the Stop goal's end (0x5D2740 case 1 @0x5D29B3) f.24-f.45: action 20 / 19 or any set but 8 ->
// `+0x58 := (+0x64 & 0x40000) ? 7 : 0` (bit 18: no writer, so 0), frame 0, then vt+0x80. Set 8 (the paper idle
// 0x5E0560) with an action other than 10 does NOT pop (f.47-f.63: action := 10, frame 0, the Stop stays and the
// update goes on); with action 10 (f.35-f.46) it pops like the rest.
bool stop_end_pops(const Entity& e) {
    return e.action == 20 || e.action == 19 || e.anim_set != 8 || e.action == 10;
}
void stop_end_reset_set(Entity& e) {
    if (stop_end_pops(e)) e.anim_set = 0;
}

// Carry r16: 0x5E0560, the Stop goal's idle pick (0x405998; 05E/005E0560.txt, called by 0x5D2740 case 1 at frame 0
// when the stop is not over), for every action but 20 / 19: set 8 (the paper idle): action 6 -> 7; else rand(0x2CA) & 7
// non-zero -> 8, and 7 when it was not 7; zero keeps it. Else by the sprite variant +0x60 (the row's low two bits):
// 0: rand(0x2CB) & 0x3F, 0 -> 4 when id +0x40 & 3 == 0 else 5, 1..9 -> 5, 10+ -> 2; 3: +0x64 bit 0 (the kerb wait) -> 2, else
// action 6 and set 8; 1 / 2: rand(0x2CC) & 0x3F, 0 -> 5, else 2. Then +0x59 := 0x4084C2(set, action) and the frame is
// zeroed when the new row is not longer than it. The draws are the stream's next_u32.
void bout_idle_pick(Entity& e, IRng& rng, const BoutTables& t) {
    if (e.action == 20 || e.action == 19) return;
    const std::uint8_t orig = e.action;
    const int variant = e.sprite_row & 3;
    if (e.anim_set == 8) {
        if (orig == 6) {
            e.action = 7;
        } else if ((rng.next_u32() & 7u) != 0) {
            e.action = 8;
            if (orig != 7) e.action = 7;
        }
    } else if (variant == 0) {
        const std::uint32_t r = rng.next_u32() & 0x3Fu;
        if (r == 0) e.action = (e.id & 3u) != 0 ? 5 : 4;
        else e.action = r >= 10 ? 2 : 5;
    } else if (variant == 3) {
        if (e.walk_bits & Entity::kWalkKerb) {
            e.action = 2;
        } else {
            e.action = 6;
            e.anim_set = 8;
        }
    } else {
        e.action = (rng.next_u32() & 0x3Fu) != 0 ? 2 : 5;
    }
    if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
    const int n = bout_anim_frames(t, e.anim_id, e.facing);
    if (n <= e.frame) e.frame = 0;
}

// Recode-only phase: the Stop goal 0x5DE580 pushes while the loser gets up.
constexpr std::uint8_t kBoutRecover = 9;
// Recode-only phase (carry r14): the walk 0x466240 arm 2 pushed UNDER goal 13 (0x405461 after 0x4030D5
// popped the 13), left on top when the 13 pops: a record with no goal 13 whose top is a walk goal.
constexpr std::uint8_t kBoutWalkBack = 10;

// The vt+0x80 a walk goal gets when it becomes the top goal (pushed, or exposed by the pop of the goal
// over it): 0x5D7110 case 2 with +0x64 bit 0 clear, which nothing in the recode sets: action :=
// the goal's +16 (0), the row 0x4084C2(set, 0), the facing = 0x5D7A50 case 2's table at the goal's
// direction (+8, +9), then the frame wraps to the new row's count (`n <= frame` -> frame % n), NOT reset.
// 0x565120,188-190 writes the goal's own +8/+9 once.
void bout_walk_vt80(Entity& e, BoutRecord& r, const MovementSystem& movement, const BoutTables& t, int dx,
                    int dy) {
    // (carry r16): the zone byte +0x6C picks the speed byte. A boulevard / median cell (54 / 37 / 38)
    // forces the goal to Run (+16 := 1) and sets the person's +0x64 bit 1 when it is not 1 already; any other zone
    // with bit 1 set returns it to Walk (+16 := 0) and clears the bit.
    const int zone = movement.zone_at(e.fine_col, e.fine_row);
    if (zone == 54 || zone == 37 || zone == 38) {
        if (!r.goal_run) {
            r.goal_run = true;
            e.walk_bits |= Entity::kWalkRun;
        }
    } else if (e.walk_bits & Entity::kWalkRun) {
        r.goal_run = false;
        e.walk_bits = static_cast<std::uint8_t>(e.walk_bits & ~Entity::kWalkRun);
    }
    // L127: with the kerb bit (+0x64 bit 0) clear the goal's row and facing are applied here; with it set (a walk
    // exposed by a kerb Stop's pop) the walk's own head applies them on its next update (L573).
    if (!(e.walk_bits & Entity::kWalkKerb)) {
        e.action = r.goal_run ? 1 : 0;   // the goal's +16 (0x5D7110 case 2 L126)
        if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, e.action);
        e.facing = MovementSystem::facing_from_delta(dx, dy);
        r.flip = MovementSystem::flip_from_delta(dx, dy);
    }
    const int n = bout_anim_frames(t, e.anim_id, e.facing);
    if (n > 0 && n <= e.frame) e.frame = static_cast<std::uint8_t>(e.frame % n);
}
void bout_walk_vt80(Entity& e, BoutRecord& r, const MovementSystem& movement, const BoutTables& t) {
    bout_walk_vt80(e, r, movement, t, r.gx, r.gy);
}

// Loads `g` (absolute world px) as the current walk goal: the px left from where he stands.
void bout_load_leg(const Entity& e, BoutRecord& r, const BoutRecord::WalkLeg& g) {
    r.goal_run = false;   // a router goal is pushed with the walk speed byte 0 (0x407068 a3 = 0)
    const int px = 96 * static_cast<int>(e.fine_col) + e.sub_x;
    const int py = 96 * static_cast<int>(e.fine_row) + e.sub_y;
    r.step_x = static_cast<std::int16_t>(g.x - px);
    r.step_y = static_cast<std::int16_t>(g.y - py);
    r.gx = g.gx;
    r.gy = g.gy;
    if (!r.gx && !r.gy) r.set_step_direction();   // pre-v298 pending leg
}

// 0x407068 -> 0x564060 from (ax, ay) to (bx, by) in world px: the goals in walk order. Street positions:
// MovementSystem::route_goals is the 0x5642C0 route (a same-cell pair is 0x565120's L: the smaller axis
// first, an axis with no distance pushes none); with no grid the 0x565120 rule alone (leg_goals).
// Carry r15: the building arms (0x4080C6 / 0x4065F0 door scan) run in route_goals through CivilianRouteArms.
// REDUCTION (named): the router's own salted crawler rolls are hashes (MovementSystem::route_goals).
std::vector<BoutRecord::WalkLeg> bout_router(const MovementSystem& movement, const CivilianDirector* civ,
                                             IRng& rng, std::size_t who, int ax, int ay, int bx, int by) {
    std::vector<BoutRecord::WalkLeg> out;
    if (ax == bx && ay == by) return out;   // 0x564060: equal points -> 0x4041E7 pushes no goal
    std::vector<MovementSystem::WorldGoal> g;
    std::unique_ptr<CivilianRouteArms> arms;
    if (civ) arms = std::make_unique<CivilianRouteArms>(*civ, movement);
    if (!movement.route_goals(who, ax / 96, ay / 96, ax % 96, ay % 96, bx / 96, by / 96, bx % 96,
                              by % 96, 0, g, arms.get(), &rng))
        g = movement.leg_goals(ax / 96, ay / 96, ax % 96, ay % 96, bx / 96, by / 96, bx % 96, by % 96);
    for (const MovementSystem::WorldGoal& w : g)
        out.push_back({w.x, w.y, static_cast<std::int8_t>(w.gx), static_cast<std::int8_t>(w.gy)});
    return out;
}
// The walk back 0x466240 arm 2 pushed UNDER goal 13 (0x405461 after 0x4030D5) becomes the top goal: the
// record turns into a goal-13-less walk (kBoutWalkBack) in place, and vt+0x80 (0x296, the put-back slot,
// 0x5D7110 case 2) runs on it. Used when the 13 pops (bout_pop) and when the beaten Stop over it ends
// (bout_stop_step: 0x5E0670's vt+0x80 exposes the walk).
void bout_start_walk_back(BoutRecord& live, Entity& e, int cls, IRng& rng, const MovementSystem& movement,
                          const BoutTables& t) {
    std::vector<BoutRecord::WalkLeg> legs = std::move(live.back);
    BoutRecord r;
    r.self = live.self;
    r.phase = kBoutWalkBack;
    r.word = live.word;
    r.walk_live = true;
    r.age = live.age;
    r.flip = live.flip;
    r.legs.assign(legs.begin() + 1, legs.end());
    bout_load_leg(e, r, legs.front());
    live = r;
    (void)rng.next_u32();   // 0x296
    hood_vt80_putback(e, cls);
    bout_walk_vt80(e, live, movement, t);
}

// Phase 7's approach (0x5D2740): 4 px a person update, stopping 10 px
// out. The same stride is used for 0x466240's walk goal, whose real stride is
// the walk row's (the mover's), which a pinned fighter does not run: reduction.
constexpr int kBoutStride = 4;
constexpr int kBoutReach = 10;

// bout_add_px, unless the step would take him off a cell he can walk onto one
// nobody can (or off the map). Retail's steps carry no such test: phase 7 adds
// its step raw (0x5D2740: the add, 0x609A00's carry, the two cells'
// leave / enter hooks), and the walk goal 2 that 0x466240 pushes was not read.
// A recode walker cannot leave such a cell again, so the step is refused: the
// recode's choice. False = he did not move.
bool bout_step(Entity& e, int sx, int sy, const MovementSystem& movement) {
    if (sx == 0 && sy == 0) return true;
    int x = 96 * static_cast<int>(e.fine_col) + e.sub_x + sx;
    int y = 96 * static_cast<int>(e.fine_row) + e.sub_y + sy;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    const int c = x / 96, r = y / 96;
    if ((c != e.fine_col || r != e.fine_row) && movement.walkable(e.fine_col, e.fine_row) &&
        !movement.walkable(c, r))
        return false;
    bout_add_px(e, sx, sy);
    return true;
}

}  // namespace

BoutRecord* OrderSystem::bout_of(std::size_t i) {
    auto it = std::lower_bound(
        bouts_.begin(), bouts_.end(), static_cast<std::uint32_t>(i),
        [](const BoutRecord& r, std::uint32_t k) { return r.self < k; });
    return it != bouts_.end() && it->self == i ? &*it : nullptr;
}
const BoutRecord* OrderSystem::bout_of(std::size_t i) const {
    return const_cast<OrderSystem*>(this)->bout_of(i);
}

// vt+0xB0 0x5DE500: is the top goal 13? (The walk goal on top hides it.)
bool OrderSystem::in_close_combat(std::size_t i) const {
    const BoutRecord* r = bout_of(i);
    return r && r->phase != kBoutRecover && r->top_is_13();
}

// No hand while goal 13 / its walk is on top; the get-up Stop shows it again.
bool OrderSystem::bout_covers_stop(std::size_t i) const {
    const BoutRecord* r = bout_of(i);
    return r && r->phase != kBoutRecover && !r->stop_over;
}

bool OrderSystem::bout_holds_orders(std::size_t i) const {
    const BoutRecord* r = bout_of(i);
    return r && (r->phase != kBoutRecover || r->cart_row != 0);
}

BoutTables OrderSystem::bout_tables(const MovementSystem& m) const {
    BoutTables t;
    t.cart = world_.cart;
    t.hit = world_.combat;
    t.actions = m.actions();
    t.shapes = m.anim_shapes().empty() ? nullptr : &m.anim_shapes();
    return t;
}

// vt+0x80 with goal 13 on top: the hood slot 0x6F65C0, then 0x5D7110 case 0xD
// (05D/005D7110.txt). One draw each call (0x296). In phase 7 with
// an opponent he runs (action 1) in a set picked by class: police and F.B.I. their
// weapon byte +0x73; a hood set 0 when +0xB8 bit 1 is set (his last order ended,
// 0x4C5D70), else 11 when Fists <= Knives or she is a woman (+0x28 bit 0), else
// rng(0x297) between 5 and 4; anyone else 0. Otherwise he stands, frame 0.
// d.1: 0x5D7110 L356 / L371 end with 0x5D7A50(goal 13), whose case 0xD (f.62-f.66)
// faces the goal's opponent (0x5D7FA0 on his +4) when there is one: every refresh turns him
// to the opponent, except phase 7 with nobody. Not modelled: the 0x296 draw's clear of +0x64
// bit 7 (no reader found, d.2) and set 7 for +0x64 bit 18 (no writer found).
void OrderSystem::bout_refresh(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    BoutRecord* r = bout_of(i);
    if (!r || i >= all.size()) return;
    Entity& e = all[i];
    (void)rng.next_u32();   // 0x296
    const int cls = person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    if (field_class(cls) && e.weapon == e.anim_set) e.anim_set = 0;   // 0x6F65C0
    e.frame = 0;
    if (r->phase == 7 && r->opp1 != 0) {
        e.action = 1;
        // 0x5D7110 L315 switches on the class byte: the command (30) takes the
        // default arm, set 0.
        switch (cls) {
            case 17: case 18: case 19: case 20:
                e.anim_set = e.police_stats[3];
                break;
            case 28: case 29: case 31:
                e.anim_set = bout_hood_set(e, rng);
                break;
            default:
                e.anim_set = 0;
                break;
        }
    } else {
        e.action = 2;
    }
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, e.action);
    if (r->opp1 != 0 && r->opp1 <= all.size()) {
        const Entity& o = all[r->opp1 - 1];
        bout_face_point(e, *r, 96 * o.fine_col + o.sub_x, 96 * o.fine_row + o.sub_y);
    }
}

// The goal record's ctor + push, then the starter's vt+0x80. The word's facing is
// the STARTER's (0x4E0C90 writes esi's facing into every follower's record too,
// @0x4E1124). The stamina is full: 0x5DE3B0 sets it, and phase 7 does for the first
// arriver; the capture reads 15 on both sides at every first pick.
void OrderSystem::bout_push(std::size_t i, std::uint32_t opp1, int word_facing,
                            MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (i >= all.size() || bout_of(i)) return;
    BoutRecord r;
    r.self = static_cast<std::uint32_t>(i);
    r.opp1 = opp1;
    r.phase = 7;
    r.word = with_facing(kStaminaMask, word_facing);
    // B: no goal-13 exit writes +0x58 (0x5D7110 case 0xD is the bout's only writer):
    // the fighting set stays on him until 0x6F65C0's put-back or his next Stop end 0x5E0670.
    movement.cancel_goto(i);   // 0x407FD1: the stack clears under the new goal
    if (Slot* s = slot_for(i)) s->leg_active = false;
    movement.set_pinned(i, true);
    auto it = std::lower_bound(
        bouts_.begin(), bouts_.end(), r.self,
        [](const BoutRecord& a, std::uint32_t k) { return a.self < k; });
    bouts_.insert(it, r);
    bout_refresh(i, movement, rng);
}

// The goal's pop: the mover has him back, the order underneath resumes.
// (lane choices, PT7.1): the pop writes no +0x58 (0x5D2740 case 0xD and
// the notify-19 handler 0x5D6B70 store no byte at +0x58), so the set
// the bout's refresh picked (0x5D7110: 11 / 5 / 4 for a hood, the weapon byte for
// a policeman) stays on him: a hood who fought in set 4 / 5 walks on with the bat / club
// anims (3 / 4, 10 / 11, 19 / 20) until a later writer clears it - his next bout refresh
// or throw (0x6F65C0's `+0xC4 == +0x58 -> 0 / 7`, bout_refresh / throw_start) or a shoot
// goal's end (0x6F22D0 L1017 / L1030). The recode used to put the prior set back here.
void OrderSystem::bout_erase(std::size_t i, MovementSystem& movement) {
    BoutRecord* r = bout_of(i);
    if (!r) return;
    movement.set_pinned(i, false);
    bouts_.erase(bouts_.begin() + (r - bouts_.data()));
}

bool OrderSystem::end_bout_at_reset(std::size_t i, MovementSystem& movement) {
    if (!bout_of(i)) return false;
    bout_erase(i, movement);
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return true;
    Entity& e = all[i];
    e.action = 2;
    e.frame = 0;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
    return true;
}

// A person whose goal pops with no notify 19 (re-target failed, the opponent gone,
// the cap). Retail refreshes him after the pop (vt+0x80, one draw), and on the
// re-target path before it too, where 0x5D7110 case 0xD stands him (action 2,
// frame 0): there is no get-up row on this path. The capture's one sample still
// read action 23 frame 9 at his next order exec two ticks later, which that reading
// does not explain. The recode has no later goal refresh, so he stands
// here on every path.
void OrderSystem::bout_pop(std::size_t i, MovementSystem& movement, IRng& rng) {
    BoutRecord* live = bout_of(i);
    if (!live) return;
    auto& all = world_.store->all_mutable();
    if (live->phase != kBoutWalkBack && !live->back.empty() && i < all.size()) {
        // 0x466240 arm 2 pushed the walk back UNDER goal 13 (0x405461): the 13 pops and the walk back is
        // the top goal; vt+0x80 (0x296, the put-back slot, 0x5D7110 case 2) runs on it. The record
        // stays as a goal-13-less walk (kBoutWalkBack, pinned) until the walk is over.
        bout_start_walk_back(*live, all[i], person_class(all[i], static_cast<std::uint32_t>(i) + 1, world_.gang_command),
                             rng, movement, bout_tables(movement));
        return;
    }
    bout_erase(i, movement);
    (void)rng.next_u32();   // 0x296, the refresh after the pop
    if (i >= all.size()) return;
    Entity& e = all[i];
    hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
    e.action = 2;
    e.frame = 0;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
}

// vt+0xB8. A class 28 / 31 runs 0x4E1C90 (04E/004E1C90.txt): 0x40187F = 0x5DE580 on himself, then
// vt+0xB8 on each man of his +0x114 list (guard +0x130, iterator +0x11C); everyone else 0x5DE580.
// a.4. The +0x114 list is the roster link (roster_staff, G).
void OrderSystem::bout_beaten_react(std::size_t i, MovementSystem& movement, IRng& rng, int depth) {
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return;
    bout_react_5de580(i, movement, rng);
    const std::uint32_t i1 = static_cast<std::uint32_t>(i) + 1;
    const int cls = person_class(all[i], i1, world_.gang_command);
    if ((cls != 28 && cls != 31) || depth > 2) return;
    for (const std::uint32_t m1 : roster_staff(all, i1))
        if (m1 != i1) bout_beaten_react(m1 - 1, movement, rng, depth + 1);
}

// 0x5DE580: the beaten person's reaction. Bits +0x64 20-21 (Entity::beaten) 0 read the action
// (20 / 17 / 21 -> 1; 19 / 22 / 23 / 28 / 18 -> 2, f.32-f.46); 1 = knees: action 20, the Stop
// 0x565C30(0, frames + 32 + (rng(0x2C8) & 0x1F)), vt+0x80, action 20 again (f.49-f.69); 2 = down:
// action 19, 0x565C30(0, frames + 64 + (rng(0x2C9) & 0x3F)), vt+0x80, action 19 again (f.71-f.90);
// then frame 0, bits := 3 (f.92-f.95), so a second call does nothing. A: the Stop's count
// is retail's signed 16-bit +8 (no clamp); pushed onto a live goal 13 it sits ON TOP of it
// (stop_over: the 0x4E1C90 cascade onto a man still fighting), else it is the man's only goal
// record (phase kBoutRecover: every other caller pops goal 13 first).
void OrderSystem::bout_react_5de580(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return;
    Entity& e = all[i];
    if (e.beaten == 0) {
        const int a = e.action;
        if (a == 20 || a == 17 || a == 21) e.beaten = 1;
        else if (a == 19 || a == 22 || a == 23 || a == 28 || a == 18) e.beaten = 2;
    }
    if (e.beaten != 1 && e.beaten != 2) return;
    const BoutTables t = bout_tables(movement);
    const bool knees = e.beaten == 1;
    e.action = knees ? 20 : 19;
    if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
    const int frames = bout_anim_frames(t, e.anim_id, e.facing);
    const int wait = knees ? static_cast<int>(rng.next_u32() & 0x1Fu) + frames + 32
                           : static_cast<int>(rng.next_u32() & 0x3Fu) + frames + 64;
    (void)rng.next_u32();   // 0x296: its own vt+0x80, after the Stop is pushed
    hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
    if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
    e.frame = 0;
    e.beaten = 3;
    if (BoutRecord* live = bout_of(i); live && live->phase != kBoutRecover) {
        // 0x5DE580 L65/87 pushes, 0x565C30 links to the
        // previous top. Preserve its exact count, including zero.
        if (live->park && live->park_left < 0) live->park_left = live->stop_count;
        live->stop_over = true;
        live->stop_count = static_cast<std::int16_t>(wait);
        movement.set_pinned(i, true);
        return;
    }
    BoutRecord r;
    r.self = static_cast<std::uint32_t>(i);
    r.phase = kBoutRecover;
    r.stop_count = static_cast<std::int16_t>(wait);
    r.cart_row = 1;   // the Stop goal holds the order
    if (const BoutRecord* old = bout_of(i)) {
        r.back = old->back;   // the walk back under a Stop stays under the new Stop (carry r15)
        bouts_.erase(bouts_.begin() + (old - bouts_.data()));
    }
    movement.set_pinned(i, true);
    auto it = std::lower_bound(
        bouts_.begin(), bouts_.end(), r.self,
        [](const BoutRecord& a, std::uint32_t k) { return a.self < k; });
    bouts_.insert(it, r);
}

// 0x5D2740 case 1 also runs for an ordinary meeting Stop.
void OrderSystem::meeting_idle_step(Entity& e, MovementSystem& movement, IRng& rng) {
    const BoutTables t = bout_tables(movement);
    if (e.frame == 0) bout_idle_pick(e, rng, t);
    const int frame = e.frame + tick_scale_;
    e.frame = frame < bout_anim_frames(t, e.anim_id, e.facing) ?
        static_cast<std::uint8_t>(frame) : 0;
}

// a: the Stop goal's update, 0x5D2740 case 1 (05D/005D2740.txt, @0x5D2990-
// @0x5D2A92), in its order: at frame 0 (+0x0F), mode 0 with count <= 0 -> the end 0x5E0670
// (0x4023C9) and nothing more this update; at frame 0 otherwise 0x5E0560 (0x405998, the idle pick:
// PORTED r16: bout_idle_pick); count -= tickSpeed (city+0x16D8), floor 0; then unless his action is 20
// or 19 with the row (+0x59, facing +0x0E) shorter than the count left, frame += tickSpeed, and at
// the row's end 20 / 19 become action 2 with row (set, 2), frame 0. So the get-up row is held on
// its first frame and plays over the last `frames` counts.
// The end 0x5E0670 (05E/005E0670.txt): action 20 / 19 or any set but 8 -> the goal popped, frame
// 0, +0x58 := (+0x64 bit 18 ? 7 : 0) (stop_end_reset_set), vt+0x80 (one 0x296 draw), the row for
// (set, action) with the frame clamped. Under a pure Stop the order resumes: the recode stands him
// (action 2). Under a stop_over Stop goal 13 is on top again: its vt+0x80 is 0x5D7110 case 0xD
// (bout_refresh).
// Carry r16: the idle pick 0x5E0560 is ported (bout_idle_pick: set 8 rng(0x2CA), +0x60 variant 3 on +0x64 bit 0
// (Entity::walk_bits), variants 1 / 2 rng(0x2CC), variant 0 rng(0x2CB) with id & 3), and the Stop over a walk
// (BoutRecord::park, the kerb park LABEL_121) ends in the walk's vt+0x80.
bool OrderSystem::bout_stop_step(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    BoutRecord* r = bout_of(i);
    if (!r || i >= all.size()) return false;
    Entity& e = all[i];
    const BoutTables t = bout_tables(movement);
    const int speed = tick_scale_;
    bool end_pops = false;
    if (e.frame == 0 && r->stop_count <= 0 && !stop_end_pops(e)) {
        // 0x5E0670 f.47-f.63 (set 8, action other than 10): action := 10, frame 0, the Stop stays and this update
        // goes on (0x5D2740 case 1: the top goal is the same, so no return).
        e.action = 10;
        e.frame = 0;
        if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 10);
    } else if (e.frame == 0 && r->stop_count > 0) {
        bout_idle_pick(e, rng, t);   // 0x5D2740 case 1 L522 = 0x405998 = 0x5E0560 (carry r16)
    } else if (e.frame == 0) {
        end_pops = true;
    }
    if (end_pops) {
        stop_end_reset_set(e);
        e.frame = 0;
        if (r->park_left >= 0) {
            // 0x5E0670 pops one Stop. The exposed goal is
            // still a Stop (0x5D7110 case 1), not the walk under it.
            r->stop_count = r->park_left;
            r->park_left = -1;
            (void)rng.next_u32();   // 0x296
            hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
            e.action = 2;
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
            return true;
        }
        if (r->park) {
            // Carry r16: the kerb Stop over the walk (LABEL_121) is spent: 0x5E0670's pop exposes the walk, whose
            // vt+0x80 (0x5D7110 case 2) draws 0x296 and, with +0x64 bit 0 still set, leaves the action and facing to
            // the walk's own head (L573); L15 re-reads the row for (set, action 2).
            r->park = false;
            r->stop_over = false;
            r->stop_count = 0;
            (void)rng.next_u32();   // 0x296
            hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
            bout_walk_vt80(e, *r, movement, t);
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
            return true;
        }
        if (r->stop_over) {
            r->stop_over = false;
            r->stop_count = 0;
            bout_refresh(i, movement, rng);   // vt+0x80 = 0x5D7110 case 0xD, its 0x296
            return true;
        }
        if (!r->back.empty()) {
            // 0x5E0670's pop exposes the walk back 0x466240 arm 2 left under the beaten Stop (carry r15,
            // 0x5D6B70 case 19 pops only the goals above the 13 and the 13): vt+0x80 is the walk's.
            bout_start_walk_back(*r, e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command),
                                 rng, movement, t);
            return true;
        }
        bout_erase(i, movement);
        (void)rng.next_u32();   // 0x296: vt+0x80 with the order under
        hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
        e.action = 2;
        if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
        return true;
    }
    const int left = r->stop_count - speed;
    r->stop_count = static_cast<std::int16_t>(left < 0 ? 0 : left);
    const int frames = bout_anim_frames(t, e.anim_id, e.facing);
    const bool getting_up = e.action == 20 || e.action == 19;
    if (!getting_up || frames >= r->stop_count) {
        e.frame = static_cast<std::uint8_t>(e.frame + speed);
        if (frames <= e.frame) {
            if (getting_up) {
                e.action = 2;
                if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
            }
            e.frame = 0;
        }
    }
    return false;
}

// Notify 13 (0x5D6B70): the attacker tells the defender what is coming.
void OrderSystem::bout_notify13(std::size_t rx, std::size_t tx) {
    BoutRecord* r = bout_of(rx);
    const BoutRecord* a = bout_of(tx);
    if (!r || !a || r->phase == kBoutRecover || !r->top_is_13()) return;
    r->opp1 = static_cast<std::uint32_t>(tx) + 1;
    r->phase = 3;
    r->move = a->move;
    r->trigger = a->trigger;
    r->cart_row = a->cart_row;
    const std::uint32_t mask = kHit | kFront | kMissTurns | kBit2;
    r->word = (r->word & ~mask) | (a->word & mask);
}

// Notify 19: the bout is over for rx. His walk goals pop, his outcome goes into
// p+0x64 bits 20-21, the goal pops, then vt+0xB8.
void OrderSystem::bout_notify19(std::size_t rx, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (rx >= all.size() || !fighter_valid(all, static_cast<std::uint32_t>(rx) + 1)) return;
    BoutRecord* r = bout_of(rx);
    if (!r || r->phase == kBoutRecover) return;
    Entity& e = all[rx];
    const int cls = person_class(e, static_cast<std::uint32_t>(rx) + 1, world_.gang_command);
    if (r->phase == kBoutWalkBack) {
        // 0x5D6B70 case 19: `while (top && top.type != 13) pop`: a man whose only goal is the
        // walk back (no 13 under it: the 13 popped before him) loses every goal; there is no 13 to
        // read (skipped: no bits copied, no vt+0xB8), then `vt+0x80` (L118).
        bout_erase(rx, movement);
        (void)rng.next_u32();   // 0x296
        hood_vt80_putback(e, cls);
        e.action = 2;
        e.frame = 0;
        if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
        return;
    }
    // Carry r15: 0x5D6B70 case 19 pops the walk goals ABOVE his 13 and the 13, nothing
    // under it: the walk back 0x466240 arm 2 pushed under the 13 (0x405461) stays on the stack, under
    // the beaten reaction's Stop (vt+0xB8 pushes the Stop on top of it), and walks when the Stop ends
    // (bout_stop_step), the loser of an arm-2 pair walking back to where he stood.
    std::vector<BoutRecord::WalkLeg> keep = std::move(r->back);
    e.beaten = static_cast<std::uint8_t>(outcome(r->word));
    bout_erase(rx, movement);
    bout_beaten_react(rx, movement, rng);
    if (!keep.empty()) {
        BoutRecord* nr = bout_of(rx);
        if (!nr) {
            // No reaction Stop was pushed (bits 20-21 read nothing): the walk back is the top goal
            // when the handler's own vt+0x80 runs (L118).
            BoutRecord t;
            t.self = static_cast<std::uint32_t>(rx);
            t.phase = kBoutRecover;
            auto it = std::lower_bound(bouts_.begin(), bouts_.end(), t.self,
                                       [](const BoutRecord& a, std::uint32_t k) { return a.self < k; });
            nr = &*bouts_.insert(it, t);
            movement.set_pinned(rx, true);
            nr->back = std::move(keep);
            bout_start_walk_back(*nr, e, cls, rng, movement, bout_tables(movement));
            return;
        }
        nr->back = std::move(keep);
    }
    // The handler's own vt+0x80 comes last (05D/005D6B70.txt L101), with the Stop on
    // top: 0x5D7110 case 1 stands him. So the get-up row 0x5DE580 wrote is never
    // shown on this path: he is on his feet at once and holds still for the Stop.
    (void)rng.next_u32();   // 0x296
    hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(rx) + 1, world_.gang_command));
    e.action = 2;
    e.frame = 0;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
}

// The attacker's own end of the goal (phase 2 and phase 5): his bits, his pop.
void OrderSystem::bout_self_end(std::size_t i, MovementSystem& movement, IRng& rng) {
    BoutRecord* r = bout_of(i);
    if (!r) return;
    auto& all = world_.store->all_mutable();
    all[i].beaten = static_cast<std::uint8_t>(outcome(r->word));
    bout_pop(i, movement, rng);
}

// 0x466240: the sidestep the applier asked for, a walk goal on top of goal 13.
// Against a standing opponent a +-10 px step square to the word's facing;
// against a downed one the walk to where his body lies. (The retail L-shaped walk
// and the walk back when the goal later pops are reduced to the outward offset:
// the ending this produces reads the same)
void OrderSystem::bout_sidestep(BoutRecord& r, Entity& e, MovementSystem& movement, IRng& rng) {
    r.word &= ~kSidestep;
    r.goal_run = false;   // a fresh walk goal: speed byte 0 (0x40515F / 0x407068)
    const BoutRecord* o = r.opp1 ? bout_of(r.opp1 - 1) : nullptr;
    if (!o || o->phase == kBoutRecover || !o->top_is_13()) return;
    const int out = outcome(o->word);
    if (out <= 1) {
        const int side = (rng.next_u32() & 1u) != 0 ? 1 : -1;   // 0x16E
        unsigned v11 = (static_cast<unsigned>(facing(r.word)) + static_cast<unsigned>(side)) & 0xFFu;
        if (v11 > 7u) v11 -= 8u;
        switch (v11 >> 1) {
            case 0: r.step_x = -10; break;
            case 1: r.step_y = -10; break;
            case 2: r.step_x = 10; break;
            case 3: r.step_y = 10; break;
            default: break;
        }
    } else if (out == 2) {
        int vx = 0, vy = 0;
        switch (facing(o->word)) {
            case 0: vx = -1; vy = 1; break;
            case 1: vx = -1; break;
            case 2: vx = -1; vy = -1; break;
            case 3: vy = -1; break;
            case 4: vx = 1; vy = -1; break;
            case 5: vx = 1; break;
            case 6: vx = 1; vy = 1; break;
            case 7: vy = 1; break;
            default: break;
        }
        int offx = 0, offy = 0;
        if (vx != 0 && vy != 0) {
            offx = 19 * vx;
            offy = 19 * vy;
        } else if (vx != 0) {
            (void)rng.next_u32();   // 0x16F (the value is unused)
            offx = 27 * vx;
        } else {
            (void)rng.next_u32();   // 0x170
            offy = 27 * vy;
        }
        // 0x466240: B = his Pos6, A = B + the offset (0x401613 carries). The walk out is
        // 0x407068(B -> A) pushed last (on top), the 13 re-pushed (0x4030D5 / 0x405461), the walk back
        // 0x407068(A -> B) under it: the router's L pair both ways (smaller axis first).
        const int bx = 96 * static_cast<int>(e.fine_col) + e.sub_x;
        const int by = 96 * static_cast<int>(e.fine_row) + e.sub_y;
        const int ax = std::max(0, bx + offx);
        const int ay = std::max(0, by + offy);
        // The first 0x407068 call is A -> B (v17 -> v15: the walk back, pushed under the re-pushed 13), the
        // last B -> A (the walk out): the door scans of the two calls draw in that order (each).
        r.back = bout_router(movement, world_.civilians, rng, r.self, ax, ay, bx, by);
        const std::vector<BoutRecord::WalkLeg> go =
            bout_router(movement, world_.civilians, rng, r.self, bx, by, ax, ay);
        r.legs.clear();
        if (!go.empty()) {
            bout_load_leg(e, r, go.front());
            r.legs.assign(go.begin() + 1, go.end());
        }
    } else {
        return;
    }
    // (round 11): 0x466240 pushes Stop(0, 1, *a2) (goal
    // 12, count 1, the opponent) and then the walk goal over it (0x405461): the Stop runs when
    // the walk is over. Only this standing-opponent arm; the downed-opponent arm pushes two
    // walks and no Stop.
    if (out <= 1) {
        r.set_step_direction();   // 0x466240: one straight ten-pixel walk
        r.stop12 = true;
        r.stop12_count = 1;
        r.stop12_target1 = r.opp1;
    }
    r.walk_live = r.step_x != 0 || r.step_y != 0;   // equal points push no goal (0x565120)
    (void)rng.next_u32();   // 0x296: the walk's vt+0x80 (@0x46652D)
    r.phase = 0;
    // B (carry r13, r14): that vt+0x80 on the walk goal on top (bout_walk_vt80: 0x5D7110 case 2
    // the capture's `a0 f10, f11, f0`). The standing arm's one-axis goal 0x40515F(2) and, since
    // r14, the downed arm's first router goal (0x407068, the L's first leg) both take it.
    // carry r14: vt+0x80 is the hood slot 0x6F65C0 first (006F65C0.txt: a top goal whose type is not 3
    // (Shoot) runs `+0xC4 == +0x58 -> +0x58 := 0`, the walk is type 2), then 0x5D7110: the push-time put-back
    // (hood_vt80_putback, rng-free) the r13 push lacked.
    if (r.walk_live) {
        hood_vt80_putback(e, person_class(e, r.self + 1, world_.gang_command));
        bout_walk_vt80(e, r, movement, bout_tables(movement));
    }
}

// 0x4E1260, called on the fighter's LEADER (+0xBC, `mov ecx, [edi+0BCh]` @0x6F6080):
// whoever the leader, or else one of the leader's men, is fighting names the other
// side; that side's head, or one of the head's men, whose top goal 13 has no
// opponent yet is the answer. A man with no leader asks the null person
// dword_79C628, who fights nobody: 0.
std::uint32_t OrderSystem::bout_retarget(std::uint32_t leader1) const {
    const auto& all = world_.store->all();
    if (leader1 == 0 || leader1 > all.size()) return 0;
    const auto enemy_of = [&](std::size_t i) -> std::uint32_t {
        if (!in_close_combat(i)) return 0;
        const std::uint32_t o = bout_of(i)->opp1;
        return fighter_valid(all, o) ? o : 0;
    };
    // G: the +0x114 lists are the roster links (+0xBC = head_index1), not the live squad.
    std::uint32_t v2 = enemy_of(leader1 - 1);
    if (v2 == 0)
        for (std::uint32_t f : roster_staff(all, leader1)) {
            v2 = enemy_of(f - 1);
            if (v2 != 0) break;
        }
    if (v2 == 0) return 0;
    const std::uint32_t head = bout_head_of(v2);
    if (head == 0 || !fighter_valid(all, head) || !in_close_combat(head - 1)) return 0;
    if (bout_of(head - 1)->opp1 == 0) return head;
    for (std::uint32_t f : roster_staff(all, head))
        if (in_close_combat(f - 1) && bout_of(f - 1)->opp1 == 0) return f;
    return 0;
}

// 0x4E02E0 (thunk 0x40255E): is `self`'s side a match for `other`'s? Mine is my
// followers (+0x120) + 1; his by the OTHER's class byte (jump table @0x4E0302): a head
// (28 / 31) his followers + 1, a 29 his leader's followers + 1 (1 with no leader), police
// and F.B.I. their squad object's count + 1, every other class, the command (30) included,
// passes (f.66-f.67, "default case, cases 21-27,30"). With my order's flag bit 1 clear his must
// not exceed mine; set, 2 * mine >= his when I hold a gun (vt+0x148), else 3 * mine >= 2 * his.
// C / G. Police (C, A squads): 17 -> his +0x88 squad ? its +0xA4 + 1 :
// 1 (f.22-f.30, @0x4E0313-@0x4E032A); 18 -> his own +0xA4 + 1 (f.31-f.33). The +0xA4 count is
// the squad's +0x98 member list (PoliceSquad::members). F.B.I. 19 / 20 read the detail's +0xA0
// (f.34-f.45, f.52-f.54): the recode's details are records with no street members (fbi_pool.h),
// so a street agent has no +0x88 detail and counts 1, and a detail head's +0xA0 is 0 (+1 = 1).
bool OrderSystem::bout_side_matches(std::size_t self, std::size_t other) const {
    const auto& all = world_.store->all();
    const int v2 = static_cast<int>(roster_staff(all, static_cast<std::uint32_t>(self) + 1).size()) + 1;
    int v5 = 1;
    switch (person_class(all[other], static_cast<std::uint32_t>(other) + 1, world_.gang_command)) {
        case 17:
            if (world_.police_squads)
                if (const PoliceSquad* q = world_.police_squads->find(all[other].squad_index1))
                    v5 = static_cast<int>(q->members.size()) + 1;
            break;
        case 18:
            if (world_.police_squads)
                if (const PoliceSquad* q =
                        world_.police_squads->find(static_cast<std::uint32_t>(other) + 1))
                    v5 = static_cast<int>(q->members.size()) + 1;
            break;
        case 19: case 20:
            break;
        case 28: case 31:
            v5 = static_cast<int>(roster_staff(all, static_cast<std::uint32_t>(other) + 1).size()) + 1;
            break;
        case 29: {
            const std::uint32_t leader = all[other].head_index1;
            if (leader != 0 && leader <= all.size())
                v5 = static_cast<int>(roster_staff(all, leader).size()) + 1;
            break;
        }
        default:
            return true;
    }
    const Slot* s = slot_for(self);
    const Order* o = s ? s->q.current() : nullptr;
    if (!o || (o->flags & kOrderAggressive) == 0) return v5 <= v2;
    const bool gun = vt148_armed(all, static_cast<std::uint32_t>(self) + 1, world_.gang_command);
    return gun ? 2 * v2 >= v5 : 3 * v2 >= 2 * v5;
}

// Who answers for this person in a brawl (0x4D6060, @0x4D693F-@0x4D695C: the
// switch on the target's class byte +0xA): a 28 himself, a 29 his +0xBC, a 31 himself when
// his +0xC0 is himself, else his +0xBC; every other class, the command (30) included, none.
// The switch is on the CLASS byte (person_class), not the raw tag: the
// recode's boss (raw 31, the class-30 command) answers for nobody, and a lieutenant (raw 28,
// class 31) takes the 31 arm. His +0xC0 is crew_leader_index1, which the recode keeps 0 for a
// lieutenant (his own +0xC0 names himself, entity.h).
std::uint32_t OrderSystem::bout_head_of(std::uint32_t index1) const {
    const auto& all = world_.store->all();
    if (index1 == 0 || index1 > all.size()) return 0;
    const Entity& t = all[index1 - 1];
    switch (person_class(t, index1, world_.gang_command)) {
        case 28: return index1;
        case 29: return t.head_index1;   // G: +0xBC, the roster link
        case 31:
            return t.crew_leader_index1 == 0 || t.crew_leader_index1 == index1 ? index1
                                                                               : t.head_index1;
        default: return 0;
    }
}

// 0x4E0C90: `self` and his followers each take the nearest of head + his
// followers (0x6F9AD0 compares 0x40923C distances), taking him off the list. An
// opponent already fighting someone else leaves the record with no opponent, for
// re-target. Out of opponents: no opponent, phase 7.
void OrderSystem::bout_brawl(std::size_t self, std::uint32_t head1, MovementSystem& movement,
                             IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (head1 == 0 || head1 > all.size()) return;
    std::vector<std::uint32_t> list;
    list.push_back(head1);
    for (std::uint32_t f : roster_staff(all, head1))
        if (fighter_valid(all, f)) list.push_back(f);
    const int esi_facing = all[self].facing;
    const std::uint32_t self1 = static_cast<std::uint32_t>(self) + 1;
    const auto take_nearest = [&](std::size_t me) -> std::uint32_t {
        if (list.empty()) return 0;
        const Entity& p = all[me];
        std::size_t best = 0;
        int best_d = -1;
        for (std::size_t k = 0; k < list.size(); ++k) {
            const Entity& c = all[list[k] - 1];
            const int dx = 96 * (c.fine_col - p.fine_col) + c.sub_x - p.sub_x;
            const int dy = 96 * (c.fine_row - p.fine_row) + c.sub_y - p.sub_y;
            const int d = dx * dx + dy * dy;
            if (best_d < 0 || d < best_d) {
                best_d = d;
                best = k;
            }
        }
        const std::uint32_t got = list[best];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(best));
        return got;
    };
    const auto opp_for = [&](std::uint32_t partner, std::uint32_t me1) -> std::uint32_t {
        if (partner != 0 && in_close_combat(partner - 1) && bout_of(partner - 1)->opp1 != me1)
            return 0;
        return partner;
    };
    if (!in_close_combat(self)) {
        bout_erase(self, movement);   // a get-up in progress
        bout_push(self, opp_for(take_nearest(self), self1), esi_facing, movement, rng);
    }
    const std::vector<std::uint32_t> followers =
        roster_staff(all, static_cast<std::uint32_t>(self) + 1);
    for (std::uint32_t f : followers) {
        if (!fighter_valid(all, f) || in_close_combat(f - 1)) continue;
        bout_erase(f - 1, movement);
        bout_push(f - 1, opp_for(take_nearest(f - 1), f), esi_facing, movement, rng);
    }
}

// vt+0xAC of a person. 0x5DE4B0: with a current order record, `+0x0C |= 0x10`
// (kOrderPlanned: 0x568870 case 0 passes it as the walk's speed byte), 0x5663E0 on its goal
// list (every Walk goal kind 2 gets +0x10 := 1 = a run; every Stop goal kind 1 is unlinked and
// deleted), and a man whose action byte +0x11 is 0 (Walk) goes to 1 (Run) with the anim row
// 0x48A750(set, 1). Without an order record nothing. "He hurries", not "he stands".
// Stop goals: the recode has no goal list; its Stop analogues are the exec-held waits
// (Slot::wait_ticks) of many executors, several of which are timers retail does not hold as
// Stops. Only the Kill search's Stop(80) is dropped here (hand-back: PARTIAL, the
// other executors' Stop analogues were not classified).
void OrderSystem::hurry(std::size_t i, MovementSystem& movement) {
    Slot* s = slot_for(i);
    Order* o = s ? s->q.current_mutable() : nullptr;
    if (!o) return;
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return;
    o->flags |= kOrderPlanned;
    if (movement.goto_active(i)) movement.set_run(i, true);
    if (o->kind == OrderKind::KillPerson && o->phase() == kOrderPhaseKillSearch)
        s->wait_ticks = 0;   // the Stop(80) behind the search walk is deleted
    Entity& e = all[i];
    if (e.action == 0) {
        e.action = 1;
        if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 1);
    }
}

// 0x4E08B0: 0x5DE4B0 on himself, then each man of his +0x114 list's own vt+0xAC (a head on the
// list recurses: his vt+0xAC is 0x4E08B0 too).
void OrderSystem::hurry_team(std::size_t head, MovementSystem& movement, int depth) {
    auto& all = world_.store->all_mutable();
    if (head >= all.size()) return;
    hurry(head, movement);
    if (depth > 2) return;
    const std::uint32_t h1 = static_cast<std::uint32_t>(head) + 1;
    for (const std::uint32_t m1 : roster_staff(all, h1)) {
        if (m1 == h1) continue;
        const int mc = person_class(all[m1 - 1], m1, world_.gang_command);
        if (mc == 28 || mc == 31)
            hurry_team(m1 - 1, movement, depth + 1);
        else
            hurry(m1 - 1, movement);
    }
}

// 0x4E0A20 (vt+0xB4 != -1): his own top goal is a Shoot (0x5DE530), else the first man of his
// +0x114 list whose vt+0xB4 is not -1 (a head on the list answers through his own list).
bool OrderSystem::team_shooting(std::size_t i, int depth) const {
    const auto& all = world_.store->all();
    if (i >= all.size()) return false;
    const Slot* s = slot_for(i);
    const Order* o = s ? s->q.current() : nullptr;
    if (o && o->kind == OrderKind::Shoot) return true;
    if (depth > 2) return false;
    const std::uint32_t i1 = static_cast<std::uint32_t>(i) + 1;
    const int cls = person_class(all[i], i1, world_.gang_command);
    if (cls != 28 && cls != 31) return false;
    for (const std::uint32_t m1 : roster_staff(all, i1))
        if (m1 != i1 && team_shooting(m1 - 1, depth + 1)) return true;
    return false;
}

// 0x4E0A60 (vt+0xB0): his own top goal is 13 (0x5DE500), or any +0x114 man's vt+0xB0.
bool OrderSystem::team_in_bout(std::size_t i, int depth) const {
    const auto& all = world_.store->all();
    if (i >= all.size()) return false;
    if (in_close_combat(i)) return true;
    if (depth > 2) return false;
    const std::uint32_t i1 = static_cast<std::uint32_t>(i) + 1;
    const int cls = person_class(all[i], i1, world_.gang_command);
    if (cls != 28 && cls != 31) return false;
    for (const std::uint32_t m1 : roster_staff(all, i1))
        if (m1 != i1 && team_in_bout(m1 - 1, depth + 1)) return true;
    return false;
}

// target.vt+0xA8(attacker): 0 no fight now, 1 fight, 2 he shoots.
// Gang persons (28/29/31): 0x4E0620. Everyone else: 0x5DE3B0, always 1.
// The 0x408D64 attitude term (> 0x80 adds 1) reads the reactor's +0x18 / +0x1C bytes.
int OrderSystem::bout_target_reacts(std::size_t target_in, std::size_t attacker,
                                    MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    const Entity& a = all[attacker];
    const std::uint32_t a1 = static_cast<std::uint32_t>(attacker) + 1;
    // D: a hood's vt+0xA8 0x6F9A70 (f.14-f.18) answers through his leader (+0xBC):
    // `leader.vt+0xA8(attacker)`, with no leader 0x5DE3B0 on himself. So the 0x4E0620 arm below
    // runs on the leader (his order, his INT, his staff count, his gun, his stance, the 48 px
    // test against the LEADER, his brawl over him and his men), and a command leader takes
    // 0x5DE3B0. Police take no goal 13 (D): 0x51B5C0 / 0x429A30 answer through the
    // squad / detail object (World::police_answer_assault): 0, or 2 with the squad on him.
    if (police_class(person_class(all[target_in], static_cast<std::uint32_t>(target_in) + 1,
                                  world_.gang_command)))
        return world_.police_answer_assault ? world_.police_answer_assault(target_in, attacker) : 0;
    std::size_t target = target_in;
    bool own_goal = false;   // 0x5DE3B0 on the person himself
    if (person_class(all[target_in], static_cast<std::uint32_t>(target_in) + 1,
                     world_.gang_command) == 29) {
        const std::uint32_t leader = all[target_in].head_index1;
        if (leader != 0 && leader <= all.size() && all[leader - 1].kind == EntityKind::Person)
            target = leader - 1;
        else
            own_goal = true;
    }
    Entity& t = all[target];
    if (own_goal ||
        !hood_class(t, static_cast<std::uint32_t>(target) + 1, world_.gang_command)) {
        if (!in_close_combat(target)) bout_push(target, a1, t.facing, movement, rng);
        return 1;
    }
    const Slot* ts = slot_for(target);
    const Order* to = ts ? ts->q.current() : nullptr;
    const auto shoot_back = [&] {
        engage(target, a1, a.id);
        return 2;
    };
    // vt+0xB4 0x4E0A20 vt+0xB0 0x4E0A60 are the head's AND his
    // +0x114 men's: any man on a Shoot goal -> he shoots back; any man in goal 13 -> 1.
    if (team_shooting(target)) return shoot_back();
    if (team_in_bout(target)) return 1;
    int v2 = 0;
    if (to) {
        const int kind = static_cast<int>(to->kind);
        v2 = (kind == 0 || kind == 14) ? 2 : 1;
        if ((to->flags & kOrderAggressive) != 0) --v2;
    }
    // C (0x4E0620): `0x408D64(attacker +0x84 & 0x1F) > 0x80` = 0x5A4400 on the
    // reactor, (hostility[g] - fear[g] + 256) >> 1 for a gang code g under 4, 128 above.
    {
        int res = 128;
        if (a.gang >= 0 && a.gang < 4)
            res = (static_cast<int>(t.attitude_hostility[static_cast<std::size_t>(a.gang)]) -
                   static_cast<int>(t.attitude_fear[static_cast<std::size_t>(a.gang)]) + 256) >> 1;
        if (res > 0x80) ++v2;
    }
    if (t.intelligence > 0x20) --v2;
    // `(unsigned __int8)v2 > 3` clamps, and a negative wraps there too.
    int u = v2 & 0xFF;
    if (u > 3) u = 3;
    // The +0x120 counts (G: the roster staff walk).
    const int odds = (u - static_cast<int>(roster_staff(all, a1).size()) +
                      static_cast<int>(roster_staff(all, static_cast<std::uint32_t>(target) + 1).size() & 0xFF)) &
                     0xFF;
    const bool armed = vt148_armed(all, static_cast<std::uint32_t>(target) + 1, world_.gang_command);
    const auto wants_to_shoot = [&] {
        if (!armed) return false;
        int stance = 4;
        if (world_.gangs && t.gang >= 0 && a.gang >= 0 &&
            static_cast<std::size_t>(t.gang) < world_.gangs->size() && a.gang < 4)
            stance = (*world_.gangs)[static_cast<std::size_t>(t.gang)]
                         .stance[static_cast<std::size_t>(a.gang)];
        return stance >= 3 || t.intelligence < 0x10;
    };
    if (odds < 3) {
        // 0x4E0620: refuses at 48 px on either axis (0x60AC90 / 0x60ACC0: 96 * cells +
        // sub, |.| > 0x2F), measured from the attacker to this reactor (the leader, D).
        // d.4: the one-cell stand-in is gone. The Assault's pursuit now pops on retail's
        // own in-range (0x6F97A0: the line and < 48 px, chase_target's assault_px), so a contact
        // passes this test; a target who has since moved on (or a leader away from the man the
        // attacker walked to) refuses.
        const int dpx = 96 * (static_cast<int>(a.fine_col) - t.fine_col) + (a.sub_x - t.sub_x);
        const int dpy = 96 * (static_cast<int>(a.fine_row) - t.fine_row) + (a.sub_y - t.sub_y);
        if (std::abs(dpx) > 0x2F || std::abs(dpy) > 0x2F) {
            // vt+0xAC (@0x4E0778) = 0x4E08B0 / 0x5DE4B0: the team HURRIES, it does not
            // stand: run bit on every current order, walks made runs, walking men to Run.
            hurry_team(target, movement);
            return 0;
        }
    }
    if (wants_to_shoot()) return shoot_back();
    bout_brawl(target, a1, movement, rng);
    return 1;
}

// One goal-13 person update: 0x6F22D0 case 0xD then 0x5D2740 case 0xD.
void OrderSystem::bout_update(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (!fighter_valid(all, static_cast<std::uint32_t>(i) + 1)) {
        // Dead, arrested or vanished: his goal stack goes with him, and the
        // opponent's next mirror check reads it.
        bout_erase(i, movement);
        return;
    }
    BoutRecord* rp = bout_of(i);
    if (!rp) return;
    Entity& e = all[i];
    movement.set_pinned(i, true);
    const int speed = tick_scale_;
    const BoutTables t = bout_tables(movement);
    const auto frames_now = [&] { return bout_anim_frames(t, e.anim_id, e.facing); };
    const auto advance_clamped = [&] {
        const int f = e.frame + speed;
        const int n = frames_now();
        e.frame = static_cast<std::uint8_t>(f >= n ? n - 1 : f);
    };
    // E: the leader's vt+0xB0 (0x6F22D0 f.4014): 0x4E0A60 for a class 28 / 31 leader is
    // his own top goal 13 (0x5DE500) or any of his +0x114 men's vt+0xB0 (recursive); every other
    // class 0x5DE500 alone. CAPTURE (kept as the old leader-alone test, kLeaderVtB0Staff false):
    // the man running this arm is himself in goal 13 AND in his leader's +0x114 list, so the
    // literal read makes `leader.vt+0xB0` true for every hood that has a leader: such a hood never
    // pops here, and a pair broken by a sidestep (each side's mirror check sets opp 0, phase 7, and
    // the re-target finds nobody) stands frozen in phase 7 until the weekly person reset, which
    // freezes every crew order behind it (the close_combat_every_fight_ends gate goes red). A live
    // run must show whether a retail hood with a +0xBC head pops or freezes after his fight's
    // pairing breaks (watch his goal stack / action over 60 ticks after a sidestep).
    constexpr bool kLeaderVtB0Staff = false;
    const std::function<bool(std::uint32_t, int)> leader_vt_b0 = [&](std::uint32_t l1, int depth) {
        if (l1 == 0 || l1 > all.size()) return false;
        if (in_close_combat(l1 - 1)) return true;
        if (!kLeaderVtB0Staff || depth > 2 || !(person_class(all[l1 - 1], l1, world_.gang_command) == 28 ||
                           person_class(all[l1 - 1], l1, world_.gang_command) == 31))
            return false;
        for (const std::uint32_t m : roster_staff(all, l1))
            if (leader_vt_b0(m, depth + 1)) return true;
        return false;
    };

    if (rp->phase == kBoutRecover || rp->stop_over) {
        // a: the Stop goal on top (0x5D2740 case 1); its end is 0x5E0670 (B).
        (void)bout_stop_step(i, movement, rng);
        return;
    }
    if (!rp->top_is_13()) {
        if (rp->walk_live) {
            // The walk goal 0x466240 / 0x4653B0 pushed: 0x5D2740 case 2.
            if (rp->step_x == 0 && rp->step_y == 0) {
                // L575 `0x408896` false: he stands on the goal's Pos.: the goal pops and
                // vt+0x80 runs (LABEL_646): 0x296 and the new top goal's row. A Stop 12 on top is
                // 0x5D7110 case 0xC: action 2, the row, facing him, the frame wrapped to
                // the row's count (not reset); a goal 13 on top is case 0xD with phase != 7:
                // frame 0, action 2, facing him (bout_refresh).
                if (!rp->legs.empty()) {
                    // The router's L (0x565120 pushed two walk goals): this one pops and vt+0x80 runs
                    // on the goal under it, the next walk goal (0x296, the put-back slot, case 2).
                    const BoutRecord::WalkLeg g = rp->legs.front();
                    rp->legs.erase(rp->legs.begin());
                    (void)rng.next_u32();   // 0x296
                    hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
                    bout_load_leg(e, *rp, g);
                    bout_walk_vt80(e, *rp, movement, t);
                    return;
                }
                if (rp->phase == kBoutWalkBack) {
                    // The walk back (0x466240 arm 2's, under the 13) is over: it pops, the order under it
                    // resumes (bout_pop: the record goes, 0x296, he stands).
                    bout_pop(i, movement, rng);
                    return;
                }
                rp->walk_live = false;
                const int f0 = e.frame;
                bout_refresh(i, movement, rng);
                if (rp->stop12) {
                    const int n = frames_now();
                    e.frame = static_cast<std::uint8_t>(n > 0 && n <= f0 ? f0 % n : f0);
                }
                return;
            }
            // The walk row (the goal's +16 = action 0; vt+0x80 at the push wraps the frame to the
            // row's count, L152): set here for the router walks, whose push is not modelled.
            e.action = rp->goal_run ? 1 : 0;
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
            if (e.walk_bits & Entity::kWalkKerb) {
                // +0x64 bit 0 (the kerb wait, set by the park below and still set on the first update
                // after the Stop popped): the goal's row and facing are applied again (0x401938 -> 0x5D7A50 case 2:
                // the goal's direction bytes +8 / +9), the frame wrapped to the row's count. The bit is cleared by
                // the committed step (L827).
                const int hx = rp->gx, hy = rp->gy;
                e.facing = MovementSystem::facing_from_delta(hx, hy);
                rp->flip = MovementSystem::flip_from_delta(hx, hy);
            }
            {
                const int n = frames_now();
                if (n > 0 && n <= e.frame) e.frame = static_cast<std::uint8_t>(e.frame % n);
            }
            // (@0x5D2B5F): the stride = tickSpeed x the stride byte of the walk row's frame
            // (row +0xC table at the frame, signed), then the 1-in-32 jitter: rand(0x287) & 0x1F == 0
            // -> rand(0) % 3 - 1 added. kBoutStride is the headless fallback (no animation bank).
            int stride = kBoutStride;
            if (const AnimFacingShape* sh = movement.anim_shape(e); sh && e.frame < sh->strides.size())
                stride = sh->strides[e.frame];
            int v = speed * stride;
            if ((rng.next_u32() & 0x1Fu) == 0) v += static_cast<int>(rng.next_u32() % 3u) - 1;
            // the step along the goal's direction, clamped onto the goal when the sign to it
            // no longer matches (rem is the px left, signed along that axis).
            // 0x5D2740: step on the stored direction bytes.
            // Clamp each axis when its residual sign differs from that byte.
            const auto along = [v](std::int16_t& rem, int dir) {
                const int left = rem - v * dir;
                if ((left > 0) - (left < 0) != dir) {
                    const int mv = rem;
                    rem = 0;
                    return mv;
                }
                rem = static_cast<std::int16_t>(left);
                return dir * v;
            };
            std::int16_t rx = rp->step_x, ry = rp->step_y;
            const int odx = rp->gx, ody = rp->gy;
            const int sx = along(rx, odx);
            const int sy = along(ry, ody);
            const int oc = e.fine_col, orow = e.fine_row;
            // The cell-crossing tests (0x5D2740). PORTED: the same-cell arm's kerb park (carry r16,
            // below), LABEL_105 = 0x409615 = 0x5DDB80 (a class-16 civilian's paper idle: a no-op for every other
            // class, and a civilian never walks a bout record: bout_phase 6), the other-cell arm's zone toggle
            // (carry r15), +0x64 bits 0 / 1 on the person (Entity::walk_bits, r16), the cell hooks vt+52 / vt+48
            // (CLOSED r16: every cell class's slot 0x34 / 0x30 is 0x4090F2 / 0x403C29 = 0x61EEF0 / 0x61EEA0, the
            // occupant chain's detach / attach: EntityStore::sync_chains' placement stamp).
            // NOT ported: the class-16 street-entry body hook (raw tag 16 never walks a bout) and
            // the goal gate L611 (`+17 && ((+0x44 + 12) & 0x3F) == 0 && 0x404372()`: the router's a5 = 0, so +17
            // is 0 on every goal this record pushes and the gate never holds).
            // A step the street does not allow ends the walk where he stands (bout_step).
            if (world_.grid) {
                // (@0x5D2B8E-@0x5D3170), the same-cell arm: the step stays inside his cell and crosses a
                // 48 px quadrant line. Order gate (L631): not a GoTo with +0x0C bit 0x100 (the flee host / the card's
                // Wait: kOrderFleeHost). The cell's zone byte (+0x6C) then picks the scan: shapes 0 / 8 and 1 / 9 by
                // the goal's x direction (+8), 2 / 0xA and 3 / 0xB by its y (+9), the corner shapes 4-7 / 0xC-0xF by
                // the quadrant crossed while the old quadrant is walkable and the new one is not. A hit of the
                // approach scan 0x405083 = 0x5DC8C0 is LABEL_121.
                const int bx = std::max(0, 96 * static_cast<int>(e.fine_col) + e.sub_x + sx);
                const int by = std::max(0, 96 * static_cast<int>(e.fine_row) + e.sub_y + sy);
                const OrderQueue* oq = queue(i);
                const Order* ord = oq ? oq->current() : nullptr;
                const bool gate = !(ord && ord->kind == OrderKind::GoTo && (ord->flags & kOrderFleeHost) != 0);
                if (gate && movement.goal_kerb_blocked(e, bx, by, odx, ody,
                    (96 * static_cast<int>(e.fine_col) + e.sub_x + rp->step_x) / 96,
                    (96 * static_cast<int>(e.fine_row) + e.sub_y + rp->step_y) / 96)) {
                    // LABEL_121: sub_40124E(0, 16) = Stop(0, 16) over the walk, +0x64 bit 0, vt+0x80
                    // (0x5D7110 case 1: 0x296, action 2 and its row, the frame wrapped), v406 = 1: no commit,
                    // no frame advance, the update ends.
                    rp->park = true;
                    rp->stop_over = true;
                    rp->stop_count = 16;
                    e.walk_bits |= Entity::kWalkKerb;
                    (void)rng.next_u32();   // 0x296
                    hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
                    e.action = 2;
                    if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
                    const int n = frames_now();
                    if (n > 0 && n <= e.frame) e.frame = static_cast<std::uint8_t>(e.frame % n);
                    return;
                }
            }
            const bool went = bout_step(e, sx, sy, movement);
            if (went && (e.fine_col != oc || e.fine_row != orow) && world_.grid) {
                // the walker entered another cell. A cell that is not a street tile (0x402851
                // none, or vt+0x20 != 0) sets the zone byte 41 and nothing else. A street tile: shape 54 / 37 /
                // 38 (boulevard, median) forces the goal's speed byte to Run (+16 = 1, +0x64 bit 1) when it is
                // not 1 already, with vt+0x80; any other shape with bit 1 set returns it to Walk (bit cleared),
                // vt+0x80; then the +0x64 bits 8-10 counter ticks down (0x5D7110's body_cool).
                const CityGrid& gr = *world_.grid;
                const Cell* nc = e.fine_col < gr.fine_width() && e.fine_row < gr.fine_height()
                                     ? gr.at(e.fine_col, e.fine_row)
                                     : nullptr;
                if (nc && nc->type == 0) {
                    const bool fast = nc->shape == 54 || nc->shape == 37 || nc->shape == 38;
                    bool vt80 = false;
                    if (fast) {
                        if (!rp->goal_run) {
                            rp->goal_run = true;
                            e.walk_bits |= Entity::kWalkRun;
                            vt80 = true;
                        }
                    } else {
                        if (e.walk_bits & Entity::kWalkRun) {
                            rp->goal_run = false;
                            e.walk_bits = static_cast<std::uint8_t>(e.walk_bits & ~Entity::kWalkRun);
                            vt80 = true;
                        }
                        if (e.body_cool != 0) --e.body_cool;
                    }
                    if (vt80) {
                        (void)rng.next_u32();   // 0x296 (vt+0x80, 0x5D7110 case 2: the goal's row, its direction)
                        hood_vt80_putback(e, person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command));
                        bout_walk_vt80(e, *rp, movement, t, odx, ody);
                    }
                }
            }
            rp->step_x = went ? rx : std::int16_t{0};
            rp->step_y = went ? ry : std::int16_t{0};
            e.walk_bits = static_cast<std::uint8_t>(e.walk_bits & ~Entity::kWalkKerb);   // L827 `+0x64 &= ~1`
            const int f = e.frame + speed;
            const int n = frames_now();
            e.frame = static_cast<std::uint8_t>(n > 0 && n <= f ? f % n : f);
            return;
        }
        // (round 11): the walk is over and 0x466240's Stop(0, 1,
        // opponent) is the top goal: 0x5D2740 case 0xC (a hood's 0x6F22D0 case 0xC sends mode 0
        // to the same base, LABEL_964). count <= 0: the pop (frame 0, a body marker leaves,
        // vt+0x80 = 0x5D7110 case 0xD) and the update ends; else the loop step (face the
        // opponent and draw at frame 0, the frame, the count). Goal 13 is on top again after it.
        if (rp->stop12 && rp->step_x == 0 && rp->step_y == 0) {
            if (rp->stop12_count <= 0) {
                rp->stop12 = false;
                rp->stop12_count = 0;
                rp->stop12_target1 = 0;
                e.frame = 0;
                if (e.marker1 != 0 && e.marker1 <= movement.records().size() &&
                    movement.records()[e.marker1 - 1].mode == MovementSystem::kRecordBody) {
                    movement.record_remove(e.marker1, static_cast<std::uint32_t>(i) + 1);
                    e.marker1 = 0;
                }
                bout_refresh(i, movement, rng);
                return;
            }
            const Entity* tg = rp->stop12_target1 != 0 && rp->stop12_target1 <= all.size()
                                   ? &all[rp->stop12_target1 - 1]
                                   : nullptr;
            rp->stop12_count = static_cast<std::int16_t>(
                movement.stop12_loop(e, rp->stop12_count, tg, rng, speed));
            return;
        }
        return;
    }
    if (rp->age != 0xFFFF) ++rp->age;   // telemetry only

    // The hood arm: the event frame (+0xC5), and phase 7 with nobody re-targets.
    const bool hood = hood_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    // d.6: 0x6F22D0 f.4002-f.4003 (@0x6F602D-@0x6F604E) `if (0x6AC6D0(set, action,
    // frame)) ++person +0xC5` on EVERY update the test passes, whatever the action: a frame
    // held for two updates counts two. The counter lives in the audio layer (Snap::evq, the
    // person slot), which 0x6A89D0 drains one play at a time by the action / set row.
    // (BoutRecord::cued, the old per-frame dedupe, is no longer read; it stays in the v60 tail.)
    if (bout_event_frame(e.anim_set, e.action, e.frame) && e.raw_tag >= 28 && e.raw_tag <= 31)
        push_combat_cue(CombatSoundCue::kAnimEvent, e, i, false);
    const int self_cls = person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    if (rp->phase == 7 && rp->opp1 == 0 && (self_cls == 28 || self_cls == 31)) {
        // A head's phase-7 arm is the class-28 update 0x4C3DD0 case 13 (
        // @0x4C4966-@0x4C4A0C), not the hood arm 0x6F22D0: class 28 reaches it as vt+0x4C, a
        // class 31 through 0x496DF0 when +0xC0 is himself (`this == [this+0C0h]` -> 0x405FB5 =
        // 0x4C3DD0; own_team_link: always, for 31), so the 0x40510F re-target below is asked of
        // HIMSELF (@0x4C4994-@0x4C49B3: class 1Ch, or 1Fh with +0xC0 == this -> ecx = esi).
        // The crew is down (0x404A84 = 0x4E1AC0) -> 0x4010D7 = 0x4E0AB0, then the base update
        // (LABEL_197): the old order and the goal 13 on its stack are destroyed (0x4E0AB0;
        // a get-up Stop 0x5DE580 pushes onto the NEW order when his action names one).
        if (crew_down(i, *world_.store)) {
            return_to_base(i, movement, *world_.store, rng);   // erases his record
            return;
        }
        // Else opp := 0x4E1260(this); nobody, and (vt+0xD0 = 0x4C5F70 his crew gathered, or
        // 0x4011AE = 0x4E2630 "nobody of the crew still has an opponent") -> pop the goal
        // (0x407FD1) and vt+0x80, no base update; else vt+0x80 then the base update.
        // 0x4E2630: 0 when he (an order, top goal 13, +8 set) or any +0x114 man (the same) still
        // fights someone, else 1.
        const std::uint32_t found = bout_retarget(static_cast<std::uint32_t>(i) + 1);
        rp->opp1 = found;
        if (found == 0) {
            bool crew_free = true;
            for (const std::uint32_t m1 : roster_staff(all, static_cast<std::uint32_t>(i) + 1))
                if (m1 != static_cast<std::uint32_t>(i) + 1 && in_close_combat(m1 - 1) &&
                    bout_of(m1 - 1)->opp1 != 0) {
                    crew_free = false;
                    break;
                }
            if (squad_gathered(e) || crew_free) {
                bout_pop(i, movement, rng);   // the pop, then its one vt+0x80 (0x296)
                return;
            }
        }
        bout_refresh(i, movement, rng);
        rp = bout_of(i);
        if (!rp) return;
    } else if (rp->phase == 7 && rp->opp1 == 0) {
        if (hood && e.gang >= 0) {
            // 0x6F6074-0x6F60C9: the re-target is asked of his LEADER (+0xBC), then
            // vt+0x80; with nobody found and the leader not in goal 13 himself the
            // goal pops and he is refreshed again.
            // G / E: +0xBC is the roster link; `leader.vt+0xB0` (0x4E0A60 for a
            // 28 / 31 leader) is true when he or any of his staff is in goal 13.
            const std::uint32_t leader = e.head_index1;
            const std::uint32_t found = bout_retarget(leader);
            rp->opp1 = found;
            bout_refresh(i, movement, rng);
            if (found == 0 && !leader_vt_b0(leader, 0)) {
                bout_pop(i, movement, rng);
                return;
            }
        } else if (e.raw_tag == 16) {
            // 0x5D2740: the civilian pops, vt+0x80, then vt+0xB8, which
            // gets him up from the row he was left in.
            bout_erase(i, movement);
            (void)rng.next_u32();   // 0x296
            bout_beaten_react(i, movement, rng);
            if (bout_of(i) == nullptr) {   // he was on his feet: the recode stands him
                e.action = 2;
                e.frame = 0;
                if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
            }
            return;
        } else if (police_class(person_class(e, static_cast<std::uint32_t>(i) + 1,
                                              world_.gang_command))) {
            // Guard (see police_class): retail's police never hold goal 13.
            bout_pop(i, movement, rng);
            return;
        }
        // A: retail's gang-15 hoods skip the hood arm (0x6F6074: gang code == 15 ->
        // the base 0x460AE0) and every other class has none: 0x5D2740 phase 7 with no
        // opponent clamps the frame and only class 16 pops (@0x5D5A18, `cmp al, 10h; jnz`).
        // The command, a gang-less hood, a reporter, a spy: he stays in goal 13, phase 7,
        // opp 0, until something clears his goal stack (the weekly person reset, the
        // command's weekly 0x6CFB30, the Die, a flee). bout_holds_orders keeps his order
        // waiting under the record, as retail's order waits under goal 13.
    }

    // The base arm's mirror check.
    BoutRecord* op = nullptr;
    if (rp->opp1 != 0) {
        if (rp->opp1 > all.size() || !fighter_valid(all, rp->opp1)) {
            // A: a BURNING opponent (state 4) is not in the pop list (f.2717: states
            // 1 / 2 / 3): his top goal is the burn goal 9, so the survivor takes the f.2725-
            // f.2731 arm, `opp := 0, phase := 7`. Falling / dead / removed / held: LABEL_706.
            const Entity* bo = rp->opp1 <= all.size() ? &all[rp->opp1 - 1] : nullptr;
            if (bo && bo->kind == EntityKind::Person && bo->on_map() &&
                (!bo->arrested || bo->held_standing) && bo->burning) {
                rp->opp1 = 0;
                rp->phase = 7;
                return;
            }
            bout_pop(i, movement, rng);   // LABEL_706
            return;
        }
        op = bout_of(rp->opp1 - 1);
        if (!op || op->phase == kBoutRecover || !op->top_is_13() ||
            op->opp1 != static_cast<std::uint32_t>(i) + 1) {
            rp->opp1 = 0;
            rp->phase = 7;
            return;
        }
    } else {
        rp->phase = 7;
    }
    const std::size_t oi = rp->opp1 ? rp->opp1 - 1 : 0;
    // F: the recode-only "moved mid-fight" re-approach (a pair a cell or more apart sent
    // back to phase 7) is gone. Retail's case 0xD has no such test: after the mirror check the
    // phase switch runs; the only distance tests are phase 7's approach and the swing's range
    // band inside 0x465150. MovementSystem skips pinned fighters now, so nothing hops a man.

    switch (rp->phase) {
        case 0: {
            rp->phase = 1;
            // The early branch ends in the attacker's vt+0x80 (@0x465473).
            if (!bout_pick(t, e, all[oi], *rp, *op, rng,
                           is_gang_command(all[oi], static_cast<std::uint32_t>(oi) + 1,
                                           world_.gang_command)))
                bout_refresh(i, movement, rng);
            bout_notify13(oi, i);
            e.frame = 0;
            return;
        }
        case 1:
            if (rp->trigger > speed) {
                rp->trigger = static_cast<std::uint8_t>(rp->trigger - speed);
                advance_clamped();
                return;
            }
            rp->trigger = 0;
            rp->phase = 2;
            // Notify 17: the defender reacts, and the attacker's wait becomes the
            // length of that reaction.
            op->phase = 4;
            bout_apply(t, all[oi], *op, rp, rng);
            rp->trigger = op->trigger;
            [[fallthrough]];
        case 2: {
            const int f = e.frame + speed;
            const int n = frames_now();
            if (n > f) {
                e.frame = static_cast<std::uint8_t>(f);
                rp->trigger = static_cast<std::uint8_t>(rp->trigger <= speed ? 0 : rp->trigger - speed);
                return;
            }
            e.frame = static_cast<std::uint8_t>(n - 1);
            if (rp->trigger > speed) {
                rp->trigger = static_cast<std::uint8_t>(rp->trigger - speed);
                return;
            }
            const std::uint32_t w = rp->word;
            const int oclass = all[oi].raw_tag;
            if ((w & kMissTurns) != 0) {
                if (stamina(w) == 0) {
                    bout_notify19(oi, movement, rng);
                    bout_beaten_react(oi, movement, rng);
                    bout_self_end(i, movement, rng);
                    return;
                }
                rp->phase = 0;
                if ((w & kSidestep) != 0) bout_sidestep(*rp, e, movement, rng);
                return;
            }
            if (oclass != 16 && oclass != 15) {
                rp->phase = 3;
                if (op->top_is_13()) op->phase = 0;   // notify 18
                e.frame = 0;
                return;
            }
            if ((w & kHit) == 0) {
                // A civilian the blow missed runs (vt+0xF8), and the bout is over.
                bout_notify19(oi, movement, rng);
                flee_requests_.emplace_back(oi, i);
                bout_self_end(i, movement, rng);
                return;
            }
            rp->phase = 0;
            if ((w & kSidestep) != 0) bout_sidestep(*rp, e, movement, rng);
            return;
        }
        case 4: {
            const int f = e.frame + speed;
            e.frame = static_cast<std::uint8_t>(f);
            if (frames_now() > f) return;
            rp->phase = 5;
            const int out = outcome(rp->word);
            if (out == 0 || out == 1) {
                rp->word = with_facing(rp->word, e.facing);
                e.action = out == 0 ? 2 : 45;
            }
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
            e.frame = static_cast<std::uint8_t>(frames_now() - 1);
            return;
        }
        case 5:
            if (stamina(rp->word) != 0) return;
            bout_notify19(oi, movement, rng);
            bout_self_end(i, movement, rng);
            return;
        case 7: {
            const int n = frames_now();
            const int f = e.frame + speed;
            // 0x5D2740 f.3539-f.3562: with no opponent the frame is CLAMPED to the row's last
            // (A, @0x5D5A0D-@0x5D5A16); with one it wraps (`v296 % v297`).
            if (rp->opp1 == 0) {
                e.frame = static_cast<std::uint8_t>(n <= f ? n - 1 : f);
                return;
            }
            e.frame = static_cast<std::uint8_t>(n <= f ? f % n : f);
            Entity& o = all[oi];
            const int dx = 96 * (o.fine_col - e.fine_col) + o.sub_x - e.sub_x;
            const int dy = 96 * (o.fine_row - e.fine_row) + o.sub_y - e.sub_y;
            const int ax = std::abs(dx), ay = std::abs(dy);
            if (ax > kBoutReach || ay > kBoutReach) {
                // the heading to him (0x4056BE -> 0x60A970, 0..255) and
                // 4 px along it (0x4089C2 / 0x403B98 -> 0x60AC10 / 0x60AC50). The
                // test after it compares the SIGNED step with the distance left on
                // each axis and, when the step is the larger, puts him 10 px off on
                // both; at 4 px and a reach of 10 no heading passes it (a step of
                // 1 px or more on an axis needs more than 1 px left there), so the
                // arm is kept as read and does not run. The step was the sign of
                // each axis times 4 before, with the test on its absolute value:
                // a pair 96 px apart with 2 px across jumped 86 px in one update.
                const std::uint8_t h = FireSystem::heading_to(dx, dy);
                const int vx = FireSystem::mul_sin(h, kBoutStride);
                const int vy = FireSystem::mul_cos(h, kBoutStride);
                int sx = vx, sy = vy;
                if (vx > ax || vy > ay) {
                    sx = vx <= 0 ? kBoutReach - ax : ax - kBoutReach;
                    sy = vy <= 0 ? kBoutReach - ay : ay - kBoutReach;
                }
                // C (carry r5): the step is added raw (0x5D2740: the add, 0x609A00's
                // carry, the two cells' vt+0x34 / vt+0x30 hooks); no walkability test, no axis retry.
                bout_add_px(e, sx, sy);
                return;
            }
            // Arrived. A civilian (16) waits and the other picks first.
            // Each turns to the other and is refreshed (vt+0x80): they stand.
            const int ow = 96 * o.fine_col + o.sub_x, oh = 96 * o.fine_row + o.sub_y;
            const int mw = 96 * e.fine_col + e.sub_x, mh = 96 * e.fine_row + e.sub_y;
            rp->phase = e.raw_tag == 16 ? 6 : 0;
            bout_face_point(e, *rp, ow, oh);
            bout_refresh(i, movement, rng);
            op->phase = e.raw_tag == 16 ? 0 : 6;
            bout_face_point(o, *op, mw, mh);
            bout_refresh(oi, movement, rng);
            // Quirk kept: his word takes MY facing (`*(v417+8)` is me, L3621); the
            // capture has both words at fc5 at the first pick.
            op->word = with_facing(op->word, e.facing);
            rp->word |= kStaminaMask;
            e.frame = 0;
            return;
        }
        case 8:
            e.frame = 0;
            rp->phase = 1;
            return;
        default:   // 3, 6: waiting for the other side
            return;
    }
}

void OrderSystem::debug_stage_bout(std::size_t att, std::size_t def, std::uint32_t def_word,
                                   MovementSystem& movement, IRng& rng) {
    if (!world_.store) return;
    auto& all = world_.store->all_mutable();
    if (att >= all.size() || def >= all.size() || att == def) return;
    bout_erase(att, movement);
    bout_erase(def, movement);
    Entity& a = all[att];
    Entity& d = all[def];
    // In contact: the defender 10 px east of the attacker (phase 7's reach).
    d.fine_col = a.fine_col;
    d.fine_row = a.fine_row;
    d.sub_x = a.sub_x;
    d.sub_y = a.sub_y;
    bout_add_px(d, kBoutReach, 0);
    bout_push(att, static_cast<std::uint32_t>(def) + 1, a.facing, movement, rng);
    bout_push(def, static_cast<std::uint32_t>(att) + 1, a.facing, movement, rng);
    BoutRecord* ra = bout_of(att);
    BoutRecord* rd = bout_of(def);
    bout_face_point(a, *ra, 96 * d.fine_col + d.sub_x, 96 * d.fine_row + d.sub_y);
    bout_face_point(d, *rd, 96 * a.fine_col + a.sub_x, 96 * a.fine_row + a.sub_y);
    // (round 11): def_word bit 31 stages the attacker at the end of
    // a missed swing that asked for the sidestep (phase 2, kMissTurns | kSidestep): his next
    // update is 0x466240. The bit is not part of the defender's word.
    const bool stage_sidestep = (def_word & 0x80000000u) != 0;
    def_word &= 0x7FFFFFFFu;
    ra->phase = stage_sidestep ? 2 : 0;
    rd->phase = 6;
    ra->word = with_facing(kStaminaMask, a.facing);
    if (stage_sidestep) ra->word |= kMissTurns | kSidestep;
    rd->word = with_facing(def_word, d.facing);
    const BoutTables t = bout_tables(movement);
    a.action = 2;
    a.frame = 0;
    d.action = outcome(def_word) == 2 ? 23 : outcome(def_word) == 1 ? 45 : 2;
    if (t.actions) {
        a.anim_id = t.actions->anim_for(a.anim_set, a.action);
        d.anim_id = t.actions->anim_for(d.anim_set, d.action);
    }
    d.frame = static_cast<std::uint8_t>(bout_anim_frames(t, d.anim_id, d.facing) - 1);
    if (stage_sidestep) a.frame = static_cast<std::uint8_t>(bout_anim_frames(t, a.anim_id, a.facing) - 1);
}
void OrderSystem::debug_stage_lone_bout(std::size_t i, std::uint32_t word, MovementSystem& movement,
                                        IRng& rng) {
    if (!world_.store || i >= world_.store->all().size()) return;
    bout_erase(i, movement);
    bout_push(i, 0, world_.store->all()[i].facing, movement, rng);
    if (BoutRecord* r = bout_of(i)) r->word = with_facing(word, world_.store->all()[i].facing);
}
void OrderSystem::tick_bouts(MovementSystem& movement, IRng& rng) {
    if (bouts_.empty() || !world_.store) return;
    bout_order_scratch_.clear();
    for (const BoutRecord& r : bouts_) bout_order_scratch_.push_back(r.self);
    for (std::uint32_t i : bout_order_scratch_)
        if (bout_of(i)) bout_update(i, movement, rng);
}

}  // namespace goc::core
