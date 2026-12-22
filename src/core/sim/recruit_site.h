#pragma once

#include "core/move/civilian_director.h"
#include "core/police/payroll.h"
#include "data/xtx/xtx_tables.h"

#include <algorithm>
#include <cstdint>

namespace goc::core {

// 0x661160. At city creation the reserve is empty. Weekly visits also
// reclaim or move existing recruits. Both walks use the same site order,
// attitude seeds, door test and per-person jitter.
template<class Visit>
void visit_recruit_sites(const CityGrid& grid, CivilianDirector& civilians,
                         MovementSystem& movement, IRng& rng, const data::GameConstants* constants,
                         Visit visit) {
    struct StaffRule { bool civic; std::uint8_t key, tag, keep; };
    static const StaffRule kRules[] = {
        {false, 0, 26, 1},  {false, 67, 26, 5}, {false, 70, 27, 1},
        {false, 57, 29, 2}, {false, 91, 29, 2}, {false, 124, 29, 5},
        {true, 1, 27, 5},   {true, 2, 29, 5}};
    const int host_range = std::max<std::int32_t>(
        1, data::constant_or(constants, data::GameConstants::kHoodHostilityRange,
                             256));
    const int host_base = data::constant_or(
        constants, data::GameConstants::kHoodHostilityBase, 0);
    const int fear_range = std::max<std::int32_t>(
        1, data::constant_or(constants, data::GameConstants::kHoodFearRange, 128));
    const int fear_base =
        data::constant_or(constants, data::GameConstants::kHoodFearBase, 0);
    const std::uint32_t fw = grid.fine_width(), fh = grid.fine_height();
    for (std::uint32_t fx = 0; fx < fw; ++fx)
    for (std::uint32_t fy = 0; fy < fh; ++fy) {
        const Cell* cp = grid.at(fx, fy);
        if (!cp) continue;
        const Cell& c = *cp;
        if ((c.type != 3 && c.type != 8) ||
            c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type == 8) {
            int col = c.fine_col, row = c.fine_row;
            civilians.resolve_5c4610(col, row, movement);
            if (col != c.fine_col || row != c.fine_row) continue;
        }
        // 0x661160: even a civic anchor with
        // no staffing rule takes its attitude rolls before the switch.
        std::uint8_t seed_h[4], seed_f[4];
        for (std::size_t k = 0; k < 4; ++k) {
            // The mayor and the two force heads are already installed
            // at City Hall, the police station and the FBI office.
            if (c.occupied || (c.type == 8 && (c.civic_kind == 0 ||
                                              c.civic_kind == 7 || c.civic_kind == 3))) {
                seed_h[k] = seed_f[k] = c.occ_hostility[k];
            } else {
                seed_h[k] = static_cast<std::uint8_t>(
                    static_cast<int>(rng.next_u32() %
                                     static_cast<std::uint32_t>(host_range)) +
                    host_base);
                seed_f[k] = static_cast<std::uint8_t>(
                    static_cast<int>(rng.next_u32() %
                                     static_cast<std::uint32_t>(fear_range)) +
                    fear_base);
            }
        }
        const bool civic = c.type == 8;
        const auto key = civic ? c.civic_kind : c.biz_kind;
        const StaffRule* r = nullptr;
        for (const auto& rule : kRules)
            if (rule.civic == civic && rule.key == key) r = &rule;
        if (!r || !civilians.site_gate(c.fine_col, c.fine_row, movement, &rng)) continue;
        const auto install = [&](Entity& e) {
            for (std::size_t k = 0; k < 4; ++k) {
                e.attitude_hostility[k] = static_cast<std::uint8_t>(
                    seed_h[k] + static_cast<int>(rng.next_u32() & 0xFu) - 8);
                // (jitter half): the fear goes through 0x405E7F = 0x5A42E0, which
                // clamps to 0..255; the hostility above is 0x5A2C50's byte wrap.
                person_set_fear(e, static_cast<int>(k),
                                seed_f[k] + static_cast<int>(rng.next_u32() & 0xFu) - 8);
            }
            e.home_col = static_cast<std::uint8_t>(c.fine_col);
            e.home_row = static_cast<std::uint8_t>(c.fine_row);
            e.has_home = true;
        };
        visit(c, r->tag, r->keep, r->civic, install);
    }
}

}  // namespace goc::core
