// The combat goal choreography of the base
// person executor 0x5D2740 — the person-on-fire goal (type 9, setter
// 0x5DC080), the flee goal's geometry (type 5, setter 0x5DBF30; the
// OrderSystem drives the walk) and the miss-path bullet-impact puff
// (0x6201F0). Close combat never kills (§1.7, stands): there is no
// lethal coup de grace to port.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"

namespace goc::data {
class ActionsTable;
}

namespace goc::core {

class MovementSystem;
class CivilianDirector;

// ---- the person on fire (goal 9) --------------------------------------------
// The escape finder of 0x5DC080: 0x6064C0 (inside a class 1..11 building?)
// then 0x6071E0 (the door onto pavement, CivilianDirector::door_exit).
struct BurnEnv {
    const CityGrid* grid = nullptr;
    const MovementSystem* movement = nullptr;
    const CivilianDirector* civilians = nullptr;
    // The person dies at once through the Die (vt+0x30), no state 4, no draws.
    // Two retail sources: 0x5DC080 (@0x5DC0AF-@0x5DC0B7) `dword_902860 == 7`, the
    // host's primary language id = LANG_GERMAN (GetSystemDefaultLangID() & 0x3FF at start,
    // 0x729EF0), read before the order block and every draw; and the command's
    // vt+0x90 0x6E1140 (`return this->vt+0x30(this)`, no callees), on every host.
    bool die_at_once = false;
};

// 0x5DC080 (vt+0x90 of every person class): a LIVE person catches fire.
// Life state 4 (Burning) is not alive (`p+0x24 & 0x38000000`), so `alive`
// drops at once and Entity::burning starts the run: inside a building the
// direction is the sign of (door point - pos) with sub = rng(0x2A4)%96 /
// rng(0x2A5)%96 — no door = instant death; on the street rng(0x1D7)%3-1 /
// rng(0x1D8)%3-1, forced non-zero; then the timer rng(0x2A6)%100. A German host
// (dword_902860 == 7) and the command's own vt+0x90 take BurnEnv::die_at_once: the Die
// at once, no draw. Returns false when the person was not alive.
// No door (or die_at_once) = the Die at once: *no_door is set and the CALLER runs
// OrderSystem::die (the no-door man stays in the burning state for it). With no_door null the
// die_at_once arm writes the body at once (the legacy fold).
bool set_on_fire(Entity& e, const BurnEnv& env, IRng& rng, bool* no_door = nullptr);

// 0x5D2740 case 9, one person update (heavy tick): timer >= 100 -> Die; else timer += tickSpeed and
// step along (burn_dx, burn_dy); a crossing into a missing / built / shape > 0x36 cell is a Die too.
// The Die is the CALLER's (died receives the indices in store order: the burning state is
// left standing for OrderSystem::die). Returns the number of Dies asked for this pass.
// Movement (optional) supplies the anim bank for the stride and the frame wrap.
int tick_burning(std::vector<Entity>& all, const CityGrid* grid, int tick_scale,
                 std::vector<std::size_t>* died = nullptr,
                 const MovementSystem* movement = nullptr);

// 0x5DB940, vt+0x30 of the person classes (the gang persons' 0x4633F0
// only zeroes +0xA4 first): Die from life state 0 or 4. The fall direction: the
// Walk goal's step (no draw), else rng(0x1CC/0x1CA)%3-1, rng(0x1CD/0x1CB)%3-1,
// then the octant rotated by rng(0x1CE)%3-1, then the road shape clamp
// (rng 0x1CF..0x1D6). vt+0x80 draws rng(0x296) and picks the row: rng(0x1C9)%8 ->
// 23 24 25 26 28 29 30 31 (animSet 12: 23, no draw). Reduction kept (the): the
// stimulus vt+0x88(5,2,21,0) has no person-side mailbox here (see witness.h). The rows 38 / 39 /
// 40 / 41 DO have non-zero rate bytes (-1 / -2), so a fall slides (tick_falling). Returns false when the
// state guard refuses him. `walk_dx/dy`: the Walk goal's step, both 0 = no Walk.
// `has_walk` = a Walk goal exists (0x5DB940): its step is taken as is, even
// (0, 0), with no draw; a nonzero step implies it. The fall direction is kept in fall_dx / fall_dy
//A (0, 0) result keeps the facing (0x5D7A50 case 4), and `actions` (when
// loaded) gives the new anim row 0x48A750(set, action) (0x5D7110).
bool person_die_drift(Entity& e, const CityGrid* grid, int walk_dx, int walk_dy,
                      IRng& rng, bool has_walk = false,
                      const data::ActionsTable* actions = nullptr);

// One heavy tick of the fall (0x5D2740 / 0x6F22D0 case 4): frame += tickSpeed; at the
// fall row's last frame (nFrames - 1) a normal man turns to the death row (action 13, a second
// pass) and a burnt man (animSet 12) ends; at the death row's last frame the fall ends. The fall
// rows are 10 frames and the death row 9 (Actions rows 38..48 / 55, anim atlas) when no
// anim bank is loaded. A fall that ends is reported in `ended` (store order); `arm12` is the
// animSet-12 arm (Msg_Dead, no death-book record).
inline constexpr int kFallFrames = 10;
inline constexpr int kDeathRowFrames = 9;
struct FallEnd {
    std::size_t index = 0;
    bool arm12 = false;
};
// And every update the SLIDE, before the end test: tickSpeed x the signed rate byte of
// the anim bank at (row, facing, the new frame) steps the body along (fall_dx, fall_dy) (0x5D2740
// case 4; the twins 0x6F22D0 / 0x516A70). A frame past the 10-byte rate block reads 0
// (R1, 0x58D150 L30). A step into a cell that does not exist stores nothing.
int tick_falling(std::vector<Entity>& all, int tick_scale,
                 std::vector<FallEnd>* ended = nullptr,
                 const MovementSystem* movement = nullptr, const CityGrid* grid = nullptr);
// The burning run's step is tickSpeed x the signed rate byte of the anim bank at
// (anim row, facing, frame) (0x5D2740 case 9), read from MovementSystem's
// PeopleSprites.dat shapes. kBurnStrideStock is the stock row-14 value (every rate byte is 4),
// used only when no bank is loaded (headless tests) or the frame is past the row.
inline constexpr int kBurnStrideStock = 4;
// The on-fire row's stock frame count (Actions row 12, column 1 = anim 14: 8 facings x 12 frames).
inline constexpr int kBurnFramesStock = 12;

// ---- the bullet-impact puff (0x6201F0) -------------------------------------
// A miss (or a 0..2 wound) spawns one type-7 world object at the TARGET's
// cell: ctor 0x43E100 variant rng(0x2E6)%3, lifetime +0x0C = 32 ticks; sub
// = the target's sub +- rng(0x273/0x274)%48 - 24, clamped 0..95; on the
// city effect list +0x164. No sim effect (no stagger / slow).
struct ImpactPuff {
    std::uint16_t col = 0, row = 0;
    std::int8_t sub_x = 48, sub_y = 48;
    std::uint8_t variant = 0;   // 0..2
    std::int16_t life = 32;     // ticks left
};
ImpactPuff spawn_impact_puff(const Entity& target, IRng& rng);

// The flee goal's end test (0x5D2740 L2340): |Δ| > 960 sub-px (10 cells) on
// either axis from the threat.
bool flee_far_enough(const Entity& e, const Entity& threat);

}  // namespace goc::core
