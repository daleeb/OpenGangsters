// See territory_planes.h.
#include "core/map/territory_planes.h"

#include <cstddef>
#include <cstdint>

namespace goc::core {

bool block_shows_gang(const CityGrid& grid, int bc, int br, int local, int g) {
    for (int sy = 1; sy <= 3; ++sy)
        for (int sx = 1; sx <= 3; ++sx) {
            const Cell* c = grid.at(static_cast<std::uint32_t>(5 * bc + sx),
                                    static_cast<std::uint32_t>(5 * br + sy));
            if (c == nullptr) continue;
            if ((c->runner_gang == g || c->racket_gang == g) && c->known_to(local))
                return true;
        }
    return false;
}

void rebuild_territory_planes(const CityGrid& grid, int local) {
    const int bw = static_cast<int>(grid.width());
    const int bh = static_cast<int>(grid.height());
    auto& planes = grid.territory_planes_mutable();
    for (int g = 0; g < 4; ++g) {
        std::vector<std::uint8_t>& plane = planes[static_cast<std::size_t>(g)];
        plane.assign(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0);
        const auto claim = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= bw || y >= bh) return false;
            const auto* cl = grid.block_claims(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
            return cl != nullptr && (*cl)[static_cast<std::size_t>(g)] != 0;
        };
        // held(B) := B+0x6A+g != 0 && 0x556020(B, local, g); the neighbours
        // are tested on THEMSELVES (ecx = the neighbour block).
        const auto shows = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= bw || y >= bh) return false;
            return block_shows_gang(grid, x, y, local, g);
        };
        const auto held = [&](int x, int y) { return claim(x, y) && shows(x, y); };
        // The corner tests need the diagonal NOT claimed and NOT shown
        // (@0x5C3EC9-0x5C3ED3 test both).
        const auto open = [&](int x, int y) { return !claim(x, y) && !shows(x, y); };
        for (int by = 0; by < bh; ++by)
            for (int bx = 0; bx < bw; ++bx) {
                std::uint8_t mask = 0;
                if (held(bx, by)) {
                    const bool l = held(bx - 1, by), r = held(bx + 1, by);
                    const bool u = held(bx, by - 1), d = held(bx, by + 1);
                    mask = 15;
                    if (l) mask &= 11;
                    if (r) mask &= 7;
                    if (u) mask &= 0xE;
                    if (d) mask &= 0xD;
                    if (u && l && open(bx - 1, by - 1)) mask |= 0x10;
                    if (d && l && open(bx - 1, by + 1)) mask |= 0x20;
                    if (u && r && open(bx + 1, by - 1)) mask |= 0x40;
                    if (d && r && open(bx + 1, by + 1)) mask |= 0x80;
                }
                plane[static_cast<std::size_t>(by) * static_cast<std::size_t>(bw) +
                      static_cast<std::size_t>(bx)] = mask;
            }
    }
}

}  // namespace goc::core
