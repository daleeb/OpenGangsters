// L54 (ui_menu_modes): the Watch / Rooftop mini map and watch-window pins.
//  A tram heading nudge, B freeze gate        (0x4A9F60 L358 / L678)
//  mobile range truncation, rail inclusive    (0x4A9F60)
//  follow scroll bit 0, signed words          (0x4A9380)
//  double-click time from the OS              (0x764A70)
//  the band as retail keeps it                (0x4A91C0 / 0x4A97F0 / 0x4A9C20)
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/move/rail.h"
#include "game/frame_context.h"
#include "game/ui/chrome.h"
#include "game/ui/watch_windows.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/rooftop_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

using goc::assets::Rgba;
using goc::game::ui::WatchWindows;
using goc::present::Camera;
using goc::present::Framebuffer;

namespace {

bool same(const Rgba& a, const Rgba& b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

// A tram entity (tag 8) at a street-free place; the tag-8 arm has no cell gate.
goc::core::Entity tram(int col, int row, int sub, std::uint8_t heading) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Vehicle;
    e.raw_tag = 8;
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = static_cast<std::int8_t>(sub);
    e.sub_y = static_cast<std::int8_t>(sub);
    e.heading = heading;
    return e;
}

struct Roof {
    rev3::BookRig rig{"w51l54_roof"};
    goc::present::RooftopArt art;
    bool ok = false;
    Roof() {
        if (!rig.load() || !rig.world.grid() || !rig.assets.pal || !rig.assets.roof_tiles ||
            !rig.assets.templates || !rig.assets.medmap_bank)
            return;
        art.roofs = &*rig.assets.roof_tiles;
        art.templates = &*rig.assets.templates;
        art.medmap = &*rig.assets.medmap_bank;
        art.dots = rig.assets.dots_bank ? &*rig.assets.dots_bank : nullptr;
        art.pal = &*rig.assets.pal;
        ok = true;
    }
    Framebuffer shot(const goc::present::RooftopFrame& f, int w, int h,
                     const std::vector<goc::core::Entity>& ents) {
        const goc::present::RooftopView view(*rig.world.grid(), art);
        Framebuffer fb;
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, Rgba{0, 0, 0, 255});
        view.render(fb, 0, 0, w, h, f, &ents);
        return fb;
    }
};

struct Box { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; int n = 0; };

Box diff_box(const Framebuffer& a, const Framebuffer& b) {
    Box bx;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * a.w + x;
            if (same(a.px[i], b.px[i])) continue;
            bx.x0 = std::min(bx.x0, x);
            bx.y0 = std::min(bx.y0, y);
            bx.x1 = std::max(bx.x1, x);
            bx.y1 = std::max(bx.y1, y);
            ++bx.n;
        }
    return bx;
}

}  // namespace

// ---- A: the tram's +0x4A heading nudges the blip ---------------------------------
GOC_TEST(w51_352_rooftop_tram_nudge_by_heading) {
    Roof t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    goc::present::RooftopFrame f;
    f.cam_x = 20 * 60 - 100;
    f.cam_y = 20 * 60 - 100;
    const Framebuffer base = t.shot(f, 200, 200, {});
    Box b[4];
    for (int h = 0; h < 4; ++h)
        b[h] = diff_box(base, t.shot(f, 200, 200, {tram(60, 60, 48, static_cast<std::uint8_t>(h))}));
    for (int h = 0; h < 4; ++h) EXPECT(b[h].n > 0);
    // heading 0: x - 1; 1: y - 1; 2: x + 2; 3: y + 2 (0x4A9F60, n = 4).
    EXPECT_EQ(b[1].x0 - b[0].x0, 1);
    EXPECT_EQ(b[1].y0 - b[0].y0, -1);
    EXPECT_EQ(b[2].x0 - b[0].x0, 3);
    EXPECT_EQ(b[2].y0 - b[0].y0, 0);
    EXPECT_EQ(b[3].x0 - b[0].x0, 1);
    EXPECT_EQ(b[3].y0 - b[0].y0, 2);
}

