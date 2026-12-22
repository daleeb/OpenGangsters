// L187B (stages 2 and 3). Pins:
//   - 0x525710's tail append: a cell installed since the rebuild joins the command's +0x1FC at the
//     tail in INSTALL order (not column-major);
//   - the person-list sites: hire / release / park unlink and append at the retail ends;
//   - the stage-3 readers: the HQ move roster walks the pool in list order.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/gang_lists.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::World;

namespace {

bool b_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool b_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

int b_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

}  // namespace

// 0x525710 @0x526249 (the type 3 / 9 arm; type 2 @0x52623F, 6 @0x52645D, 7 @0x526474 share the
// append): an occupier install appends the cell to the command's list at the tail. Two cells the
// rebuild left off (works state 3) are installed in REVERSE column-major order: the list ends with
// them in install order; a second install of a listed cell (a new occupier) moves it to the tail.
GOC_TEST(w51_187b_install_appends_in_install_order) {
    if (!b_install()) { std::printf("  (skipped: no install)\n"); return; }
    using goc::core::kCellList1DC;
    std::size_t done = 0;
    for (int sc = 1; sc <= 10 && done == 0; ++sc) {
        World w;
        EXPECT(b_load(w, "Scene" + std::to_string(sc)));
        for (std::size_t g = 0; g < 4 && done == 0; ++g) {
            w.debug_rebuild_gang_lists();
            auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
            const std::vector<std::uint32_t> l = w.gang_lists(g).cells[kCellList1DC].v;
            if (l.size() < 2) continue;
            Cell* a = &grid->cells_mutable()[l[0]];
            Cell* b = &grid->cells_mutable()[l[1]];
            a->works_state = 3;
            b->works_state = 3;
            w.debug_rebuild_gang_lists();   // both off the list
            a->works_state = 0;
            b->works_state = 0;
            grid->note_occupier_install(*b, static_cast<int>(g));   // b first, then a
            grid->note_occupier_install(*a, static_cast<int>(g));
            w.flush_cell_installs();
            const auto& cl = w.gang_lists(g).cells[kCellList1DC].v;
            EXPECT(cl.size() >= 2);
            if (cl.size() < 2) return;
            EXPECT_EQ(cl[cl.size() - 2], static_cast<std::uint32_t>(grid->cell_index_of(*b)));
            EXPECT_EQ(cl[cl.size() - 1], static_cast<std::uint32_t>(grid->cell_index_of(*a)));
            const std::size_t n = cl.size();
            // A new occupier of the same command: 0x525710 unlinks b first (@0x525ACA) and
            // appends it again (@0x526249), so b moves to the tail behind a.
            grid->note_occupier_install(*b, static_cast<int>(g));
            w.flush_cell_installs();
            EXPECT_EQ(w.gang_lists(g).cells[kCellList1DC].v.size(), n);
            EXPECT_EQ(w.gang_lists(g).cells[kCellList1DC].v[n - 2],
                      static_cast<std::uint32_t>(grid->cell_index_of(*a)));
            EXPECT_EQ(w.gang_lists(g).cells[kCellList1DC].v[n - 1],
                      static_cast<std::uint32_t>(grid->cell_index_of(*b)));
            grid->note_occupier_install(*a, static_cast<int>(g));
            w.debug_rebuild_gang_lists();   // the rebuild empties the log with the lists
            EXPECT(grid->install_log().empty());
            ++done;
        }
    }
    EXPECT(done > 0);
}

// The person-list sites: a release-style unlist takes a man off every list; the pool append puts
// him on the tail; the park moves him off the pool onto +0x15C.
GOC_TEST(w51_187b_pool_park_unlist_sites) {
    if (!b_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(b_load(w, "Scene1"));
    const int h = b_human(w);
    if (h < 0) return;
    const auto g = static_cast<std::size_t>(h);
    const std::vector<std::uint32_t> pool0 = w.gang_lists(g).pool.v;
    if (pool0.size() < 2) { std::printf("  (skipped: pool under 2)\n"); return; }
    const std::uint32_t first = pool0.front();
    w.gl_unlist_person(first);
    EXPECT(!w.gang_lists(g).pool.contains(first));
    w.gl_to_pool(h, first);
    EXPECT_EQ(w.gang_lists(g).pool.v.back(), first);
    w.gl_to_parked(h, first);
    EXPECT(!w.gang_lists(g).pool.contains(first));
    EXPECT_EQ(w.gang_lists(g).parked.v.back(), first);
    w.gl_to_pool(h, first);   // back on the pool tail, off +0x15C
    EXPECT(!w.gang_lists(g).parked.contains(first));
    EXPECT_EQ(w.gang_lists(g).pool.v.back(), first);
}

// Stage 3: the HQ move walks the pool +0x13C in list order (0x6DBC70).
GOC_TEST(w51_187b_hq_roster_follows_the_pool_list) {
    if (!b_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(b_load(w, "Scene1"));
    const int h = b_human(w);
    if (h < 0) return;
    const auto g = static_cast<std::size_t>(h);
    const std::vector<std::size_t> base = w.debug_hq_move_roster(g);
    const std::vector<std::uint32_t> pool = w.gang_lists(g).pool.v;
    const auto pos = [&](const std::vector<std::size_t>& v, std::size_t i) {
        return static_cast<std::size_t>(std::find(v.begin(), v.end(), i) - v.begin());
    };
    std::vector<std::uint32_t> rostered;
    for (const std::uint32_t p : pool)
        if (std::find(base.begin(), base.end(), static_cast<std::size_t>(p - 1)) != base.end())
            rostered.push_back(p);
    if (rostered.size() < 2) { std::printf("  (skipped: roster pool under 2)\n"); return; }
    const std::uint32_t first = rostered.front(), second = rostered[1];
    EXPECT(pos(base, first - 1) < pos(base, second - 1));
    w.gang_lists_mutable(g).pool.remove(first);
    w.gang_lists_mutable(g).pool.add(first);   // to the tail
    const std::vector<std::size_t> again = w.debug_hq_move_roster(g);
    EXPECT(pos(again, first - 1) > pos(again, second - 1));
}
