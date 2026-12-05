// (PT10): the constable's randomizer, vt+0x0C 0x516240
// (051/00516240.txt), which the sergeant's vt+0x0C 0x743C70 calls before it re-tags 18. After
// the civilian base 0x5D1FB0 (the face, +0x60, the appearance pick and its own attitude pairs)
// and the home pick 0x58DD20 / the appearance pick 0x666CC0, it rolls the stat quartet
// +0x70..+0x73 by the AI difficulty byte city+0x25BD and the four attitude pairs:
//
//   difficulty 0       : +0x70 = rand(0x1DF) % 192,        +0x71 / +0x72 = rand % 26 + 5
//   difficulty 2       : +0x70 = |rand(0x1DF)| & 0xFF,      +0x71 / +0x72 = rand % 41 + 15
//   any other (1, 3)   : +0x70 = rand(0x1DF) % 220,        +0x71 / +0x72 = rand % 36 + 5
//   weapon +0x73       : +0x70 >= 0x9F rifle 1, >= 0x3F shotgun 2, else pistol 9
//   k = 0..3           : vt+0x68 = 0x5A2C50, hostility +0x18+k := (Constants[45] +
//                        rand(0x1E0) % Constants[44]) as a byte (POLICE_HOSTILITY base / range);
//                        0x5A42E0, fear +0x1C+k := rand(0x1E1) % Constants[18] + Constants[19],
//                        clamped 0..255 (POLICE_FEAR range / base); 0x5A43B0, the +0x20 byte :=
//                        vt+0x78(k): the constable's 0x51B110 = Constants[71] (POLICE_SQUEAL_BASE,
//                        dword_9027A8) + hostility - fear, the sergeant's 0x74A900 = hostility -
//                        fear - 6, each as a byte
//   last line          : +0x58 := +0x73 (@0x516441; PT8): the weapon's anim set
//
// Three draws for the quartet, then two per k: eleven in all, in this order. The draw source is
// any callable returning a u32 (World's stream or the generator's); `stat` takes the first three
// and `attitude` the eight after them (one callable may serve both).
#pragma once

#include <cstdint>

#include "core/entity/entity.h"
#include "data/xtx/constants.h"

namespace goc::core {

inline std::uint8_t police_weapon_for(std::uint8_t melee) {
    return melee >= 0x9F ? 1 : (melee >= 0x3F ? 2 : 9);   // 0x516240
}

template <class StatNext, class AttitudeNext>
void roll_police_officer(Entity& e, int difficulty, const data::GameConstants* constants,
                         bool sergeant, StatNext&& stat, AttitudeNext&& attitude) {
    std::uint32_t span = 36, base = 5;   // the else arm (difficulty 1 and 3)
    std::uint8_t melee = 0;
    if (difficulty == 0) {
        melee = static_cast<std::uint8_t>(stat() % 192u);
        span = 26;
    } else if (difficulty == 2) {
        // abs(rand) & 0xFF with the sign folded back (@0x516374): rand is never negative.
        melee = static_cast<std::uint8_t>(stat() & 0xFFu);
        span = 41;
        base = 15;
    } else {
        melee = static_cast<std::uint8_t>(stat() % 220u);
    }
    e.police_stats[0] = melee;
    e.police_stats[3] = police_weapon_for(melee);
    e.police_stats[1] = static_cast<std::uint8_t>(stat() % span + base);   // rand(0x2CD)
    e.police_stats[2] = static_cast<std::uint8_t>(stat() % span + base);   // rand(0x2CE)

    // Both divisors are signed idivs (`idiv dword_902840` @0x5163E8, `idiv
    // dword_9027F4` @0x516406) of a draw that is never negative, so a negative modded range
    // gives r % |range| (the x86 remainder keeps the dividend's sign). A range of 0 is retail's
    // divide fault (a crash); the guard stays as a deliberate non-crash.
    const auto range = [](std::int32_t r) {
        if (r == 0) return std::uint32_t{1};
        return r < 0 ? static_cast<std::uint32_t>(-static_cast<std::int64_t>(r))
                     : static_cast<std::uint32_t>(r);
    };
    const std::uint32_t host_range = range(data::constant_or(constants, 44, 256));
    const std::int32_t host_base = data::constant_or(constants, 45, 0);
    const std::uint32_t fear_range = range(data::constant_or(constants, 18, 128));
    const std::int32_t fear_base = data::constant_or(constants, 19, 0);
    const std::int32_t squeal_base = data::constant_or(constants, 71, 200);
    for (std::size_t k = 0; k < 4; ++k) {
        const std::int32_t h =
            (host_base + static_cast<std::int32_t>(attitude() % host_range)) & 0xFF;
        std::int32_t f = static_cast<std::int32_t>(attitude() % fear_range) + fear_base;
        f = f < 0 ? 0 : (f > 255 ? 255 : f);
        e.attitude_hostility[k] = static_cast<std::uint8_t>(h);
        e.attitude_fear[k] = static_cast<std::uint8_t>(f);
        e.attitude_crime[k] =
            static_cast<std::uint8_t>((sergeant ? h - f - 6 : squeal_base + h - f) & 0xFF);
    }
    e.anim_set = e.police_stats[3];   // @0x516441 +0x58 := +0x73
}

}  // namespace goc::core
