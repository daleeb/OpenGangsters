// Fire + close-combat resolution — exact port of sub_516860/sub_6F7490 (fire),
// sub_465150 (CC swing) and the weapon-row maps sub_5A80A0/sub_465150.
// Pure functions over the XTX tables
// and an injected RNG; RNG call ORDER matches the original exactly
// (defender-class roll for civilians, then wobble, then hit roll, then damage).
#pragma once

#include <cstdint>

#include "core/rng/rng.h"
#include "data/xtx/combat_tables.h"

namespace goc::core {

class CityGrid;

enum class ShotResult { MissOrGraze, Killed };

// One released shot as the audio layer hears it. Retail plays the
// shooter's gunshot from its sound event when the firing cycle starts
// (SoundMgr_UpdateEntitySound 0x6A89D0, the person classes 0x10..0x22: not
// yet latched and the owner's anim frame +0x0F < 5, then the latch bit 0x10
// of ev+0x0A is set — ONE one-shot per firing cycle, no machine-gun spam,);
// the recode's firing cycle is the shoot goal's fire anim
// cycle (SHOOT-ANIM, one roll per cycle), so the feed carries one row per shot
// the resolver releases, positioned where the shooter stood when it fired.
struct ShotRelease {
    std::uint32_t shooter_index = 0;   // entity index
    std::uint32_t target_index1 = 0;   // entity index + 1
    std::uint8_t weapon = 0;           // weapon id (spec §4.1)
    std::uint16_t col = 0, row = 0;    // shooter fine cell at the release
    std::int8_t sub_x = 48, sub_y = 48;
};

// Weapon ids (spec §4.1): 1 rifle, 2 shotgun, 3 tommy, 4/5 bat/crowbar,
// 9 pistol, 10 twin pistols, 11 knife, 0 fists (melee only).
int fire_weapon_row(int weapon_id);   // sub_5A80A0 map; -1 = no table row
int cc_weapon_row(int weapon_id);     // sub_465150 map (fists -> row 4)

// Euclidean distance in cells over fine coords + signed sub-cell offsets
// (sub_60ACF0 / 96).
int range_cells(int col_a, int row_a, int sub_ax, int sub_ay,
                int col_b, int row_b, int sub_bx, int sub_by);

// Skill byte (0..255) -> combat class 1..33 ((skill >> 3) + 1).
inline int skill_class(int skill_byte) { return (skill_byte >> 3) + 1; }
// Civilian defender class: rng()&3 + 1 (consumes one RNG draw).
inline int civilian_class(IRng& rng) {
    return static_cast<int>(rng.next_u32() & 3u) + 1;
}

// Closed-form hit chance for a given morale wobble (80..119); the roll
// 1..100 must be < chance. Exposed for tests/analytics.
int hit_chance(const data::HitDamageTables& t, int atk_class, int def_class,
               int weapon_row, int range, int wobble);

// One released shot (sub_516860/sub_6F7490): wound classes 0..2 behave like a
// miss (bullet impact only); 3/4 kill. RNG draws: wobble, hit roll, [damage].
ShotResult fire_shot(const data::HitDamageTables& t, int atk_class, int def_class,
                     int weapon_id, int range, IRng& rng);

// One opposed close-combat swing (sub_465150): returns true when the swing
// lands (outcome move selection is the exchange resolver's job).
bool cc_swing(const data::HitDamageTables& t, int atk_class, int def_class,
              int weapon_in_hand, int range, IRng& rng);

// Line of sight (los_ClearLine 0x609200 + the Bresenham cell-walkers
// 0x6092D0 X-major / 0x609410 Y-major, exact port): the ray is traced at
// eighth-cell resolution between the two positions and every cell it
// crosses (endpoints included) must be open ground — GetType() <= 0, i.e.
// grid type 0; any built cell (types 1..13) blocks. Same-cell endpoints
// are always clear. Positions are fine cells + signed sub-cell px (0..95).
// NOTE the original derives endpoint B's eighth-row from B's sub_X (the
// ebp register is not reloaded @0x60925E) — quirk kept for exactness.
bool los_clear(const CityGrid& grid, int col_a, int row_a, int sub_ax,
               int sub_ay, int col_b, int row_b, int sub_bx, int sub_by);

// SHOOT-ANIM: the shoot goal's anim rows (Actions.xtx rows 1 rifle, 2 shotgun,
// 3 tommy, 9 pistol, 10 twin pistols x columns 6 "get out" / 8 "use 2" (aim) / 7 "use"
// (fire) / 10 "put away") and their PeopleSprites bank shape (facings, frames; identical
// across the four banks): draw 57 / 57 / 56 / 67 / 70 (8 facings; 10, 10, 10, 2, 2
// frames), aim 64 / 64 / 63 / 65 / 66 (16 facings, 1 frame), fire 60 / 59 / 58 / 68 / 71
// (16 facings; 8, 8, 2, 7, 6 frames), put away 62 / 62 / 61 / 69 / 72 (8 facings; 10, 10,
// 10, 2, 2 frames). The bank is the authority when loaded; this table stands in for
// headless worlds with no bank (MovementSystem::anim_frames falls back to 8 there).
// Returns false for any other row.
inline bool shoot_anim_shape(int anim_id, int& facings, int& frames) {
    switch (anim_id) {
        case 56: case 57: case 61: case 62: facings = 8; frames = 10; return true;
        case 67: case 69: case 70: case 72: facings = 8; frames = 2; return true;
        case 81: facings = 8; frames = 13; return true;   // The throw row (action 11)
        case 63: case 64: case 65: case 66: facings = 16; frames = 1; return true;
        case 58: facings = 16; frames = 2; return true;
        case 59: case 60: facings = 16; frames = 8; return true;
        case 68: facings = 16; frames = 7; return true;
        case 71: facings = 16; frames = 6; return true;
        default: return false;
    }
}
// The same rows by (animSet, action) for worlds with no Actions table loaded: -1 off them.
inline int shoot_anim_row(int anim_set, int action) {
    const int col = action == 6 ? 0 : action == 7 ? 1 : action == 8 ? 2 : action == 10 ? 3 : -1;
    if (col < 0) return -1;
    static constexpr int kRows[5][4] = {
        {57, 60, 64, 62}, {57, 59, 64, 62}, {56, 58, 63, 61}, {67, 68, 65, 69}, {70, 71, 66, 72}};
    switch (anim_set) {
        case 1: return kRows[0][col];
        case 2: return kRows[1][col];
        case 3: return kRows[2][col];
        case 9: return kRows[3][col];
        case 10: return kRows[4][col];
        default: return -1;
    }
}

// Per-weapon fire cadence in BASE sim ticks between released shots: the legacy stand-in,
// which SHOOT-ANIM retired from both gunfire sites (the shoot goal's anim phases pace the
// roll now, OrderSystem::shoot_goal). The 0x6AC6D0 gate frames named here (rifle /
// shotgun frame 5 of 8, tommy 1 of 2, pistol 1 of 7, twin pistols 0 AND 3 of 6) only
// bump the event counter +0xC5 (the gunshot sound's cue); the roll 0x6F7490 runs once per
// fire cycle, at the wrap (0x6F22D0 case 3 phase 3).
inline int fire_cadence_ticks(int weapon_id) {
    switch (weapon_id) {
        case 1: case 2: return 16;   // rifle / shotgun: 8-frame cycle
        case 3: return 4;            // tommy: 2-frame cycle (fastest)
        case 9: return 14;           // pistol: 7-frame cycle
        case 10: return 6;           // twins: 6-frame cycle, 2 releases
        default: return 12;          // non-firearms keep the legacy cadence
    }
}

// Per-weapon chase range in cells (the shoot
// phase pursues when range exceeds this; shots release anywhere inside
// the hit table's 8 range bands).
inline int weapon_chase_range(int weapon_id) {
    switch (weapon_id) {
        case 1: return 4;    // rifle
        case 2: return 2;    // shotgun
        case 3: return 4;    // tommy
        case 9: return 1;    // pistol
        case 10: return 3;   // twin pistols
        // 4B: 0x6F22D0 switches on +0xC4 with arms for 1 / 2 / 3 / 9 / 10
        // only; any other code (0 = no gun, a bat, a knife) takes the default v39 = 0, never in
        // reach: the roll is followed by phase 4 (the run at him).
        default: return -1;
    }
}

}  // namespace goc::core
