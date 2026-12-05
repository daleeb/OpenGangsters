// (4A) / the person's "is armed" tests and the roster staff walk, as retail
// reads them.
//
// vt+0x148 per class (vtable reads): hood 0x6F9AA0 = his own +0xC4 weapon byte in
// {1, 2, 3, 9, 10}; crew head / lieutenant 0x4E0950 = armed himself (0x4071A3 = 0x6F9AA0), or
// `(1 + men) / 2 < armed men` over his +0x114 list (his own vt+0x148 each); command / accountant
// / lawyer: slot 0 (never called). Police (0x7127B0 / 0x42BE60 / 0x589BB0) are not read here:
// no caller asks a policeman, and they answer false.
//
// The +0x114 staff list is the persons whose +0xBC (Entity::head_index1) names the
// head, in store order (the street look's walk, street_look.cpp). Dead men are counted out, as
// World::look_armed does (retail's walk is the list as stored: settles whether the Die
// takes a man off it).
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/entity/person_class.h"

namespace goc::core {

// 0x6F9AA0.
inline bool carries_gun(const Entity& e) {
    const int w = e.weapon;
    return w == 1 || w == 2 || w == 3 || w == 9 || w == 10;
}

// The +0x114 list of `head1`: entity index + 1 of every live person whose head_index1 is him.
inline std::vector<std::uint32_t> roster_staff(const std::vector<Entity>& all,
                                               std::uint32_t head1) {
    std::vector<std::uint32_t> out;
    if (head1 == 0) return out;
    for (std::size_t k = 0; k < all.size(); ++k)
        if (all[k].kind == EntityKind::Person && all[k].alive && all[k].head_index1 == head1)
            out.push_back(static_cast<std::uint32_t>(k) + 1);
    return out;
}

// vt+0x148 of the person `index1`.
inline bool vt148_armed(const std::vector<Entity>& all, std::uint32_t index1,
                        const GangCommands* cmd, int depth = 0) {
    if (index1 == 0 || index1 > all.size()) return false;
    const Entity& e = all[index1 - 1];
    switch (person_class(e, index1, cmd)) {
        case 29:
            return carries_gun(e);
        case 28:
        case 31: {
            if (carries_gun(e)) return true;                // 0x4E0950 L22 / L57: v2 = 1, v3 = 1
            if (depth > 2) return false;
            const std::vector<std::uint32_t> men = roster_staff(all, index1);
            int v3 = 1, v2 = 0;
            for (const std::uint32_t m : men) {
                ++v3;
                if (vt148_armed(all, m, cmd, depth + 1)) ++v2;
            }
            return v3 / 2 < v2;                              // integer divide (L28 / L50)
        }
        default:
            return false;                                    // slot 0 / police not read
    }
}

}  // namespace goc::core
