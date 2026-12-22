// / (FBI): the F.B.I. agent pool.
//
// Retail's F.B.I. department (game[168], 0x1A8) keeps its class-19 agents (0x94 objects, vtable
// 0x77E000) on the list +0xD8 (count +0xE4); an investigation takes one (0x4F6BC0: rand(0x158) %
// count) into a 0xC8 detail (0x585A80 over the 0x427E60 copy), and the detail's disband gives him
// back at the pool tail (0x580360 LABEL_183, 0x427F20). The agent is a record here, not an entity:
// nothing reads a pool agent as a street person (no per-tick Update; the pool is walked by its
// weekly 0x5D1EC0 and the daily countdown 0x429750 only), and the copy rules are field lists.
//
// What a copy keeps: the person base, +0x70 and +0x73 of the stat quartet (0x427E60,
// 0x427F20), the attitudes; the detail's +0x71 / +0x72 stay at the ctor's zero. Not modelled: the
// +0x90 nibble countdowns (0x429750; no draw, nothing reads them).
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "data/xtx/constants.h"

namespace goc::core {

struct FbiAgent {
    std::uint32_t id = 0;                      // the person's global entity id
    std::uint16_t sprite_row = 0;              // appearance row
    std::uint8_t anim_id = 0;
    std::uint8_t first_name = 0, second_name = 0, ethnic = 0, gender_bit = 0;
    std::uint32_t face_bits = 0;
    std::uint16_t fine_col = 0, fine_row = 0;  // where he stands (0x5D1EC0's SetPos)
    std::uint8_t home_col = 0, home_row = 0;   // +0x3E / +0x3F
    std::array<std::uint8_t, 4> quartet{};     // +0x70 skill, +0x71, +0x72, +0x73 weapon
    std::uint8_t anim_set = 0;                 // +0x58
    std::array<std::uint8_t, 4> hostility{}, fear{}, crime{};   // +0x18 / +0x1C / +0x20 per gang
};

// One live investigation detail (+0xB8 list, class 20), in list order: the crime it works (+0xBC)
// and the agent copy 0x585A80 took (+0x71 / +0x72 = 0).
struct FbiDetailRec {
    // The object's identity, what the crime's +0x2C holds (CrimeEvent::investigator_index1 of an
    // F.B.I. crime; 0x80000000 | counter, so it never equals an entity index + 1).
    std::uint32_t id = 0;
    std::uint32_t crime_serial = 0;
    FbiAgent agent;
    // A RAID detail (0x4F6ED0: the lead agent in `agent`, up to seven more
    // drafted from the pool into `men`, the detail's +0x94 list, in draft order). It sits on the same
    // +0xB8 list as the investigation details, and gives them all back to the pool tail at its disband.
    bool raid = false;
    std::vector<FbiAgent> men;
    // (a): the agents' bodies on the street while the raid is out (entity
    // index + 1; the lead first, then the men in draft order; empty when no squad mustered).
    // Retail's agents are objects the whole time; the recode's pool holds records, so the dispatch
    // makes a body for each (World::fbi_raid_bodies) and the disband retires them.
    std::vector<std::uint32_t> bodies;
    // 0x4F6ED0 L337: +0xB4, even for a detail whose squad never musters. GOCS v298.
    std::uint32_t car_index1 = 0;
};

// The source_section a raid body carries (Entity::source_section): the runtime cohort (0xFE, as the
// weekly population spawns), which the save rebuilds before the positional records; a retired one is
// told by its tag 19 / 20 and `detached`.
constexpr std::uint8_t kFbiBodySource = 0xFE;

// 0x427E60 / 0x427F20: what an agent keeps across a pool -> detail -> pool trip.
inline void fbi_agent_copy_quartet(FbiAgent& a) {
    a.quartet[1] = 0;   // +0x71 / +0x72: only +0x70 and +0x73 are copied (0x427E60)
    a.quartet[2] = 0;
}

// 0x425430, the agent roll (vtable 0x77E000 vt+0x0C), after the person base 0x5D1FB0 / 0x58DD20 /
// 0x666CC0 (their draws are the and are not taken, as for the constable roll):
//   +0x70 = rand(0x13B) % 128 + base (opponents byte city+0x25BD: 2 -> 128, other non-zero ->
//           100, 0 -> 80); +0x71 = rand(0x237) % 36 + 20; +0x72 = rand(0x238) % 36 + 20;
//   weapon +0x73: +0x70 >= 0xAA -> (< 0xD2 ? 2 : 3), else 9; +0x58 := +0x73;
//   k = 0..3: hostility (0x5A2C50) = (C[45] + rand(0x13C) % C[44]) & 0xFF; fear (0x5A42E0) =
//   clamp(rand(0x13D) % C[22] + C[23], 0, 255); +0x20 (0x429630) = (C[75] + h - f) & 0xFF.
// Eleven draws in this order: `stat` takes the first three, `attitude` the eight after them.
template <class StatNext, class AttitudeNext>
void roll_fbi_agent(FbiAgent& a, int difficulty, const data::GameConstants* constants,
                    StatNext&& stat, AttitudeNext&& attitude) {
    const std::uint32_t base = difficulty == 2 ? 128u : (difficulty != 0 ? 100u : 80u);
    const std::uint8_t melee = static_cast<std::uint8_t>(stat() % 128u + base);
    a.quartet[0] = melee;
    a.quartet[1] = static_cast<std::uint8_t>(stat() % 36u + 20u);
    a.quartet[2] = static_cast<std::uint8_t>(stat() % 36u + 20u);
    a.quartet[3] = melee >= 0xAA ? (melee < 0xD2 ? 2 : 3) : 9;
    a.anim_set = a.quartet[3];
    // The divisors are signed idivs of a draw that is never negative (the reading); a range
    // of 0 is retail's divide fault, guarded to 1 here as for the constable roll.
    const auto range = [](std::int32_t r) {
        if (r == 0) return std::uint32_t{1};
        return r < 0 ? static_cast<std::uint32_t>(-static_cast<std::int64_t>(r))
                     : static_cast<std::uint32_t>(r);
    };
    const std::uint32_t host_range = range(data::constant_or(constants, 44, 256));
    const std::int32_t host_base = data::constant_or(constants, 45, 0);
    const std::uint32_t fear_range = range(data::constant_or(constants, 22, 128));
    const std::int32_t fear_base = data::constant_or(constants, 23, 0);
    const std::int32_t squeal_base =
        data::constant_or(constants, data::GameConstants::kFbiSquealBase, 250);
    for (std::size_t k = 0; k < 4; ++k) {
        const std::int32_t h =
            (host_base + static_cast<std::int32_t>(attitude() % host_range)) & 0xFF;
        std::int32_t f = static_cast<std::int32_t>(attitude() % fear_range) + fear_base;
        f = f < 0 ? 0 : (f > 255 ? 255 : f);
        a.hostility[k] = static_cast<std::uint8_t>(h);
        a.fear[k] = static_cast<std::uint8_t>(f);
        a.crime[k] = static_cast<std::uint8_t>((squeal_base + h - f) & 0xFF);
    }
}

}  // namespace goc::core
