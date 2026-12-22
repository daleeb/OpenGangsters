// L60 (vehicles-5..8): planner guards (zero seed, 200 x 160 ray
// bound), avenue records, section-14 trim, interim band lane.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/move/car_planner.h"
#include "core/move/rail.h"
#include "core/move/river_course.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CarPlanner;
using goc::core::CarPos;
using goc::core::CarRouteNode;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::EntityKind;
using goc::core::RiverCourse;
using goc::core::World;

namespace {

std::optional<World> w60_load(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// The m3b stock street pattern on bw x bh blocks, no avenue records.
CityGrid w60_streets(std::uint32_t bw, std::uint32_t bh) {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
        const std::uint32_t bc = blk % bw, br = blk / bw;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            const int mx = c.fine_col % 5, my = c.fine_row % 5;
            const bool vx = mx == 0 || mx == 4, hy = my == 0 || my == 4;
            if (vx && hy) c.shape = static_cast<std::uint8_t>(mx == 4 ? (my == 0 ? 4 : 7) : (my == 0 ? 5 : 6));
            else if (vx) c.shape = static_cast<std::uint8_t>(mx == 4 ? 0 : 1);
            else if (hy) c.shape = static_cast<std::uint8_t>(my == 4 ? 2 : 3);
            else c.shape = 60;
            c.attr = c.shape == 60 ? 0 : 2;
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    CityGrid g = CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
    g.set_river_band(static_cast<std::uint8_t>(5 * bh), static_cast<std::uint8_t>(bh + 4));
    return g;
}

CarPos p60(int x, int y, int sx = 48, int sy = 48) {
    CarPos p;
    p.x = x;
    p.y = y;
    p.sub_x = static_cast<std::uint8_t>(sx);
    p.sub_y = static_cast<std::uint8_t>(sy);
    return p;
}

}  // namespace

// / 0x5F6880: a zero seed's ray never moves, so its first step is on the
// source cell with the Pos6 probe; arrival there is retail's one returning outcome: one node
// {0, to's Pos6, 0, 0}.
GOC_TEST(w51_planner_zero_seed_same_cell_arrives) {
    CityGrid g = w60_streets(8, 8);
    const RiverCourse rc = RiverCourse::from_grid(g);
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = 0, dy = 0;
    EXPECT(p.flood(p60(4, 9, 24, 24), p60(4, 9, 72, 72), dx, dy, false, l));
    EXPECT_EQ(l.size(), 1u);
    if (l.size() == 1) {
        EXPECT_EQ(static_cast<int>(l[0].kind), 0);
        EXPECT(l[0].pos.x == 4 && l[0].pos.y == 9);
        EXPECT(l[0].pos.sub_x == 72 && l[0].pos.sub_y == 72);   // 0x5F5BE0 copies to's Pos6
        EXPECT(l[0].dx == 0 && l[0].dy == 0);
    }
    EXPECT(dx == 0 && dy == 0);
}

// 0x5F5BE0's opposite lane: a southbound cell (4, 7) and its northbound neighbour (5, 7).
GOC_TEST(w51_planner_zero_seed_opposite_lane_arrives) {
    CityGrid g = w60_streets(8, 8);
    const RiverCourse rc = RiverCourse::from_grid(g);
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = 0, dy = 0;
    EXPECT(p.flood(p60(4, 7), p60(5, 7), dx, dy, false, l));
    EXPECT_EQ(l.size(), 1u);
    if (l.size() == 1) {
        EXPECT(l[0].pos.x == 4 && l[0].pos.y == 7);   // the probe (ctor subs 48 / 48)
        EXPECT(l[0].pos.sub_x == 48 && l[0].pos.sub_y == 48);
    }
}

// No first-step arrival: retail never returns (dry queue -> a6 loop / ring overrun); the port
// refuses and leaves the list alone.
GOC_TEST(w51_planner_zero_seed_no_arrival_guard) {
    CityGrid g = w60_streets(8, 8);
    const RiverCourse rc = RiverCourse::from_grid(g);
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = 0, dy = 0;
    EXPECT(!p.flood(p60(4, 9), p60(4, 20), dx, dy, false, l));
    EXPECT(l.empty());
}

// 0x5F6880 L205: a ray ends at (u16)y > 0x9F (row 160). On a 40 x 40-block map (fine 200 x
// 200) a target past row 160 is out of every ray's reach (the recode ran to row 199).
GOC_TEST(w51_planner_ray_bound_160) {
    CityGrid g = w60_streets(40, 40);
    const RiverCourse rc = RiverCourse::from_grid(g);
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = 0, dy = 1;
    EXPECT(!p.flood(p60(4, 155), p60(4, 165), dx, dy, false, l));
    // The same trip wholly inside row 160 still plans.
    std::vector<CarRouteNode> l2;
    std::int8_t dx2 = 0, dy2 = 1;
    EXPECT(p.flood(p60(4, 140), p60(4, 150), dx2, dy2, false, l2));
}

// Tram lines follow the avenue records, in record order, a -1 record skipped;
// 0x53A520 L102 / L272: row 5 * rec + 2, +388 = record index.
GOC_TEST(w51_generated_trams_follow_records) {
    CityGrid g = w60_streets(8, 8);
    g.set_avenue_records({-1, -1, -1, -1}, {5, -1, 2, -1});   // not ascending
    goc::core::EntityStore store;
    goc::core::RailSystem::spawn_stock(store, g, /*synth_fleet=*/true);
    std::vector<int> rows;
    for (const auto& e : store.all())
        if (e.raw_tag == 8) {
            if (rows.empty() || rows.back() != e.fine_row) rows.push_back(e.fine_row);
        }
    // Record 0 (row 27) then record 2 (row 12): 8 trams each, two rails per line.
    std::set<int> seen(rows.begin(), rows.end());
    EXPECT(seen == (std::set<int>{27, 12}));
    EXPECT_EQ(rows.front(), 27);
    std::size_t trams = 0;
    for (const auto& e : store.all())
        if (e.raw_tag == 8) ++trams;
    EXPECT_EQ(trams, 16u);
}

// The stock census: the records equal the median-derived band sets, so the swap is
// output-neutral on stock maps (m3a census).
GOC_TEST(w51_avenue_records_equal_median_bands_stock) {
    for (int s = 1; s <= 10; ++s) {
        auto w = w60_load("Scene" + std::to_string(s));
        if (!w) {
            std::printf("  (skipped Scene%d: no install)\n", s);
            continue;
        }
        const CityGrid& g = *w->grid();
        std::set<int> rc, rr, mc, mr;
        for (int i = 0; i < 4; ++i) {
            if (g.avenue_col(i) >= 0) rc.insert(g.avenue_col(i));
            if (g.avenue_row(i) >= 0) rr.insert(g.avenue_row(i));
        }
        for (const Cell& c : g.cells()) {
            if (c.type != 0) continue;
            if (c.shape == 38) mc.insert(c.fine_col / 5);
            if (c.shape == 37) mr.insert(c.fine_row / 5);
        }
        EXPECT(rc == mc);
        EXPECT(rr == mr);
    }
}

// / 0x450F80: Scene1's section 14 lists 80 vans + 70 cars; T = 111 ->
// 21 vans and 18 cars dropped from the head (ids 0x4079..0x409F); 59 + 52 kept.
GOC_TEST(w51_s14_trim_scene1) {
    auto w = w60_load("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t vans = 0, cars = 0;
    for (const auto& e : w->entities().all()) {
        if (e.source_section != 14 || e.kind != EntityKind::Vehicle) continue;
        if (e.raw_tag == 12) ++vans;
        if (e.raw_tag == 13) ++cars;
        EXPECT(!(e.id >= 0x4079 && e.id <= 0x409F));
    }
    EXPECT_EQ(vans, 59u);
    EXPECT_EQ(cars, 52u);
}