// The heading a tram takes at a switch (0x621020 :888 / :910 / :933 / :1057) and its draw
// nudges agree with the s14 type record's n = 4.
GOC_TEST(w51_352_tram_heading_by_new_rail) {
    using goc::core::RailSystem;
    EXPECT_EQ(static_cast<int>(RailSystem::tram_heading_for(true, 72)), 0);    // north
    EXPECT_EQ(static_cast<int>(RailSystem::tram_heading_for(true, 24)), 2);    // south
    EXPECT_EQ(static_cast<int>(RailSystem::tram_heading_for(false, 72)), 1);   // east
    EXPECT_EQ(static_cast<int>(RailSystem::tram_heading_for(false, 24)), 3);   // west
}

// ---- B: the freeze gate ----------------------------------------------------------
GOC_TEST(w51_352_rooftop_freeze_gate) {
    Roof t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    goc::present::RooftopFrame f;
    f.cam_x = 20 * 60 - 100;
    f.cam_y = 20 * 60 - 100;
    const std::vector<goc::core::Entity> ents{tram(60, 60, 48, 0)};
    const Framebuffer none = t.shot(f, 200, 200, {});
    const Framebuffer live = t.shot(f, 200, 200, ents);
    f.mobiles = false;
    const Framebuffer frozen = t.shot(f, 200, 200, ents);
    EXPECT(diff_box(none, live).n > 0);
    EXPECT_EQ(diff_box(none, frozen).n, 0);   // no blip; the cell art is unchanged
}

// ---- the mobile pass walks the truncated cam / 20 -------------------------------
GOC_TEST(w51_353_rooftop_mobile_range_truncates) {
    Roof t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    goc::present::RooftopFrame f;
    f.cam_x = -5;      // div(-5, 20) = 0 (truncation): walks columns 0 .. 99 / 20 + 1 = 5
    f.cam_y = 20 * 60 - 100;
    const Framebuffer none = t.shot(f, 99, 200, {});
    // A tram in column 5, sub 0: anchor x = 100 + 5 = 105, its blip reaches into the view.
    EXPECT(diff_box(none, t.shot(f, 99, 200, {tram(5, 60, 0, 1)})).n > 0);
    // Column -1 is off both walks.
    EXPECT_EQ(diff_box(none, t.shot(f, 99, 200, {tram(-1, 60, 0, 1)})).n, 0);
}

// ---- the follow scroll ----------------------------------------------------------
GOC_TEST(w51_354_follow_scroll_clears_bit0) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.fine_col = 110;
    e.fine_row = 90;
    e.sub_x = 30;
    e.sub_y = 61;
    int sx = 0, sy = 0;
    // X = 19291, wy - wx = -1889 (C truncation: -944), view 124 x 239.
    WatchWindows::follow_scroll(e, false, 124, 239, sx, sy);
    EXPECT_EQ(sx, 19228);                     // (19291 - 62) & ~1
    EXPECT_EQ(sy, -944 - 119 - 96);
    WatchWindows::follow_scroll(e, true, 124, 239, sx, sy);
    EXPECT_EQ(sx, 19352);                     // (19291 + 62) & ~1
    EXPECT_EQ(sy, -944 + 119 + 192);
    // An even X - w / 2 keeps its value: the same man one sub pixel over.
    e.sub_x = 31;
    WatchWindows::follow_scroll(e, false, 124, 239, sx, sy);
    EXPECT_EQ(sx, 19230 - 0);                 // X = 19292, - 62 = 19230, already even
    // Odd widths: w / 2 truncates.
    WatchWindows::follow_scroll(e, false, 125, 240, sx, sy);
    EXPECT_EQ(sx, (19292 - 62) & ~1);
    // The position words are signed (0x4A9380): an off-map -1 is -96, not 65535 * 96.
    e.fine_col = 0xFFFF;
    e.fine_row = 0;
    e.sub_x = 0;
    e.sub_y = 0;
    WatchWindows::follow_scroll(e, false, 100, 100, sx, sy);
    EXPECT_EQ(sx, (-96 - 50) & ~1);
}

