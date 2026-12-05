// The team pool's man pick, 0x49B540 (thunk 0x401BBD), called only by the commit
// 0x48FF60 (human 0x6D6860 and AI 0x6D4690 alike).
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"

namespace goc::core {

// byte_79D538[kind] (exe .data): the skill-mask tier a kind's crew is picked by. Kinds 7, 17,
// 18, 19, 22, 30 -> 1; kinds 14, 20, 21, 23..28, 31 -> 2; every other kind 0.
inline constexpr std::array<std::uint8_t, 32> kOrderPickTier = {
    0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2, 0,
    0, 1, 1, 1, 2, 2, 1, 2, 2, 2, 2, 2, 2, 0, 1, 2};

inline int order_pick_tier(OrderKind k) {
    const auto i = static_cast<std::size_t>(k);
    return i < kOrderPickTier.size() ? kOrderPickTier[i] : 0;
}

// The gang command ctor 0x6CAB20 (@0x6CB43B-@0x6CB4DB) writes gang +0xF4: three
// 10-byte masks over the skill slots +0xAC..+0xB5 (0 Arson, 1 Fists, 2 Driving, 3 Business,
// 4 Stealth, 5 Explosives, 6 Intimidation, 7 Firearms, 8 Knives, 9 Organisation).
inline constexpr std::array<std::array<std::uint8_t, 10>, 3> kPickMasks = {{
    {0, 0, 0, 1, 0, 0, 0, 0, 0, 1},   // tier 0: Business, Organisation
    {0, 0, 0, 0, 0, 0, 1, 0, 0, 0},   // tier 1: Intimidation
    {1, 1, 0, 0, 1, 1, 1, 1, 1, 0},   // tier 2: Arson Fists Stealth Explosives Intimidation
                                      //         Firearms Knives
}};

// 0x49B540 over `pool` (entity index + 1, the +0x1A0 list order): one draw first (even for an
// empty pool, @0x49B5CC before the test @0x49B609), then the first man with the highest
// average score (strict >, best starts at -1: a man needs avg >= 0). Returns the position in
// `pool` or -1 (retail's *out = 0).
inline int pool_pick_position(const Entity& team, int tier, const std::vector<std::uint32_t>& pool,
                              const std::vector<Entity>& all, IRng& rng) {
    const int g = (team.gang >= 0 && team.gang < 4) ? team.gang : 0;
    const auto& sk = team.hood_skills();
    int spread = (static_cast<int>(team.attitude_hostility[static_cast<std::size_t>(g)]) -
                  static_cast<int>(team.attitude_fear[static_cast<std::size_t>(g)])) / 16 +
                 (32 - static_cast<int>(sk[9])) / 4 +
                 (128 - static_cast<int>(team.intelligence)) / 16;
    if (spread <= 0) spread = 1;
    const int noise = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(spread)) -
                      spread / 2;
    const auto& mask = kPickMasks[static_cast<std::size_t>(tier < 0 ? 0 : tier > 2 ? 2 : tier)];
    int best = -1;
    int at = -1;
    for (std::size_t i = 0; i < pool.size(); ++i) {
        const std::uint32_t m1 = pool[i];
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& m = all[m1 - 1];
        const auto ms = m.hood_skills();
        int score = m.intelligence;
        int n = 1;
        for (std::size_t s = 0; s < 10; ++s)
            if (mask[s]) {
                ++n;
                score += noise + static_cast<int>(ms[s]);
            }
        const int avg = score / n;
        if (avg > best) {
            best = avg;
            at = static_cast<int>(i);
        }
    }
    return at;
}

}  // namespace goc::core
