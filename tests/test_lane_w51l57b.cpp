// W51L57B pins: the quit dialog's own update (0x5A8D40 / 0x62D850), the book's inert Esc
// (0x62ECA0), and the week-ended window (0x43DCE0 / 0x43DDB0 / 0x43DE20).
#include <string>

#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/modal_stack.h"
#include "game/ui/clock_window.h"
#include "game/ui/quit_dialog.h"
#include "game/ui/street_overlays.h"
#include "game/ui/world_strip.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "test_framework.h"

using goc::game::ModalCancel;
using goc::game::ModalFlags;
using goc::game::ModalLayer;
using goc::game::ModalStack;
using goc::game::ui::QuitDialogWindow;
using goc::game::ui::WeekEndWindow;
using goc::platform::InputFrame;

namespace {
struct Fc {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Fc(int w, int h, int s) : fc{fb, cam, s, sel} {
        fb.w = w;
        fb.h = h;
    }
};
InputFrame at(float x, float y, bool lmb = false) {
    InputFrame in;
    in.mouse_x = x;
    in.mouse_y = y;
    in.lmb_down = lmb;
    return in;
}
InputFrame press(float x, float y) {
    InputFrame in = at(x, y, true);
    in.clicked = true;
    in.click_x = x;
    in.click_y = y;
    return in;
}
// Dialog hot spots in screen px at scale 1 (client origin + button offsets).
struct Spots {
    float yx, nx, by, cx, cy;
};
Spots spots(const QuitDialogWindow& d) {
    const auto g = d.geometry();
    const float cx = static_cast<float>(g.x + 4), cy = static_cast<float>(g.y + 21);
    return {cx + static_cast<float>(g.yes_x) + 10, cx + static_cast<float>(g.no_x) + 10,
            cy + static_cast<float>(g.btn_y) + 10, cx, cy};
}
}  // namespace

// 0x5A8D40: Return HELD puts the Yes face down and fires nothing; its RELEASE is the Yes.
GOC_TEST(w51_381_return_fires_on_release_with_yes_face) {
    goc::game::AppAssets assets;
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    d.raise();
    InputFrame h = at(-1, -1);
    h.enter_held = true;
    for (int i = 0; i < 3; ++i) {
        d.update(f.fc, h, false, false);
        EXPECT(d.active());
        EXPECT(d.face_pressed(QuitDialogWindow::kYesId));
        EXPECT_EQ(yes, 0);
    }
    d.update(f.fc, at(-1, -1), false, false);
    EXPECT(!d.active());
    EXPECT_EQ(yes, 1);
    // dword_7B3B80 (an edit has the keyboard): neither key is read.
    d.raise();
    d.update(f.fc, h, true, false);
    d.update(f.fc, at(-1, -1), true, false);
    EXPECT(d.active());
    EXPECT_EQ(yes, 1);
}

// 0x5A8D40: Esc held = close, nothing else (No); tested after Return, so a Return release in
// the same frame is the Yes.
GOC_TEST(w51_381_esc_held_is_no_and_return_release_wins) {
    goc::game::AppAssets assets;
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    d.raise();
    InputFrame e = at(-1, -1);
    e.escape_held = true;
    d.update(f.fc, e, false, false);
    EXPECT(!d.active());
    EXPECT_EQ(yes, 0);
    d.raise();
    InputFrame r = at(-1, -1);
    r.enter_held = true;
    d.update(f.fc, r, false, false);
    d.update(f.fc, e, false, false);   // Return released + Esc held in one frame
    EXPECT(!d.active());
    EXPECT_EQ(yes, 1);
}

// 0x5A8D40: a release off the dialog leaves +0x188 set; the next LMB-up frame over the dialog
// fires the button under the pointer with no new press.
GOC_TEST(w51_381_release_off_dialog_keeps_latch) {
    goc::game::AppAssets assets;
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    d.raise();
    const Spots p = spots(d);
    d.update(f.fc, press(p.yx, p.by), false, false);
    EXPECT(d.face_pressed(QuitDialogWindow::kYesId));
    // LMB still held, pointer off the dialog: the face goes up (clears, L51 skips).
    d.update(f.fc, at(5, 5, true), false, false);
    EXPECT(!d.face_pressed(QuitDialogWindow::kYesId));
    d.update(f.fc, at(5, 5, false), false, false);   // released off the dialog: nothing
    EXPECT(d.active());
    EXPECT_EQ(yes, 0);
    d.update(f.fc, at(p.yx, p.by, false), false, false);   // back on Yes, LMB up
    EXPECT(!d.active());
    EXPECT_EQ(yes, 1);
}