// His map point lands at retail's integer x / y at every chrome scale, odd widths too.
GOC_TEST(w51_354_follow_camera_screen_position) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.fine_col = 33;
    e.fine_row = 47;
    e.sub_x = 17;
    e.sub_y = 80;
    float mx = 0.0f, my = 0.0f;
    goc::present::IsoView::cell_to_view(33, 47, 17, 80, mx, my);
    const int X = 96 * 33 + 17 + 96 * 47 + 80;
    const int Vy = ((96 * 47 + 80) - (96 * 33 + 17)) / 2;
    for (const int vw : {99, 124})
        for (const int flip : {0, 1})
            for (const int S : {1, 2}) {
                const int vh = 201;
                Camera cam;
                WatchWindows::follow_camera(e, flip != 0, vw, vh, cam);
                cam.set_zoom(static_cast<float>(S));
                cam.set_flipped(flip != 0);
                float sx = 0.0f, sy = 0.0f;
                cam.world_to_screen(mx, my, static_cast<float>(vw * S),
                                    static_cast<float>(vh * S), sx, sy);
                int rx = 0, ry = 0, scx = 0, scy = 0;
                WatchWindows::follow_scroll(e, flip != 0, vw, vh, scx, scy);
                if (flip == 0) {          // 0x7380D0: x = wx + wy - sx, y = (wy - wx) / 2 - sy - 48
                    rx = X - scx;
                    ry = Vy - scy - 48;
                } else {                  // x = sx - wy - wx, y = sy + (wx - wy) / 2 - 144
                    rx = scx - X;
                    ry = scy - Vy - 144;
                }
                EXPECT(sx == static_cast<float>(rx * S));
                EXPECT(sy == static_cast<float>(ry * S));
                EXPECT_EQ(cam.scroll_x(), scx);
            }
}

// ---- rigs with the watch windows ---------------------------------------------------------
namespace {
struct WW {
    rev3::BookRig rig{"w51l54_watch"};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    std::unique_ptr<WatchWindows> ww;
    int hg = -1;
    bool ok = false;
    WW() {
        if (!rig.load() || !rig.session->view || !rig.world.grid() || !rig.assets.pal ||
            !rig.assets.tip_font)
            return;
        hg = goc::game::human_gang_idx(rig.world);
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        ww = std::make_unique<WatchWindows>(rig.world, rig.assets, *rig.wq, rig.session->view);
        ok = hg >= 0;
    }
    std::size_t find(bool local, int lo, int hi, std::size_t skip = SIZE_MAX) {
        const auto& all = rig.world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const goc::core::Entity& e = all[i];
            if (i == skip || e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map())
                continue;
            if (e.raw_tag < lo || e.raw_tag > hi) continue;
            if ((e.gang == hg) == local) return i;
        }
        return SIZE_MAX;
    }
    bool open(std::size_t m) {
        return m != SIZE_MAX && ww->open(static_cast<std::uint32_t>(m) + 1, 1024, 768, 1);
    }
    goc::core::Entity& ent(std::size_t i) { return rig.world.entities_mutable().all_mutable()[i]; }
};
}  // namespace

// ---- the double-click time ------------------------------------------------------
GOC_TEST(w51_355_double_click_time_injected) {
    WW t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    t.ww->set_double_click_ms(300);
    EXPECT(t.ww->double_click_time_s() == 0.3);
    EXPECT(t.ww->double_click_lock_s() == 1.2);   // 4 x the time, integer ms
    goc::platform::InputFrame in;
    bool pulse = false;
    const auto frame = [&](bool down, double dt) {
        in.clicked = down && !in.lmb_down;
        in.lmb_down = down;
        t.ww->track(in, t.fc);
        pulse = t.ww->double_click();
        t.ww->tick(dt);
    };
    // The WatchWindows::track latch needs a window list only after its step.
    if (!(t.open(t.find(true, 0x1A, 0x1F)) || t.open(t.find(false, 0x10, 0x1F)))) {
        std::printf("  SKIP: no person to watch\n");
        return;
    }
    frame(true, 0.01);
    EXPECT(!pulse);
    frame(false, 0.25);      // released: the deadline is now + 0.3, 0.25 s on
    frame(true, 0.01);       // 0.25 s after the release: inside 300 ms
    EXPECT(pulse);
    frame(false, 0.01);
    frame(false, 3.0);       // past the 1.2 s lock
    frame(false, 0.01);
    frame(true, 0.01);
    frame(false, 0.35);      // released: the deadline is now + 0.3, 0.35 s on
    frame(true, 0.01);       // 0.35 s after: outside 300 ms
    EXPECT(!pulse);
}

