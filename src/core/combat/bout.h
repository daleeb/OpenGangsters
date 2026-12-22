// Close combat, the goal-13 exchange. Pure
// ports of the move picker 0x465330 and the hit applier 0x465C20 with the
// opposed test 0x465150 they run, plus the event-frame gate 0x6AC6D0. The
// phase machine that drives them lives in OrderSystem (order_bout.cpp).
//
// The goal record: +5 type 13, +8 opponent, +12 phase, +13 move,
// +14 trigger / wait, +15 Cart row, +0x10 the one state word. Both functions
// take `record + 8`, so their "+5/+6/+7/+8" are +13/+14/+15/+0x10.
//
// The coup de grace does not kill: 0x465C20 has no death call, and the goal
// end only copies the outcome bits into p+0x64 bits 20-21.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/move/movement.h"
#include "core/rng/rng.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"

namespace goc::core {

// The state word at record+0x10. Bits: 0 front (facing difference 2..6),
// 1 sidestep request, 2 copied by notify 13 (no reader found), 3-7 facing,
// 8 missTurns, 9 hit, 10-13 stamina, 14-15 outcome (0 up, 1 knees, 2 down).
namespace bout_word {
inline constexpr std::uint32_t kFront = 1u, kSidestep = 2u, kBit2 = 4u;
inline constexpr std::uint32_t kFacingMask = 0xF8u;
inline constexpr std::uint32_t kMissTurns = 0x100u, kHit = 0x200u;
inline constexpr std::uint32_t kStaminaMask = 0x3C00u;   // starts full, 0x5DE3B0
inline constexpr std::uint32_t kOutcomeMask = 0xC000u;
inline int facing(std::uint32_t w) { return static_cast<int>((w >> 3) & 0x1Fu); }
inline int stamina(std::uint32_t w) { return static_cast<int>((w >> 10) & 0xFu); }
inline int outcome(std::uint32_t w) { return static_cast<int>((w >> 14) & 3u); }
inline std::uint32_t with_facing(std::uint32_t w, int f) {
    return (w & ~kFacingMask) | ((static_cast<std::uint32_t>(f) << 3) & kFacingMask);
}
inline std::uint32_t with_outcome(std::uint32_t w, int o) {
    return (w & ~kOutcomeMask) | (static_cast<std::uint32_t>(o & 3) << 14);
}
}  // namespace bout_word

// One fighter's goal-13 record. `self` is the owner's entity index, `opp1` the
// opponent's index + 1 (0 = none, phase 7 re-targets). The recode has no goal
// stack, so the walk goal 0x466240 pushes on top is `step_*`: while either is
// non-zero the fighter's top goal is NOT 13, which is what the opponent's
// mirror check in 0x5D2740 case 0xD reads.
struct BoutRecord {
    std::uint32_t self = 0;
    std::uint32_t opp1 = 0;
    std::uint8_t phase = 7;
    std::uint8_t move = 0;
    std::uint8_t trigger = 0;
    std::uint8_t cart_row = 0;
    std::uint32_t word = bout_word::kStaminaMask;
    std::int16_t step_x = 0, step_y = 0;   // px left of the walk on top
    std::uint16_t age = 0;                 // updates so far (telemetry, saturating: no cap)
    // (B: no prior set is kept; the v60 tail's byte is written 0 and read past.)
    std::uint8_t flip = 0;                 // retail person +0x10 (0x5D7FA0's t8f)
    std::uint16_t cued = 0xFFFF;           // action<<8|frame of the last event cue
    // a: the Stop goal (type 1) 0x565C30 pushes: its signed 16-bit count (+8; the mode
    // byte +10 is 0 on every push this record takes, 0x5DE580's `0x565C30(0, n)`). stop_over: the
    // Stop sits ON TOP of a live goal 13 (0x4E1C90's cascade onto a fighting man), which resumes
    // when it ends; a phase kBoutRecover record is a Stop with no goal 13 under it. GOCS v233.
    std::int16_t stop_count = 0;
    bool stop_over = false;
    // (round 11): 0x466240 L97 pushes Stop(0, 1, *a2) (goal 12,
    // +8 count 1, +12 the opponent) UNDER the sidestep's walk goal: when the walk is over the
    // Stop is the top goal (not 13) for its two updates (case 0xC: face + draw, then the pop and
    // vt+0x80). GOCS v263 tail.
    bool stop12 = false;
    std::int16_t stop12_count = 0;
    std::uint32_t stop12_target1 = 0;
    // B (carry r13): the walk goal is ON TOP (0x466240's / 0x4653B0's). step_x / step_y are the
    // px left to its target; a walk that has landed on its target stays on the stack until his next
    // update (0x5D2740 case 2 L575 `0x408896` false: the pop and vt+0x80), so the flag, not
    // the counters, says the top goal is not 13. GOCS v286 placeholder tail: the landed walks only.
    bool walk_live = false;
    // B round 14 (carry r14): the router's goals 0x407068 -> 0x564060 -> 0x565120 push. An L-shaped
    // walk is TWO walk goals (the smaller axis first), so `legs` holds the absolute world px targets of the
    // goals still to run after the current one (step_x / step_y); `back` is the walk 0x466240 arm 2 pushes
    // UNDER goal 13 (0x405461 after 0x4030D5 pops the 13): it runs when the 13 pops (phase kBoutWalkBack, a
    // record with no goal 13). GOCS v287 placeholder tail.
    // +8/+9 are set by the creator and survive an axis reaching
    // its target before the other (0x5D2740). GOCS v298.
    std::int8_t gx = 0, gy = 0;
    void set_step_direction() {
        gx = static_cast<std::int8_t>((step_x > 0) - (step_x < 0));
        gy = static_cast<std::int8_t>((step_y > 0) - (step_y < 0));
    }
    struct WalkLeg {
        std::int32_t x = 0, y = 0;
        std::int8_t gx = 0, gy = 0;
    };
    std::vector<WalkLeg> legs;
    std::vector<WalkLeg> back;
    // Carry r15 (0x5D2740 case 2): the walk goal on top's speed byte (+16: 0 walk, 1 run). A goal pushed
    // by the router starts at 0 (bout_load_leg). GOCS v289 placeholder. (The person's +0x64 bit 1 that goes with it
    // is Entity::walk_bits since carry r16.)
    bool goal_run = false;
    // Carry r16 (0x5D2740 LABEL_121): the kerb park, Stop(0, 16) (sub_40124E = 0x565C30) pushed OVER the
    // walk goal on top. It runs as the record's Stop (stop_over, stop_count = its +8): at its end 0x5E0670 pops it
    // and vt+0x80 exposes the walk. GOCS v290 tail.
    bool park = false;
    // 0x565C30: the previous Stop's count under a beaten
    // reaction. Zero is a real count waiting to pop. GOCS v298.
    std::int16_t park_left = -1;
    bool top_is_13() const {
        return !stop_over && !stop12 && !walk_live && step_x == 0 && step_y == 0;
    }
};

// The Actions + PeopleSprites tables the two functions read. `shapes` is null
// in headless worlds with no bank, which falls back to kBoutFallbackFrames.
struct BoutTables {
    const data::CartTable* cart = nullptr;
    const data::HitDamageTables* hit = nullptr;
    const data::ActionsTable* actions = nullptr;
    const AnimBankShape* shapes = nullptr;
};

// Row 74 (animSet 0, action 16) ran 9 frames in the capture (t2284472..490);
// used only when no bank is loaded, so core tests do not need the asset.
inline constexpr int kBoutFallbackFrames = 9;
int bout_anim_frames(const BoutTables& t, int anim_row, int facing);

// 0x5D7FA0 for an 8-facing row: quantize the px delta, then the octant table.
void bout_face_point(Entity& e, BoutRecord& rec, int world_x, int world_y);

// 0x401613's normalisation: add px, sub stays 0..95, the cell carries.
void bout_add_px(Entity& e, int dx, int dy);

// 0x465150 with the row taken from the attacker's ANIM SET (0 fists 4, 1 -> 2,
// 2 -> 3, 3 -> 1, 4/5 -> 5, 9/10 -> 0, 0xB -> 6, others hit 0). Draws in order:
// defender class 0x155 (only outside 17/19/28/29/31), wobble 0x156, roll 0x157.
// `defender_command`: the defender is his gang's command object (class 30, which
// the @0x4651D4 table sends to the 0x155 arm).
bool bout_swing(const data::HitDamageTables& t, const Entity& attacker,
                const Entity& defender, IRng& rng, bool defender_command = false);

// 0x6AC6D0: is this frame of this action the event frame (+0xC5)?
bool bout_event_frame(int anim_set, int action, int frame);

// 0x465330. Mutates the attacker (facing, action, anim row) and both words; the
// early branch leaves a 5 px walk in rec.step_x / step_y. `opp_rec` is the opponent's top goal 13: the
// phase machine's mirror check guarantees it exists when a pick runs. Returns
// false on the early step-aside branch: phase stays 0 and no move was chosen.
bool bout_pick(const BoutTables& t, Entity& attacker, const Entity& opponent,
               BoutRecord& rec, BoutRecord& opp_rec, IRng& rng, bool opp_command = false);

// 0x465C20. `rec` is the defender's, `att_rec` the attacker's top goal 13 (null:
// the retail guard returns with no draw and no change). rec.move on entry is
// the attacker's move (notify 13 copied it); on exit it is the Cart result and
// rec.trigger the reaction anim's length.
void bout_apply(const BoutTables& t, Entity& defender, BoutRecord& rec,
                BoutRecord* att_rec, IRng& rng);

// 0x5D7110 L315's hood arm (classes 28 / 29 / 31, phase 7 with an opponent): set 0 when
// +0xB8 bit 1 is set (his last order ended, 0x4C5D70), else 11 when Fists <= Knives or
// +0x28 bit 0 (a woman), else rng(0x297) & 1 ? 4 : 5. the female bit
// is Entity::gender == 2 (0 unauthored / 1 male / 2 female); `gender & 1` read every man
// as a woman.
inline std::uint8_t bout_hood_set(const Entity& e, IRng& rng) {
    if (e.order_ended) return 0;
    if (e.skills_aux[1] <= e.skills_aux[4] || e.gender == 2) return 11;
    return (rng.next_u32() & 1u) == 0 ? 5 : 4;   // 0x297
}

}  // namespace goc::core
