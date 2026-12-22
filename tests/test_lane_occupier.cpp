// Lane occupier (1.4, 2026-12-08): the CHOICE and the install log.
// 0x525710 (the cell's occupier install, vt+0xAC; thunk 0x40675D) with a NEW occupier object
// (a3 != +0x2C, @0x525732) unlinks the cell from the OLD occupier's command list by cell type
// (class 28 / 31: his +0x74; class 30: itself; the vt+0x20 switch @0x525954: 2 -> +0x1FC
// @0x52596F, 3 / 9 -> +0x1DC @0x525ACA, 6 -> +0x23C @0x525C25, 7 -> +0x25C @0x525D80), then
// appends it to the NEW occupier's command list with none of 0x6E0890's gates (@0x52623F /
// @0x526249 / @0x52645D / @0x526474). A keeper (class 15) or null occupier appends nothing.
// Pins:
//   - a cell the weekly rebuild GATED whose occupier changes and ends with the same gang is on
//     that gang's list (the wealth rating 0x6DD2A0 counts it), also g -> h -> g;
//   - a teardown (null install) takes it off at once; a re-install of a listed cell by a new
//     occupier of the same command moves it to the list's tail.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/map/gang_host.h"
#include "core/sim/gang_lists.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::World;

namespace {

bool oc_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool oc_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

// A type-3 business master the gang runs (no premises overlay), ungated, on its +0x1DC list.
Cell* oc_listed_business(World& w, std::size_t g) {
    w.debug_rebuild_gang_lists();
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    for (const std::uint32_t idx : w.gang_lists(g).cells[goc::core::kCellList1DC].v) {
        Cell& c = grid.cells_mutable()[idx];
        if (c.type == 3 && !c.premises && c.runner_gang == static_cast<int>(g) && !c.vacant &&
            w.economy() && w.economy()->valid_kind(c.biz_kind) &&
            w.sale_value_at(c.fine_col, c.fine_row) > 0)
            return &c;
    }
    return nullptr;
}

}  // namespace

// The gated rebuild, then a new occupier of the same command: 0x525710 unlinks and re-appends
// with no gate, so the rating counts the cell again (before this lane the marks kept the
// rebuild's verdict until the next rebuild). g -> h -> g ends the same way; g -> h counts for h.
GOC_TEST(occupier_525710_gated_cell_reinstalled_same_gang_is_listed) {
    if (!oc_install()) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t done = 0;
    for (int sc = 1; sc <= 10 && done == 0; ++sc) {
        World w;
        if (!oc_load(w, "Scene" + std::to_string(sc))) continue;
        if (!w.economy() || w.gangs().size() < 2) continue;
        for (std::size_t g = 0; g < 4 && g < w.gangs().size() && done == 0; ++g) {
            Cell* c = oc_listed_business(w, g);
            if (!c) continue;
            CityGrid& grid = const_cast<CityGrid&>(*w.grid());
            const std::size_t h = (g + 1) % w.gangs().size();
            const std::int64_t full = w.gang_wealth_rating(g);
            const std::int64_t full_h = w.gang_wealth_rating(h);
            // The rebuild gates it (the closure timer, 0x6E0890's vt+0xB8 == 0 test).
            c->closed_weeks = 2;
            w.debug_rebuild_gang_lists();
            const std::int64_t gated = w.gang_wealth_rating(g);
            EXPECT(gated < full);
            // A new manager of the same command (set_gang_host = 0x525710's install arm; its tail
            // vt+0xBC(0) clears the closure timer): listed again.
            goc::core::set_gang_host(grid, *c, static_cast<int>(g));
            EXPECT_EQ(static_cast<int>(c->list_pass), static_cast<int>(g));
            EXPECT_EQ(w.gang_wealth_rating(g), full);
            // g -> h: off g's list, on h's.
            c->closed_weeks = 2;
            w.debug_rebuild_gang_lists();
            goc::core::set_gang_host(grid, *c, static_cast<int>(h));
            EXPECT_EQ(w.gang_wealth_rating(g), gated);
            EXPECT(w.gang_wealth_rating(h) > full_h);
            // h -> g: back on g's list at once.
            goc::core::set_gang_host(grid, *c, static_cast<int>(g));
            EXPECT_EQ(w.gang_wealth_rating(g), full);
            EXPECT_EQ(w.gang_wealth_rating(h), full_h);
            // The null install (teardown, vacate_cell): unlisted at once, also from the order list.
            goc::core::vacate_cell(grid, *c);
            EXPECT_EQ(w.gang_wealth_rating(g), gated);
            w.flush_cell_installs();
            const auto idx = static_cast<std::uint32_t>(grid.cell_index_of(*c));
            for (std::size_t k = 0; k < 4 && k < w.gangs().size(); ++k)
                EXPECT(!w.gang_lists(k).cells[goc::core::kCellList1DC].contains(idx));
            ++done;
        }
    }
    EXPECT(done > 0);
}

// The order: a listed cell re-installed by a new occupier of the same command leaves its rebuild
// place (the unlink @0x525ACA) and goes on the tail (@0x526249).
GOC_TEST(occupier_525710_reinstall_moves_the_cell_to_the_tail) {
    if (!oc_install()) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t done = 0;
    for (int sc = 1; sc <= 10 && done == 0; ++sc) {
        World w;
        if (!oc_load(w, "Scene" + std::to_string(sc))) continue;
        for (std::size_t g = 0; g < 4 && g < w.gangs().size() && done == 0; ++g) {
            w.debug_rebuild_gang_lists();
            const std::vector<std::uint32_t> l = w.gang_lists(g).cells[goc::core::kCellList1DC].v;
            if (l.size() < 2) continue;
            CityGrid& grid = const_cast<CityGrid&>(*w.grid());
            Cell& head = grid.cells_mutable()[l[0]];
            if (head.runner_gang != static_cast<int>(g)) continue;
            goc::core::set_gang_host(grid, head, static_cast<int>(g));
            w.flush_cell_installs();
            const auto& cl = w.gang_lists(g).cells[goc::core::kCellList1DC].v;
            EXPECT_EQ(cl.size(), l.size());
            EXPECT_EQ(cl.back(), l[0]);
            EXPECT_EQ(cl.front(), l[1]);
            ++done;
        }
    }
    EXPECT(done > 0);
}
