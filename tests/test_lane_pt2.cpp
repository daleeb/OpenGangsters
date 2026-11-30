// (2026-11-29): the Change Details colour reaches the map
// and the rival gangs (PT2). Retail 0x46B7C0's single-player arm (thunk
// 0x407E4B, the session build 0x72BA90 case 2): the player's seat takes the picked colour
// and each other seat, in seat order, the lowest colour left, into city+0x214; every colour
// consumer (Dots rings, HQ circles / stars, plane edges, the street markers, the text LUT)
// reads +0x214[gang] (0x666AB0). GOCS v104 carries the four bytes.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/sim/save_state.h"
#include "game/world_queries.h"
#include "present/views/city_plan_view.h"
#include "present/views/gang_text.h"
#include "present/views/poi_icons.h"
#include "rev3_rig.h"

namespace poi = goc::present::poi;
using rev3::BookRig;

namespace {

constexpr const char* kSkipPt2 = "  (no install - skip)\n";

std::array<int, 4> colours_of(const goc::core::World& w) {
    std::array<int, 4> c{-1, -1, -1, -1};
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) c[g] = w.gangs()[g].colour_index;
    return c;
}

}  // namespace

// Every pick on Scene1's four seats (the player is seat 0): the player takes the pick, the
// rivals the three colours left in ascending order. Orange (3) -> {3, 0, 1, 2}.
GOC_TEST(pt2_fill_is_0x46B7C0_single_player_arm) {
    BookRig r("pt2fill");
    if (!r.load()) {
        std::printf(kSkipPt2);
        return;
    }
    EXPECT_EQ(r.human(), 0);
    EXPECT(r.world.gangs().size() >= 4);
    const std::array<std::array<int, 4>, 4> want{{
        {0, 1, 2, 3}, {1, 0, 2, 3}, {2, 0, 1, 3}, {3, 0, 1, 2}}};
    for (int pick = 0; pick < 4; ++pick) {
        r.world.set_human_gang_colour(pick);
        EXPECT(colours_of(r.world) == want[static_cast<std::size_t>(pick)]);
    }
    // A colour byte 0xFF (v26 == 0) picks nothing: every seat the next colour in turn.
    r.world.set_human_gang_colour(3);
    r.world.set_human_gang_colour(-1);
    EXPECT((colours_of(r.world) == std::array<int, 4>{0, 1, 2, 3}));
    // The command surface runs the same fill (the app's New Game path).
    r.cmd.set_gang_colour({3});
    EXPECT((colours_of(r.world) == std::array<int, 4>{3, 0, 1, 2}));
}

// The map views' +0x214 bytes and the frame / text picks by row.
GOC_TEST(pt2_rows_drive_the_frame_and_text_picks) {
    EXPECT_EQ(poi::hq_circle_row(3), 12);
    EXPECT_EQ(poi::hq_circle_row(3, true), 16);
    EXPECT_EQ(poi::gang_star_row(3), 37);
    EXPECT_EQ(poi::gang_star_row(0, true), 17);
    EXPECT_EQ(poi::dots_ring_row(2), 2);
    const poi::GangRows rows{3, 0, 1, 2};
    EXPECT_EQ(poi::row_of(rows, 0), 3);
    EXPECT_EQ(poi::row_of(rows, 1), 0);
    EXPECT_EQ(poi::row_of(rows, 4), 3);   // Slot & 3
    for (int row = 0; row < 4; ++row) {
        const auto a = goc::present::gang_text_colour_row(row);
        const auto b = goc::present::kGangTextRowRgba[row];
        EXPECT(a.r == b.r && a.g == b.g && a.b == b.b);
    }
    BookRig r("pt2rows");
    if (!r.load()) {
        std::printf(kSkipPt2);
        return;
    }
    EXPECT((goc::game::gang_rows(r.world) == poi::kIdentityRows));   // Scene1's section-6 map
    r.world.set_human_gang_colour(3);
    EXPECT((goc::game::gang_rows(r.world) == rows));
    EXPECT_EQ(goc::game::gang_colour_row(r.world, 0), 3);
    EXPECT_EQ(goc::game::gang_colour_row(r.world, 3), 2);
}

// The city plan's HQ circle (0x4EE5B0, fr 13 + row) follows the owner's row: the
// player's HQ in an Orange game is the orange circle, not the slot-0 red.
GOC_TEST(pt2_city_plan_hq_circle_follows_the_colour) {
    BookRig r("pt2plan");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipPt2);
        return;
    }
    const goc::core::CityGrid& grid = *r.world.grid();
    const goc::present::CityPlanView view(grid, goc::present::CityPlanArt{});
    const int h = r.human();
    int found = 0;
    for (int br = 0; br < static_cast<int>(grid.height()); ++br)
        for (int bc = 0; bc < static_cast<int>(grid.width()); ++bc) {
            const int f0 = view.hq_marker_frame(bc, br, h);
            if (f0 < 13 || f0 > 16) continue;   // circles only (offices, ill type 10)
            const int row = f0 - 13;
            const poi::GangRows orange{3, 0, 1, 2};
            const int f1 = view.hq_marker_frame(bc, br, h, orange);
            // identity row r = owner slot r; under {3,0,1,2} slot r takes orange[r].
            EXPECT_EQ(f1, 13 + orange[static_cast<std::size_t>(row)]);
            ++found;
        }
    EXPECT(found > 0);
}

// GOCS v104: the colours ride the save. A scenario reload keeps an edited map; a generated
// city's menu load (Session::start_save, which never reapplies a pick) keeps the Orange fill.
GOC_TEST(pt2_savestate_v104_carries_the_colours) {
    BookRig r("pt2save");
    if (!r.load()) {
        std::printf(kSkipPt2);
        return;
    }
    r.world.set_human_gang_colour(3);
    const std::string tmp = goctest::temp_fixture("goc_pt2_v104");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    EXPECT(goc::core::current_save_version() >= 104u);
    {
        BookRig r2("pt2save2");
        EXPECT(r2.load());
        EXPECT((colours_of(r2.world) == std::array<int, 4>{0, 1, 2, 3}));
        EXPECT(goc::core::load_world_state(r2.world, "Scene1", tmp));
        EXPECT((colours_of(r2.world) == std::array<int, 4>{3, 0, 1, 2}));
    }
    std::remove(tmp.c_str());
}

GOC_TEST(pt2_generated_city_menu_load_keeps_the_pick) {
    BookRig r("pt2gen");
    if (!r.assets_ok) {
        std::printf(kSkipPt2);
        return;
    }
    EXPECT(r.session->generate_scene(7, 1, 1, "L. Test"));
    EXPECT((colours_of(r.world) == std::array<int, 4>{0, 1, 2, 3}));   // city_gen's seats
    r.cmd.set_gang_colour({3});
    EXPECT((colours_of(r.world) == std::array<int, 4>{3, 0, 1, 2}));
    const std::string tmp = goctest::temp_fixture("goc_pt2_gen");
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, tmp));
    {
        BookRig r2("pt2gen2");
        const goc::game::Session::StartResult res = r2.session->start_save(tmp, 1, 1, "L. Test");
        EXPECT(res.started);
        EXPECT((colours_of(r2.world) == std::array<int, 4>{3, 0, 1, 2}));
        // The in-session reload of a v104 file keeps the file's colours too.
        goc::core::SaveView sv;
        r2.world.set_human_gang_colour(1);
        EXPECT(r2.session->reload_from_save(tmp, sv));
        EXPECT((colours_of(r2.world) == std::array<int, 4>{3, 0, 1, 2}));
    }
    std::remove(tmp.c_str());
}