// ---- the band as retail keeps it ------------------------------------------------
GOC_TEST(w51_356_band_kept_after_leaving_gang) {
    WW t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t lt = t.find(true, 0x1B, 0x1F);
    if (!t.open(lt)) {
        std::printf("  SKIP: no local lieutenant\n");
        return;
    }
    const goc::game::ui::WatchWin w0 = t.ww->wins[0];
    EXPECT(w0.band);
    EXPECT(w0.band_h > 0);
    EXPECT(w0.band_line.has_value());
    // He leaves the gang: the update never clears the band (0x4A97F0).
    t.ent(lt).gang = -1;
    t.ww->tick(0.016);
    const goc::game::ui::WatchWin& w1 = t.ww->wins[0];
    EXPECT(w1.band);
    EXPECT_EQ(w1.band_h, w0.band_h);
    EXPECT(w1.band_text == w0.band_text);
    // A relayout (drag / resize frame, 0x4A9C20) rebuilds it from the current line.
    t.ww->relayout_band(t.ww->wins[0]);
    EXPECT(t.ww->wins[0].band);
}

GOC_TEST(w51_356_never_built_window_guard) {
    WW t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t rv = t.find(false, 0x1B, 0x1F);
    if (!t.open(rv)) {
        std::printf("  SKIP: no rival man\n");
        return;
    }
    EXPECT(!t.ww->wins[0].band);
    EXPECT_EQ(t.ww->wins[0].band_h, 0);
    EXPECT(!t.ww->wins[0].band_line.has_value());
    // He joins the local gang: the update builds the band (retail faults on its NULL compare;
    // the recode's guard builds it).
    t.ent(rv).gang = t.hg;
    t.ww->tick(0.016);
    EXPECT(t.ww->wins[0].band);
    EXPECT(t.ww->wins[0].band_line.has_value());
}

GOC_TEST(w51_356_retarget_clears_band_keeps_line) {
    WW t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t lt = t.find(true, 0x1B, 0x1F);
    const std::size_t rv = t.find(false, 0x1B, 0x1F);
    if (!t.open(lt) || rv == SIZE_MAX) {
        std::printf("  SKIP: no local lieutenant / rival man\n");
        return;
    }
    // Fill to 10 windows with other people, then retarget the oldest (the lieutenant).
    const auto& all = t.rig.world.entities().all();
    for (std::size_t i = 0; i < all.size() && t.ww->wins.size() < 10; ++i)
        if (i != lt && i != rv && all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map())
            t.open(i);
    if (t.ww->wins.size() < 10) {
        std::printf("  SKIP: fewer than 10 windows fit\n");
        return;
    }
    const std::string kept = *t.ww->wins[0].band_line;
    t.open(rv);
    const goc::game::ui::WatchWin& w = t.ww->wins.back();
    EXPECT_EQ(w.ent_index1, static_cast<std::uint32_t>(rv) + 1);
    EXPECT(!w.band);
    EXPECT_EQ(w.band_h, 0);
    EXPECT(w.band_line.has_value() && *w.band_line == kept);
}

// ---- title, hit, move, resize, cursor --------------------------------------------
namespace {
struct Wn : WW {
    std::vector<std::pair<int, int>> warps;
    bool ready = false;
    Wn() {
        if (!ok) return;
        ww->warp_cursor = [this](int x, int y) { warps.emplace_back(x, y); };
        const std::size_t m = find(true, 0x1B, 0x1F);
        ready = open(m);
    }
    const goc::game::ui::WatchWin& w() const { return ww->wins.back(); }
    void frame(float mx, float my, bool down) {
        goc::platform::InputFrame in;
        in.mouse_x = mx;
        in.mouse_y = my;
        in.lmb_down = down;
        ww->track(in, fc);
    }
};
}  // namespace

