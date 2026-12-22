// L38 (street_movement): right press, idle officials, walk predicates.
//
// Retail has no right-press disarm (0x736740 / 0x7079B0 drag, 0x5B1600 MEN spinner only).
// The constable / F.B.I. agent / judge / D.A. stand on an empty stack (0x516A70, 0x425A90,
// 0x5D2740 L451 / L462). 0x606450 / 0x606700 / 0x6064C0 as MovementSystem predicates.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/input_router.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::World;

namespace {

bool l38_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool l38_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

}  // namespace

// A frame with only a right press maps to no action in any context.
GOC_TEST(w51_400_right_press_maps_to_no_action) {
    goc::platform::InputFrame in;
    in.right_clicked = true;
    in.rmb_down = true;
    const goc::game::ActionFrame af = goc::game::ActionFrame::route(in);
    EXPECT(af.events().empty());
}

// An unordered, gang-less constable / F.B.I. agent / judge / D.A. keeps his cell and
// sub bytes through 2,000 ticks of the movement system (no idle drift).
GOC_TEST(w51_401_unordered_officials_stand) {
    if (!l38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l38_load(w, "Scene1"));
    if (!w.grid()) return;
    struct Snap { std::size_t i; std::uint16_t c, r; int sx, sy; bool official; };
    std::vector<Snap> snaps;
    const auto& all = w.entities().all();
    const std::uint8_t tags[4] = {17, 19, 21, 22};
    std::size_t n = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = const_cast<goc::core::Entity&>(all[i]);
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.aboard || e.raw_tag == 16) continue;
        if (!w.movement().walkable(e.fine_col, e.fine_row)) continue;
        // Staged: alternate persons become gang-less officials (tags 17 / 19 / 21 / 22) and tag-12
        // walkers (the control, still on the drift branch).
        const bool official = (n++ % 2) == 0;
        e.gang = -1;
        e.raw_tag = official ? tags[(n / 2) % 4] : 12;
        snaps.push_back({i, e.fine_col, e.fine_row, e.sub_x, e.sub_y, official});
    }
    std::printf("  %zu staged persons\n", snaps.size());
    EXPECT(snaps.size() > 10u);
    goc::core::Msvc1998Rng rng(1u);
    for (int t = 0; t < 2000; ++t)
        w.movement().tick(const_cast<goc::core::EntityStore&>(w.entities()), rng, 1);
    std::size_t control_moved = 0, control_n = 0;
    for (const Snap& s : snaps) {
        const auto& e = w.entities().all()[s.i];
        const bool same = e.fine_col == s.c && e.fine_row == s.r && e.sub_x == s.sx && e.sub_y == s.sy;
        if (s.official) {
            EXPECT(same);
        } else {
            ++control_n;
            control_moved += same ? 0 : 1;
        }
    }
    std::printf("  control drifters moved %zu of %zu\n", control_moved, control_n);
    EXPECT(control_moved > 0u);
}

// crossable() is 0x606700 (type 0, shape <= 0x36, pavement bit or - a6 == 0 - road-net
// bit), building_cell() 0x6064C0 (type 1..11), quad_walkable() 0x606450 (street_quadrant).
GOC_TEST(w51_407_predicates_match_the_retail_rules) {
    if (!l38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l38_load(w, "Scene1"));
    if (!w.grid()) return;
    const auto& m = w.movement();
    std::size_t n_cross0 = 0, n_cross1 = 0, n_build = 0, n_quad = 0, bad = 0;
    for (const Cell& c : w.grid()->cells()) {
        const int col = c.fine_col, row = c.fine_row;
        const bool x0 = c.type == 0 && c.shape <= 0x36 && ((c.attr & 1u) || (c.attr & 2u));
        const bool x1 = c.type == 0 && c.shape <= 0x36 && (c.attr & 1u);
        const bool b = c.type >= 1 && c.type <= 11;
        if (m.crossable(col, row, 0) != x0 || m.crossable(col, row, 1) != x1 ||
            m.building_cell(col, row) != b)
            ++bad;
        for (int q = 0; q < 4; ++q) {
            const int sx = 24 + 48 * (q / 2), sy = 24 + 48 * (q % 2);
            if (m.quad_walkable(col, row, sx, sy) != m.street_quadrant(col, row, sx, sy)) ++bad;
            if (m.quad_walkable(col, row, sx, sy)) {
                ++n_quad;
                EXPECT(c.type == 0);
            }
        }
        n_cross0 += x0; n_cross1 += x1; n_build += b;
    }
    std::printf("  crossable(0)=%zu crossable(1)=%zu building=%zu quad=%zu\n", n_cross0, n_cross1,
                n_build, n_quad);
    EXPECT_EQ(bad, 0u);
    EXPECT(n_cross0 > n_cross1);
    EXPECT(n_build > 0u && n_quad > 0u);
}
