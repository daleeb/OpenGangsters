// (batch 2, 2026-11-04): the System A pedestrian router
// (core/move/ped_router.h: 0x564060 / 0x5642C0 / 0x563DB0 / 0x564850 /
// 0x5643A0 / 0x565120).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/move/ped_router.h"
#include "core/move/river_course.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "sha256.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// --- the System A router (0x564060 / 0x5642C0 / 0x564850) ---------
namespace {

struct RouteFixture {
    std::optional<goc::core::World> w;
    goc::core::RiverCourse rc;
    bool ok = false;
};

RouteFixture route_fixture() {
    RouteFixture f;
    f.w = world_of("Scene1");
    if (!f.w || !f.w->grid()) return f;
    f.rc = goc::core::RiverCourse::from_grid(*f.w->grid());
    f.ok = true;
    return f;
}

// A run of n pavement cells along a row, all on one river bank.
bool pavement_run(const goc::core::PedRouter& r, const goc::core::CityGrid& g,
                  int n, int& col, int& row) {
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    for (int y = 2; y < fh - 2; ++y)
        for (int x = 2; x < fw - 2 - n; ++x) {
            bool ok = r.side(x, y) != 0;
            for (int k = 0; k < n && ok; ++k)
                ok = r.pavement(x + k, y) && r.side(x + k, y) == r.side(x, y);
            if (ok) { col = x; row = y; return true; }
        }
    return false;
}

}  // namespace

// . Original 0x563DB0 -> 0x564850 @564A87 and 0x5D2740
// @5D31A0. Two disjoint pavement squares, constant draw 1, 4 px step.
GOC_TEST(r7_refused_crawler_keeps_and_steps_its_head) {
    using namespace goc::core;
    struct One final : IRng {
        std::uint32_t next_u32() override { return 1; }
        void seed(std::uint32_t) override {}
    } rng;
    std::vector<Cell> cells;
    for (std::uint16_t y = 0; y < 25; ++y) {
        for (std::uint16_t x = 0; x < 25; ++x) {
            const bool paved = ((x >= 2 && x <= 4 && y >= 2 && y <= 4) ||
                  (x >= 13 && x <= 15 && y >= 12 && y <= 14));
            Cell c{};
            c.fine_col = x;
            c.fine_row = y;
            c.type = 0;
            c.shape = 20;
            c.attr = paved ? 1 : 0;
            cells.push_back(c);
        }
    }
    const auto grid = CityGrid::from_generated(5, 5, std::move(cells),
                                               std::vector<std::uint32_t>(25, 58), {});
    MovementSystem move;
    move.set_grid(&grid);
    EntityStore store;
    Entity e{};
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.fine_col = e.fine_row = 3;
    e.sub_x = e.sub_y = 48;
    store.add(e);
    move.bind(store);
    move.ensure_agent(0);
    std::vector<MovementSystem::WorldGoal> goals;
    EXPECT(move.route_goals(0, 3, 3, 48, 48, 15, 14, 48, 48, 0, goals, nullptr, &rng, true));
    EXPECT_EQ(goals.size(), 301u);
    if (goals.empty()) return;
    // 0x564850 on the reference image. Head to tail, little-endian
    // Pos6 followed by the two signed direction bytes for each goal.
    std::vector<std::uint8_t> bytes;
    for (const auto& g : goals) {
        for (int v : {g.x / 96, (g.x / 96) >> 8, g.y / 96, (g.y / 96) >> 8, g.x % 96,
                      g.y % 96, static_cast<int>(g.gx), static_cast<int>(g.gy)})
            bytes.push_back(static_cast<std::uint8_t>(v));
    }
    EXPECT_EQ(goctest::sha256_hex(bytes),
              std::string("7ac3c822320e62261eeb0bd94e45da9b9ad7d81858ce10ed3ed77c2ff188c36e"));
    EXPECT_EQ(goals.front().x, 14 * 96 + 19);
    EXPECT_EQ(goals.front().y, 13 * 96 + 19);
    EXPECT_EQ(goals.front().gx, 1);
    EXPECT_EQ(goals.front().gy, 0);
    EXPECT_EQ(goals.back().x, 15 * 96 + 48);
    EXPECT_EQ(goals.back().y, 14 * 96 + 48);
    EXPECT(move.order_goto(0, 15, 14));
    EXPECT(move.walk_pass_begin(store));
    EXPECT(move.step_person(0, store, rng, 2));
    move.walk_pass_end();
    const auto& man = store.all().front();
    EXPECT_EQ(man.fine_col, 3);
    EXPECT_EQ(man.fine_row, 13);
    EXPECT_EQ(man.sub_x, 52);
    EXPECT_EQ(man.sub_y, 19);
}

