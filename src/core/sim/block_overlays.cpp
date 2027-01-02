// See block_overlays.h.
#include "core/sim/block_overlays.h"
#include "core/sim/lot_security.h"

#include <algorithm>

namespace goc::core {

namespace {

// The walk of 0x555F30 / 0x555C10 / 0x558C70: the inner 3x3 of the block
// (block+0x18 on, columns step 4, rows step 0x14 = sub (1..3, 1..3)).
template <typename Fn>
void inner_cells(const CityGrid& grid, std::size_t blk, Fn&& fn) {
    const std::uint32_t w = grid.width();
    if (w == 0) return;
    const std::uint32_t bc = static_cast<std::uint32_t>(blk % w);
    const std::uint32_t br = static_cast<std::uint32_t>(blk / w);
    for (std::uint32_t dc = 1; dc <= 3; ++dc)
        for (std::uint32_t dr = 1; dr <= 3; ++dr) {
            const Cell* c = grid.at(5 * bc + dc, 5 * br + dr);
            if (c == nullptr) continue;   // retail skips null slots
            fn(*c);
        }
}

// The lot a part cell forwards its record / knowledge calls to (the
// 0x52D030 / 0x55ED70 / 0x6FDAD0 overrides forward to the anchor).
const Cell& master_of(const CityGrid& grid, const Cell& c) {
    if (c.master_col != 0xFFFF && c.master_row != 0xFFFF)
        if (const Cell* m = grid.at(c.master_col, c.master_row)) return *m;
    return c;
}

bool is_part(const Cell& c) {
    return c.master_col != 0xFFFF || c.master_row != 0xFFFF;   // vt+0x11C != 0
}

}  // namespace


int lot_record_hostility(const Cell& m, int g, const std::vector<Entity>* entities,
                         const std::vector<GangDef>* gangs, const CivicMoods* civic) {
    if (g < 0 || g >= kMaxGangs) return -1;
    const auto gi = static_cast<std::size_t>(g);
    int h = -1, fe = 0;
    if (civic)
        for (const CivicMoods::Head& head : civic->heads)
            if (head.col == m.fine_col && head.row == m.fine_row)
                return static_cast<std::uint8_t>((head.hostility[gi] - head.fear[gi] + 256) >> 1);
    if (m.runner_entity > 0 && entities && m.runner_entity <= entities->size()) {
        const Entity& r = (*entities)[m.runner_entity - 1];
        h = r.attitude_hostility[gi];
        fe = r.attitude_fear[gi];
    } else if (m.runner_entity == 0 && m.runner_gang >= 0 && m.runner_gang < kMaxGangs &&
               gangs && static_cast<std::size_t>(m.runner_gang) < gangs->size()) {
        // vt+0xA8 = 0x525700 returns cell+0x2C, the gang command
        // (kind 0x1E) of a lot a gang runs directly. 0x5A4400 reads
        // cmd+0x18+g (GangDef::hostility) and cmd+0x1C+g, which has no
        // writer in a gang context (7.0.2): 0.
        h = (*gangs)[static_cast<std::size_t>(m.runner_gang)].hostility[gi];
        fe = 0;
    } else if (m.occupied) {
        h = m.occ_hostility[gi];
        fe = m.occ_fear[gi];
    }
    if (h < 0) return -1;
    return static_cast<std::uint8_t>((h - fe + 256) >> 1);   // 0x5A4400
}

bool lot_owned_or_held_by(const Cell& m, int local) {
    return local >= 0 && local < kMaxGangs && (m.runner_gang == local || m.racket_gang == local);
}

std::uint8_t block_security_value(const CityGrid& grid, std::size_t blk, int local,
                                  const std::vector<Entity>* entities) {
    int n = 0, sum = 0;
    inner_cells(grid, blk, [&](const Cell& c) {
        const int t = c.type;
        const bool counted = (t == 1 || t == 2 || (t >= 4 && t <= 8)) ||
                             ((t == 3 || t == 9) && !is_part(c));
        if (!counted) return;
        const Cell& m = master_of(grid, c);
        if (!lot_owned_or_held_by(m, local)) return;
        ++n;
        sum += static_cast<std::uint8_t>(lot_security(m, entities, nullptr));
    });
    return n ? static_cast<std::uint8_t>((sum + n - 1) / n) : std::uint8_t{0xFF};
}

std::uint8_t block_hostility_value(const CityGrid& grid, std::size_t blk, int local,
                                   const std::vector<Entity>* entities,
                                   const std::vector<GangDef>* gangs, const CivicMoods* civic) {
    int n = 0, sum = 0;
    inner_cells(grid, blk, [&](const Cell& c) {
        const int t = c.type;
        if (t < 1 || t > 9) return;
        if (t == 3 && is_part(c)) return;
        // Type-9 parts are NOT excluded: each forwards vt+0xA8 to the anchor,
        // so the anchor's record counts once per part.
        const Cell& m = master_of(grid, c);
        if (!m.known_to(local)) return;     // vt+0x90 (0x5256A0)
        const int r = lot_record_hostility(m, local, entities, gangs, civic);
        if (r < 0) return;                  // vt+0xA8 null
        ++n;
        sum += r;
    });
    return n ? static_cast<std::uint8_t>((sum + n - 1) / n) : std::uint8_t{0};
}

bool block_any_known_lot(const CityGrid& grid, std::size_t blk, int local) {
    bool any = false;
    inner_cells(grid, blk, [&](const Cell& c) {
        if (c.type >= 1 && c.type <= 10 && master_of(grid, c).known_to(local)) any = true;
    });
    return any;
}

void refresh_block_security(const CityGrid& grid, std::size_t blk, int local,
                            const std::vector<Entity>* entities) {
    grid.set_block_security(blk, block_security_value(grid, blk, local, entities));
}

void refresh_block_hostility(const CityGrid& grid, std::size_t blk, int local,
                             const std::vector<Entity>* entities,
                             const std::vector<GangDef>* gangs, const CivicMoods* civic) {
    grid.set_block_hostility(blk, block_hostility_value(grid, blk, local, entities, gangs, civic));
}

void refresh_all_block_overlays(const CityGrid& grid, int local,
                                const std::vector<Entity>* entities,
                                const std::vector<GangDef>* gangs, const CivicMoods* civic) {
    const std::size_t n = static_cast<std::size_t>(grid.width()) * grid.height();
    for (std::size_t i = 0; i < n; ++i) {
        refresh_block_security(grid, i, local, entities);
        refresh_block_hostility(grid, i, local, entities, gangs, civic);
    }
}

}  // namespace goc::core
