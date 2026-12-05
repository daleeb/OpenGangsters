// The lot security level, vt+0xE4 of the type-3 master (0x780AC0 +0xE4 = 0x524720),
// read by task 12's 0x6911E0 (f.210, @0x6914AC-@0x6914B8 `cmp al, 4; jnb`) and by the rooftop /
// City Plan tint. Lives in core so the planner and the presentation share one body.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"

namespace goc::core {

// 0x524720: owner = the racket record's +0xF8 (vt+0xB0) when there is one (f.22-f.25), else the
// occupier's +0x84 & 0x1F when its class is 28..31 (f.26-f.31), else 15 (f.19, f.35). Then the
// cell's occupant chain: classes 0x11..0x14 count when owner == 15 (f.43-f.50), classes
// 0x1C..0x1F count when their +0x84 & 0x1F == owner (f.53-f.58); capped at 15 (f.67).
// A person's +0x84 & 0x1F is his gang when 0..3, else the recruiter k whose +0x27C list holds
// him (0x4CF0A0 L862's recruiter bits), else 15 (a free hood counts on an unowned lot).
// The person walk keeps the rooftop rule (on the master cell, not aboard, not in custody)
// until the chain model replaces it; the test reads a count, so chain order is moot.
inline int lot_security(const Cell& m, const std::vector<Entity>* entities,
                        const std::array<std::vector<std::uint32_t>, 4>* recruit_lists) {
    int owner = 15;
    if (m.racket_gang >= 0 && m.racket_gang <= 3)
        owner = m.racket_gang;
    else if (m.runner_gang >= 0 && m.runner_gang <= 3)
        owner = m.runner_gang;
    int n = 0;
    if (entities)
        for (std::size_t i = 0; i < entities->size(); ++i) {
            const Entity& e = (*entities)[i];
            if (e.kind != EntityKind::Person || e.aboard || e.custody) continue;
            if (e.fine_col != m.fine_col || e.fine_row != m.fine_row) continue;
            const int t = e.raw_tag;
            if (t >= 0x11 && t <= 0x14) {
                if (owner == 15) ++n;
            } else if (t >= 0x1C && t <= 0x1F) {
                int faction = 15;
                if (e.gang >= 0 && e.gang <= 3) {
                    faction = e.gang;
                } else if (recruit_lists) {
                    const auto i1 = static_cast<std::uint32_t>(i + 1);
                    for (int k = 0; k < 4; ++k) {
                        const auto& l = (*recruit_lists)[static_cast<std::size_t>(k)];
                        if (std::find(l.begin(), l.end(), i1) != l.end()) {
                            faction = k;
                            break;
                        }
                    }
                }
                if (faction == owner) ++n;
            }
        }
    return n > 15 ? 15 : n;
}

}  // namespace goc::core
