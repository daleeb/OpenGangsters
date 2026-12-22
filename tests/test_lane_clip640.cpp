// Lane clip640: the Clipboard recentre at 640x480 leaves an unpainted band
// at the map's top-left because retail does: 0x50F3C0 / 0x50F050 send the cell's TOP-LEFT corner
// to the map child's 0x4EBB10 / 0x754180, which centre the view on that point (cam = target -
// client / 2) and clamp with the scroll margin ((client / 32) >> 1) + 1 blocks (ctor 0x4EAD90
// +432 / +436), Rooftop rounded up to a multiple of 5 (ctor 0x7534F0 +488 / +492). The band is
// retail's own; the recode's clamp is the same code. -CLIP640.
#include <algorithm>

#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"
#include "test_framework.h"

using goc::present::CityPlanView;
using goc::present::RooftopView;

namespace {
// The Clipboard's right-page map client (kBMapRight w6 x h6 at 640x480, w8 x h8 at the wider page).
void check_corner(int w, int h, bool plan) {
    int cx = 0, cy = 0;
    if (plan) {
        CityPlanView::centre_camera(0, 0, w, h, cx, cy);
        CityPlanView::clamp_camera(40, 32, w, h, 0, cx, cy);
        const int mx = ((w / 32) >> 1) + 1, my = ((h / 32) >> 1) + 1;   // 0x4EAD90
        const int ex = std::max(-w / 2, -32 * mx), ey = std::max(-h / 2, -32 * my);
        EXPECT(cx == ex && cy == ey);
        EXPECT(cx < 0 && cy < 0);   // the off-map band is visible: retail's margin, not a bug
    } else {
        RooftopView::centre_camera(0, 0, w, h, cx, cy);
        RooftopView::clamp_camera(200, 160, w, h, 0, cx, cy);
        int mx = ((w / 20) >> 1) + 1, my = ((h / 20) >> 1) + 1;          // 0x7534F0
        if (mx % 5) mx = mx - mx % 5 + 5;
        if (my % 5) my = my - my % 5 + 5;
        EXPECT(cx == std::max(-w / 2, -20 * mx) && cy == std::max(-h / 2, -20 * my));
        EXPECT(cx < 0 && cy < 0);
    }
}
}  // namespace

GOC_TEST(clip640_recentre_corner_band_is_retails_scroll_margin) {
    check_corner(273, 419, true);    // 640x480 right-page map client
    check_corner(273, 419, false);
    check_corner(335, 523, true);    // the wider page: same rule
    check_corner(335, 523, false);
}