GOC_TEST(w51_358_open_quantises_x) {
    WW t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t a = t.find(true, 0x1B, 0x1F);
    const std::size_t b = t.find(false, 0x10, 0x1F);
    if (!t.open(a) || !t.open(b)) {
        std::printf("  SKIP: no people\n");
        return;
    }
    EXPECT(t.ww->wins[0].x == 4.0f);
    EXPECT(t.ww->wins[1].x == 136.0f);   // slot L 137 & ~3 (0x736B90)
    EXPECT_EQ(t.ww->wins[1].cw & 3, 0);
}

GOC_TEST(w51_358_title_centred_pal255) {
    Wn t;
    if (!t.ready) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const goc::game::ui::WatchWin w = t.w();
    const int x = static_cast<int>(w.x), y = static_cast<int>(w.y);
    t.fb.px.assign(t.fb.px.size(), Rgba{0, 0, 0, 255});
    t.ww->draw(t.fc);
    Framebuffer base;
    base.w = t.fb.w;
    base.h = t.fb.h;
    base.px.assign(t.fb.px.size(), Rgba{0, 0, 0, 255});
    goc::game::ui::draw_chrome_window(base, t.rig.assets, 1, x, y, w.cw, w.ch, "");
    const Rgba& ink = (*t.rig.assets.pal)[255];
    int x0 = 1 << 30, x1 = -1, n = 0, other = 0;
    for (int yy = y + 2; yy < y + 21; ++yy)
        for (int xx = x; xx < x + w.cw + 8; ++xx) {
            const std::size_t i = static_cast<std::size_t>(yy) * t.fb.w + xx;
            if (same(t.fb.px[i], base.px[i])) continue;
            if (same(t.fb.px[i], ink)) {
                x0 = std::min(x0, xx);
                x1 = std::max(x1, xx);
                ++n;
            } else {
                ++other;
            }
        }
    EXPECT(n > 0);
    EXPECT_EQ(other, 0);   // only palette 255 ink was added over the bare chrome
    // Centred between the cap (x + 69 - 41) and the right border (x + 4 + cw), within the glyph
    // side bearings.
    const int left = x + 69 - 41, right = x + 4 + w.cw;
    EXPECT(std::abs((x0 + x1) / 2 - (left + right) / 2) <= 3);
}

GOC_TEST(w51_358_move_delta_and_quantise) {
    Wn t;
    if (!t.ready) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    goc::game::FrameContext& fc = t.fc;
    // Press the title at raw x 100 past the window left; no motion moves it (the delta is 0).
    const float px = t.w().x + 100.0f, py = t.w().y + 10.0f;
    EXPECT(t.ww->click(fc, px, py));
    EXPECT(t.w().dragging);
    const float x0 = t.w().x, y0 = t.w().y;
    t.frame(px, py, true);
    EXPECT(t.w().x == x0 && t.w().y == y0);   // x - (last & ~3) + mx, &~3: back on the grid
    // A drag far left clamps at -cw; dragging back follows the DELTA at once (the offset is lost).
    t.frame(-300.0f, py, true);
    EXPECT(t.w().x == static_cast<float>(-t.w().cw));
    const int lastx = -300 > 0 ? -300 : -300;   // last := the raw mouse (-300)
    const int want = (-t.w().cw - (lastx & ~3) + 50) & ~3;
    t.frame(50.0f, py, true);
    EXPECT(t.w().x == static_cast<float>(want));
    // y clamps at 0 and at the screen height.
    t.frame(50.0f, -500.0f, true);
    EXPECT(t.w().y == 0.0f);
    t.frame(50.0f, 5000.0f, true);
    EXPECT(t.w().y == 768.0f);
    t.frame(50.0f, 5000.0f, false);
    EXPECT(!t.w().dragging);
    EXPECT(!t.ww->locked());
}

GOC_TEST(w51_358_resize_right_quantises_w) {
    Wn t;
    if (!t.ready) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const float px = t.w().x + static_cast<float>(t.w().cw) + 4.0f;   // the R band, mx & 3 == 0
    const float py = t.w().y + 100.0f;
    EXPECT(t.ww->click(t.fc, px, py));
    EXPECT_EQ(t.w().resize_code, 6);
    EXPECT(t.ww->locked());
    const int cw0 = t.w().cw;
    t.frame(px, py, true);
    EXPECT_EQ(t.w().cw, cw0);
    t.frame(px + 5.0f, py, true);          // +5 px: w += mxq - last_x = 4
    EXPECT_EQ(t.w().cw, cw0 + 4);
    t.warps.clear();
    t.frame(px + 5.0f, py, false);         // release: 0x7366F0 warps to the last point
    EXPECT(!t.ww->locked());
    EXPECT(!t.warps.empty());
}