// 0x563DB0 and 0x5642C0. An isolated target
// exhausts 0x564850 (one outer + one inner count/turn).
// The near leg must still consume the 0x607D90 draws in walk-build order.
GOC_TEST(ext62_failed_far_leg_still_builds_near_legs) {
    using namespace goc::core;
    struct Count final : IRng {
        unsigned n = 0;
        std::uint32_t next_u32() override { ++n; return 0; }
        void seed(std::uint32_t) override { n = 0; }
    };
    std::vector<Cell> cells;
    auto add = [&](std::uint16_t x, std::uint16_t y) {
        Cell c{};
        c.fine_col = x;
        c.fine_row = y;
        c.type = 0;
        c.shape = 20; // all four quadrants open
        c.attr = 1;
        cells.push_back(c);
    };
    for (std::uint16_t y = 6; y <= 20; ++y) add(10, y);
    add(16, 23);
    std::vector<std::uint32_t> zones(25, 58);
    zones[12] = 37; // bridge at (10,12)
    const auto grid = CityGrid::from_generated(5, 5, std::move(cells), std::move(zones), {});
    RiverCourse rc;
    rc.bend.resize(5);
    rc.delta.resize(5);
    rc.row.assign(5, 2);
    Count rng;
    PedRouter router(grid, rc, 0);
    router.drawing(&rng);
    EXPECT(!router.route(10, 15, 16, 23, 0));
    // (10,20) back to (10,15), and two for the crossing point: 0x563DB0 unsets
    // its subs, so 0x607E80 draws both. A draw of 0 gives 18, 18.
    EXPECT_EQ(rng.n, 50000u + 4u + 2u);
    // 0x564850 pushes the walk and calls 0x565120 for
    // the connector. Both end at the crossing point. The connector starts
    // with a sidestep from the man's 48 to its 18.
    const auto ends = [&](std::vector<int> rows, std::size_t sidestep) {
        EXPECT_EQ(router.goals().size(), rows.size());
        for (std::size_t i = 0; i < router.goals().size() && i < rows.size(); ++i) {
            const auto& g = router.goals()[i];
            EXPECT_EQ(g.y, rows[i]);
            EXPECT_EQ(g.sx, i <= sidestep ? 18 : 48);
            EXPECT_EQ(g.dx != 0, i == sidestep);
        }
    };
    ends({20, 20, 15}, 2);
    rng.seed(0);
    EXPECT(!router.route(10, 6, 16, 23, 0));
    EXPECT_EQ(rng.n, 50000u + 7u + 5u + 2u); // 20 to 12, then 12 to 6
    ends({20, 20, 12, 12, 12}, 2);
}

// A straight pavement run: the crawler walks back from T along x (the
// first-axis probe finds pavement behind T), reaches F level and done —
// one goal plus the degenerate L connector; the chain is the run itself.
GOC_TEST(sim1b_pavement_leg_straight_run) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    RouteFixture f = route_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    goc::core::PedRouter r(g, f.rc, 1u);
    int col = 0, row = 0;
    EXPECT(pavement_run(r, g, 7, col, row));
    EXPECT(r.route(col, row, col + 6, row, 0));
    const auto chain = r.cells(col, row);
    EXPECT_EQ(chain.size(), 6u);
    for (std::size_t k = 0; k < chain.size(); ++k) {
        EXPECT_EQ(static_cast<int>(chain[k] & 0xFFFF), col + 1 + static_cast<int>(k));
        EXPECT_EQ(static_cast<int>(chain[k] >> 16), row);
    }
}

// The crawler's step test is 0x606700(a6): every interior cell of a
// same-bank route is a type-0 cell with shape <= 0x36 and the pavement or
// (a6 = 0) the road-net bit; with a6 = 1 the pavement bit alone. The
// chain is 4-connected and ends on T.
GOC_TEST(sim1b_route_cells_pass_the_step_test) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    RouteFixture f = route_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    goc::core::PedRouter r(g, f.rc, 7u);
    int c0 = 0, r0 = 0;
    EXPECT(pavement_run(r, g, 2, c0, r0));
    int c1 = -1, r1 = -1;
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    for (int y = r0 + 8; y < fh - 2 && c1 < 0; ++y)
        for (int x = c0 + 8; x < fw - 2 && c1 < 0; ++x)
            if (r.pavement(x, y) && r.side(x, y) == r.side(c0, r0)) { c1 = x; r1 = y; }
    EXPECT(c1 >= 0);
    if (c1 < 0) return;
    int routed = 0;
    for (int a6 = 0; a6 <= 1; ++a6) {
        if (!r.route(c0, r0, c1, r1, a6)) continue;
        ++routed;
        const auto chain = r.cells(c0, r0);
        EXPECT(!chain.empty());
        if (chain.empty()) continue;
        int px = c0, py = r0;
        bool ok = true;
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const int x = static_cast<int>(chain[k] & 0xFFFF);
            const int y = static_cast<int>(chain[k] >> 16);
            ok = ok && std::abs(x - px) + std::abs(y - py) == 1;
            if (k + 1 < chain.size()) ok = ok && r.crossable(x, y, a6);
            px = x;
            py = y;
        }
        EXPECT(ok);
        EXPECT_EQ(px, c1);
        EXPECT_EQ(py, r1);
    }
    EXPECT(routed >= 1);
}

// 0x5643A0: the bridge waypoint is cell(5c or 5c + 4, 5r + 2) on a straight
// column whose block at the river row is content 37.
GOC_TEST(sim1b_bridge_waypoint) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    RouteFixture f = route_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    goc::core::PedRouter r(g, f.rc, 3u);
    int mx = 0, my = 0;
    if (!r.find_bridge(0, 10, 0, mx, my)) {
        std::printf("  (skipped: no river bridge in Scene1)\n");
        return;
    }
    const int bc = (mx % 5 == 4 ? mx - 4 : mx) / 5;
    const int br = f.rc.row[static_cast<std::size_t>(bc)];
    EXPECT_EQ(my, 5 * br + 2);
    EXPECT_EQ(static_cast<int>(g.block_zone(static_cast<std::size_t>(br) * g.width() +
                                            static_cast<std::size_t>(bc))),
              37);
}
