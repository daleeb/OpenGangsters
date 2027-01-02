// The game-layer half of the City Plan's block security / hostility
// bytes (block+0x73 / +0x72): the rotating row of the draw and the hook that
// recomputes a block's byte from the world (0x555F30 / 0x555C10).
#pragma once

#include <cstddef>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/block_overlays.h"
#include "core/sim/gang.h"
#include "present/views/city_plan_view.h"

namespace goc::game::ui {

// dword_7C4778 (0x4EE5B0): a static global of the original; it
// starts at 0, is never reset or saved, and is shared by the book's plan child
// and the full-screen plan. Every City Plan draw ends with ++row, wrapping to
// 0 at the block-row count (map+0x2CC).
struct PlanRowClock {
    static int& row() {
        static int r = 0;
        return r;
    }
    static void advance(int block_rows) {
        int& r = row();
        ++r;
        if (r >= block_rows) r = 0;   // B94: a custom city before this one can have had more rows
    }
};

// Recomputes one block's byte from the world data (display caches only).
class WorldPlanHook final : public present::PlanOverlayHook {
public:
    WorldPlanHook(const core::CityGrid& grid, int local,
                  const std::vector<core::Entity>* entities,
                  const std::vector<core::GangDef>* gangs, const core::CivicMoods* civic = nullptr)
        : grid_(grid), local_(local), entities_(entities), gangs_(gangs), civic_(civic) {}
    void refresh_security(std::size_t blk) override {
        core::refresh_block_security(grid_, blk, local_, entities_);
    }
    void refresh_hostility(std::size_t blk) override {
        core::refresh_block_hostility(grid_, blk, local_, entities_, gangs_, civic_);
    }

private:
    const core::CityGrid& grid_;
    int local_;
    const std::vector<core::Entity>* entities_;
    const std::vector<core::GangDef>* gangs_;
    const core::CivicMoods* civic_;
};

}  // namespace goc::game::ui