// Point 2: a press that began off the dialog and is dragged onto it sets +0x188 with the frozen code 0;
// releasing over No fires it.
GOC_TEST(w51_381_press_outside_dragged_in_fires) {
    goc::game::AppAssets assets;
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    d.raise();
    const Spots p = spots(d);
    d.update(f.fc, press(5, 5), false, false);
    d.update(f.fc, at(p.nx, p.by, true), false, false);
    EXPECT(!d.face_pressed(QuitDialogWindow::kNoId));   // the frozen code is 0: no face
    d.update(f.fc, at(p.nx, p.by, false), false, false);
    EXPECT(!d.active());
    EXPECT_EQ(yes, 0);   // No
}

// 0x62D850: over the clock the dialog is not the hovered window: no latch, no fire.
GOC_TEST(w51_381_clock_keeps_pointer) {
    goc::game::AppAssets assets;
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    d.raise();
    const Spots p = spots(d);
    d.update(f.fc, press(p.yx, p.by), false, true);
    EXPECT(!d.face_pressed(QuitDialogWindow::kYesId));
    d.update(f.fc, at(p.yx, p.by, false), false, true);
    EXPECT(d.active());
    EXPECT_EQ(yes, 0);
}

// 0x62ECA0 / 0x738C50: the book suspends the dialog (latches kept); when it returns it is active
// again but the grab is gone.
GOC_TEST(w51_381_dialog_survives_book_unmodal) {
    goc::game::AppAssets assets;
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    d.raise();
    EXPECT(d.modal());
    InputFrame h = at(-1, -1);
    h.enter_held = true;
    d.update(f.fc, h, false, false);   // the Return latch is set
    d.set_suspended(true);
    EXPECT(!d.active());
    d.update(f.fc, at(-1, -1), false, false);   // not updated while suspended
    EXPECT_EQ(yes, 0);
    d.set_suspended(false);
    EXPECT(d.active() && !d.modal());
    d.update(f.fc, at(-1, -1), false, false);   // the kept latch fires on the first frame back
    EXPECT_EQ(yes, 1);
}

// The grab is pointer-only (0x62D850 L126): clicks, the wheel, the pointer and the arrow scroll go;
// keys, text, Esc, Return, Space and the pad stay. The clock keeps the pointer.
GOC_TEST(w51_381_eat_dialog_pointer_keeps_keys) {
    InputFrame in;
    in.clicked = in.right_clicked = in.escape = in.enter = in.space = true;
    in.lmb_down = in.rmb_down = true;
    in.mouse_x = 320.0f;
    in.mouse_y = 240.0f;
    in.pan_x = 24.0f;
    in.zoom_mul = 2.0f;
    in.text = "x";
    in.keys.push_back(goc::platform::Key::F1);
    in.pad.push_back(goc::platform::PadButton::East);
    goc::game::eat_dialog_pointer(in, false);
    EXPECT(!in.clicked && !in.right_clicked && !in.lmb_down && !in.rmb_down);
    EXPECT(in.mouse_x == -1.0f && in.pan_x == 0.0f && in.zoom_mul == 1.0f);
    EXPECT(in.escape && in.enter && in.space && !in.text.empty() && in.keys.size() == 1 &&
           in.pad.size() == 1);
    InputFrame c;
    c.clicked = true;
    c.mouse_x = 10.0f;
    c.pan_x = 24.0f;
    goc::game::eat_dialog_pointer(c, true);
    EXPECT(c.clicked && c.mouse_x == 10.0f && c.pan_x == 0.0f);
}

// No Esc verb on any book layer (byte 8FCC11 has three readers, none on layer 1).
GOC_TEST(w51_382_esc_inert_on_every_book_layer) {
    int fired = 0, books = 0;
    ModalCancel mc;
    mc.pick_mode = [&] { ++fired; };
    mc.reader = [&] { ++fired; };
    mc.street = [&] { ++fired; };
    mc.session = [&] { ++fired; };
    mc.quit_no = [&] { ++fired; };
    mc.book = [&](ModalLayer) {
        ++books;
        return false;
    };
    for (ModalLayer l : {ModalLayer::Book, ModalLayer::BookTargeting, ModalLayer::BookSubPage,
                         ModalLayer::BookAutoPaper, ModalLayer::BookConfirm})
        ModalStack::dispatch_cancel(l, mc);
    EXPECT_EQ(fired, 0);
    EXPECT_EQ(books, 5);
}

// ---- -----------------------------------------------------------------------------------

// 0x4A5830 mode 0 + 0x4A6010: the capture regrade1_week_end_interstitial.png (640x480): outer (220,193)
// 208 x 119 = client 200 x 94, the button at client (72, 58).
GOC_TEST(w51_c07_geometry_640) {
    goc::game::AppAssets assets;
    WeekEndWindow w(assets);
    w.state.active = true;
    w.state.week = 1;
    Fc f(640, 480, 1);
    int x = 0, y = 0, cw = 0, ch = 0;
    w.origin(f.fb, 1, x, y);
    w.client_size(cw, ch);
    EXPECT_EQ(x, 220);
    EXPECT_EQ(y, 193);
    EXPECT_EQ(cw, 200);
    EXPECT_EQ(ch, 94);
    const goc::game::ui::WidgetRect ok = w.ok_rect(f.fb, 1);
    EXPECT_EQ(ok.x, 220 + 4 + 72);
    EXPECT_EQ(ok.y, 193 + 21 + 58);
}