GOC_TEST(w51_358_resize_corner_acquire_and_reverts) {
    Wn t;
    if (!t.ready) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const int x = static_cast<int>(t.w().x), y = static_cast<int>(t.w().y);
    const int cw0 = t.w().cw, ch0 = t.w().ch;
    // A left-edge press, then the pointer below the bottom edge: B is acquired, the cursor is
    // warped to (x, Bout) and the size is unchanged that frame.
    EXPECT(t.ww->click(t.fc, static_cast<float>(x + 1), static_cast<float>(y + 100)));
    EXPECT_EQ(t.w().resize_code, 5);
    t.warps.clear();
    t.frame(static_cast<float>(x + 1), static_cast<float>(y + ch0 + 25 + 10), true);
    EXPECT(t.w().edge_b);
    EXPECT_EQ(t.warps.size(), std::size_t{1});
    if (!t.warps.empty()) {
        EXPECT_EQ(t.warps[0].first, x);
        EXPECT_EQ(t.warps[0].second, y + ch0 + 25);
    }
    EXPECT_EQ(t.w().cw, cw0);
    EXPECT_EQ(t.w().ch, ch0);
}

GOC_TEST(w51_358_resize_min_and_max_revert_axes) {
    Wn t;
    if (!t.ready) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const int x = static_cast<int>(t.w().x), y = static_cast<int>(t.w().y);
    const int cw0 = t.w().cw;
    // R edge dragged far left: w < 96 reverts the axis and warps the cursor back to last_x.
    const float px = static_cast<float>(x + cw0 + 4);
    EXPECT(t.ww->click(t.fc, px, static_cast<float>(y + 100)));
    t.warps.clear();
    t.frame(px - 60.0f, static_cast<float>(y + 100), true);
    EXPECT_EQ(t.w().cw, cw0);
    EXPECT(!t.warps.empty());
    if (!t.warps.empty()) EXPECT_EQ(t.warps[0].first, static_cast<int>(px));
    t.frame(px, static_cast<float>(y + 100), false);
    // L edge on a screen 130 wide: w grows past sw - 6 and reverts.
    t.fb.w = 130;
    EXPECT(t.ww->click(t.fc, static_cast<float>(x + 1), static_cast<float>(y + 100)));
    t.frame(0.0f, static_cast<float>(y + 100), true);
    EXPECT_EQ(t.w().cw, cw0);
    EXPECT_EQ(static_cast<int>(t.w().x), x);
}

GOC_TEST(w51_358_cursor_frames) {
    Wn t;
    if (!t.ready) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const int x = static_cast<int>(t.w().x), y = static_cast<int>(t.w().y);
    const int cw = t.w().cw, ch = t.w().ch;
    const auto cur = [&](int dx, int dy) {
        return t.ww->hit(t.fc, static_cast<float>(x + dx), static_cast<float>(y + dy));
    };
    EXPECT_EQ(cur(100, 10), 11);            // 402 movable title
    EXPECT_EQ(cur(10, 10), 8);              // 400 close box
    EXPECT_EQ(cur(1, 100), 12);             // 5 L
    EXPECT_EQ(cur(cw + 4, 100), 12);        // 6 R
    EXPECT_EQ(cur(100, 1), 13);             // 7 T
    EXPECT_EQ(cur(100, ch + 20), 13);       // 8 B
    EXPECT_EQ(cur(1, 1), 14);               // 1 TL
    EXPECT_EQ(cur(cw + 4, ch + 20), 14);    // 4 BR
    EXPECT_EQ(cur(1, ch + 20), 15);         // 2 BL
    EXPECT_EQ(cur(cw + 4, 1), 15);          // 3 TR
    EXPECT_EQ(cur(100, 100), 10);           // 9 client
    EXPECT_EQ(cur(4 + 3, 30), 8);           // 100 strip
    EXPECT_EQ(cur(-50, -50), -1);           // outside
}
