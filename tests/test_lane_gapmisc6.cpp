// Lane gapmisc round 6: (" round 6").
// The Rooftop and City Plan windows are the same framed window as the street's: the frame
// (8 x 25) and the title band are drawn by WorldStripWindow::draw for every style (0x736FA0), the
// strip sits at (4,21) and the map starts under it (border rows
// 0-3, title 4-19, strip 20-44, map from 45; client 632 x 455 at 640 x 480).
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/world_strip.h"
#include "test_framework.h"

using goc::game::ui::CityPlanWindow;
using goc::game::ui::RooftopWindow;
using goc::game::ui::WorldStripWindow;

GOC_TEST(gapmisc6_the_rooftop_and_city_plan_share_the_street_windows_frame) {
    EXPECT_EQ(WorldStripWindow::kFrameW, 8);
    EXPECT_EQ(WorldStripWindow::kFrameH, 25);
    EXPECT_EQ(RooftopWindow::kFrameW, WorldStripWindow::kFrameW);
    EXPECT_EQ(RooftopWindow::kFrameH, WorldStripWindow::kFrameH);
    EXPECT_EQ(CityPlanWindow::kFrameW, WorldStripWindow::kFrameW);
    EXPECT_EQ(CityPlanWindow::kFrameH, WorldStripWindow::kFrameH);
    // Strip origin (4,21); the map starts at y = 21 + 24 = 45.
    EXPECT_EQ(RooftopWindow::kOriginX, 4);
    EXPECT_EQ(RooftopWindow::kOriginY + RooftopWindow::kStripH, 45);
    EXPECT_EQ(CityPlanWindow::kOriginX, 4);
    EXPECT_EQ(CityPlanWindow::kOriginY + CityPlanWindow::kStripH, 45);
    // 640 x 480: client 632 x 455 (strip included).
    EXPECT_EQ(640 - RooftopWindow::kFrameW, 632);
    EXPECT_EQ(480 - RooftopWindow::kFrameH, 455);
}
