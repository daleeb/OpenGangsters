// (PT3): the hood's long-gun pose. The person sprite word
// +0x0C (Entity::sprite_row) is 4 * outfit group + variant; in every PeopleSprites*.dat the
// four rows of a group differ in layer 19 only - variant 0 has no layer-19 part, variants
// 1-3 add a carried case (all 408 groups of the 1,632 rows; drawn: slot 0 a violin case,
// 1 a briefcase, 2 a white parcel). The rifle a walker shows in anims 1-4 is NOT this layer:
// it belongs to the animation (Actions anim_for(anim_set, action)). Retail keeps the variant in
// the person byte +0x60 and folds it into +0x0C at every write below; the recode keeps it
// in the row's low two bits only (no reader of +0x60 apart from these writers).
#pragma once

#include <cstdint>

#include "core/entity/entity.h"
#include "core/rng/rng.h"

namespace goc::core {

// The fold every writer ends with: +0x0C := (+0x0C - +0x0C % 4) + +0x60 (the word read
// movsx; rows are below 0x8000, so the C remainder is the low two bits).
inline void set_pose_variant(Entity& e, std::uint8_t variant) {
    e.sprite_row = static_cast<std::uint16_t>((e.sprite_row & ~3u) + (variant & 3u));
}

// Hood_SetWeapon 0x6F9970 (06F/006F9970.txt; thunk 0x402EAF): codes 0, 4, 5, 9, 10, 11 are
// stored with +0x60 := 0; 1 / 2 / 3 (rifle, shotgun, tommy gun) are stored with +0x60 :=
// rand(0x265) % 3 + 1; any other code stores 0 and +0x60 := 0. Then the fold. One draw for
// a long gun, none otherwise. Callers: the AI dispatch 0x6DBFE0, the human's crew-head
// arming 0x494410, the return to base 0x4E0AB0 (code 0).
inline void hood_set_weapon(Entity& e, std::uint8_t code, IRng& rng) {
    std::uint8_t variant = 0;
    switch (code) {
        case 0: case 4: case 5: case 9: case 10: case 11:
            e.weapon = code;
            break;
        case 1: case 2: case 3:
            e.weapon = code;
            variant = static_cast<std::uint8_t>(rng.next_u32() % 3u + 1u);
            break;
        default:
            e.weapon = 0;
            break;
    }
    set_pose_variant(e, variant);
}

// Person_DropWeapon 0x6F8D70's tail (@0x6F8EC5-@0x6F8F3E): an inlined SetWeapon(0) (eax is
// 0 at the switch, so its long-gun arm never runs and nothing is drawn): +0xC4 := 0, +0x60
// := 0, the fold. The stock return before it is World::drop_weapon_stock.
inline void hood_drop_weapon(Entity& e) {
    e.weapon = 0;
    set_pose_variant(e, 0);
}

// The hood randomizers' pose roll, 0x6F1BE0 / 0x6F1CD0 after the Character Generation fill
// 0x4F2730 (@0x6F1C15-@0x6F1C70): +0x60 := 0 when +0xC4 is 9 or 10 (a pistol or twin
// pistols), else rand(0x184) % 3 + 1; then the fold. A new hood's +0xC4 is the ctor's 0
// (0x6F1AC0 @0x6F1B33), so a freshly made hood shows the long gun until his first SetWeapon
// (the hire 0x6D8D10 zeroes +0xC4 but leaves +0x60 and +0x0C). The draw source is any
// callable returning a u32 (the generator's private stream, or IRng).
template <class Next>
void hood_roll_pose_fn(Entity& e, Next&& next) {
    std::uint8_t variant = 0;
    if (e.weapon != 9 && e.weapon != 10) variant = static_cast<std::uint8_t>(next() % 3u + 1u);
    set_pose_variant(e, variant);
}

inline void hood_roll_pose(Entity& e, IRng& rng) {
    hood_roll_pose_fn(e, [&rng]() { return rng.next_u32(); });
}

}  // namespace goc::core