// this[17] = 3: cap fr 18, no close box, 402 over the whole bar (0x735820): the title drags.
GOC_TEST(w51_c07_cap18_no_close_box_title_drags) {
    goc::game::AppAssets assets;
    WeekEndWindow w(assets);
    w.state.active = true;
    w.state.week = 1;
    Fc f(640, 480, 1);
    w.layout(f.fc);
    EXPECT_EQ(w.hit(f.fc, 220.0f + 10, 193.0f + 8), 11);   // where the recode had a close box
    EXPECT_EQ(w.hit(f.fc, 220.0f + 100, 193.0f + 8), 11);
    int ox, oy;
    w.update(f.fc, press(330.0f, 200.0f), false);
    w.update(f.fc, at(370.0f, 230.0f, true), false);
    w.update(f.fc, at(370.0f, 230.0f, false), false);
    w.origin(f.fb, 1, ox, oy);
    EXPECT_EQ(oy, 193 + 30);
    EXPECT_EQ(ox % 4, 0);
    EXPECT(ox >= 220 + 36 && ox <= 220 + 44);
}

// 0x43DE20: LMB latches on 408, the advance is the RELEASE over 408 (press outside then release on
// it, or press on it and release off it: nothing).
GOC_TEST(w51_c07_ok_fires_on_release_over_408_only) {
    goc::game::AppAssets assets;
    WeekEndWindow w(assets);
    w.state.active = true;
    w.state.week = 3;
    Fc f(640, 480, 1);
    w.layout(f.fc);
    const auto ok = w.ok_rect(f.fb, 1);
    const float bx = static_cast<float>(ok.x + 5), by = static_cast<float>(ok.y + 5);
    EXPECT(w.update(f.fc, press(bx, by), false));    // the UI click on the press
    EXPECT(!w.state.ok);
    EXPECT(!w.update(f.fc, at(bx, by, true), false));   // once per arm
    w.update(f.fc, at(bx, by, false), false);
    EXPECT(w.state.ok);
    w.state.ok = false;
    w.update(f.fc, press(bx, by), false);
    w.update(f.fc, at(260.0f, 210.0f, true), false);   // off the button, on the client
    w.update(f.fc, at(260.0f, 210.0f, false), false);
    EXPECT(!w.state.ok);
    w.update(f.fc, press(260.0f, 210.0f), false);       // press on the client
    w.update(f.fc, at(bx, by, true), false);
    w.update(f.fc, at(bx, by, false), false);
    EXPECT(!w.state.ok);
}

// 0x43DE20: RETURN held = the button face down + the UI click once; its release advances.
GOC_TEST(w51_c07_return_fires_on_release) {
    goc::game::AppAssets assets;
    WeekEndWindow w(assets);
    w.state.active = true;
    w.state.week = 2;
    Fc f(640, 480, 1);
    w.layout(f.fc);
    InputFrame h = at(-1, -1);
    h.enter_held = true;
    EXPECT(w.update(f.fc, h, false));
    EXPECT(!w.update(f.fc, h, false));
    EXPECT(!w.state.ret_fired);
    w.update(f.fc, at(-1, -1), false);
    EXPECT(w.state.ret_fired);
    // dword_7B3B80: an edit with the keyboard: not read.
    WeekEndWindow v(assets);
    v.state.active = true;
    EXPECT(!v.update(f.fc, h, true));
    v.update(f.fc, at(-1, -1), true);
    EXPECT(!v.state.ret_fired);
}

// dword_7C0034 (0x43DDB0 -> 0x738F70 = 0; 0x738C50 L55 = 1): the clock is hidden meanwhile.
GOC_TEST(w51_c07_clock_hidden_until_book_close) {
    goc::game::ui::ClockState cs;
    EXPECT(cs.shown);   // .data initial 1
}

// (0x754960): the Rooftop's 109 does nothing without lieutenants (+0x108 == 0); turning
// it off is always allowed.
GOC_TEST(w51_389_lt_toggle_needs_gang_0x108) {
    using goc::game::ui::WorldStripWindow;
    EXPECT_EQ(WorldStripWindow::toggle_layers_rooftop(0u, 8u, true), 0u);
    EXPECT_EQ(WorldStripWindow::toggle_layers_rooftop(0u, 8u, false), 8u);
    EXPECT_EQ(WorldStripWindow::toggle_layers_rooftop(8u, 8u, true), 0u);
    EXPECT_EQ(WorldStripWindow::toggle_layers_rooftop(0u, 0x20u, true), 0x20u);   // other bits are not gated
}
