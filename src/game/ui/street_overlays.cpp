#include "game/ui/street_overlays.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui {

using assets::Rgba;

// ---- week-ended interstitial ----------------------------------------------
// Factory type 18 (0x65FA00 @0x65FBEB-@0x65FC0B: 0x4A6010 centres it), ctor 0x43DCE0 over the
// MessageWindow 0x4A5480, init 0x43DDB0 ("Week %i has ended." through 0x4A5830 mode 0), update 0x43DE20.

namespace {
constexpr int kBtnW = 55, kBtnH0 = 32, kLineH = 15;     // Buttons.spr fr 10 / fr 0 and the text line
constexpr int kMargin = 4, kRoom = 32, kClientW = 200;   // 0x4A5480 margins / 0x4A5830 mode 0 width
constexpr int kFaceOk = 10;                              // Buttons.spr fr 10 (+1 pressed)

int btn_w(const AppAssets& a, int fr, int fallback) {
    if (!a.msgbox_buttons || static_cast<std::size_t>(fr) >= a.msgbox_buttons->size()) return fallback;
    return (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].w;
}
int btn_h(const AppAssets& a, int fr, int fallback) {
    if (!a.msgbox_buttons || static_cast<std::size_t>(fr) >= a.msgbox_buttons->size()) return fallback;
    return (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].h;
}
std::string week_text(std::uint32_t week) {
    char t[48];
    std::snprintf(t, sizeof(t), "Week %u has ended.", week);
    return t;
}
// 0x408FC6: inside the frame, on one of its opaque pixels.
bool over_ok(const AppAssets& a, int rx, int ry) {
    if (!a.msgbox_buttons) return rx >= 0 && ry >= 0 && rx < kBtnW && ry < 30;
    if (static_cast<std::size_t>(kFaceOk) >= a.msgbox_buttons->size()) return false;
    const assets::Sprite& s = (*a.msgbox_buttons)[static_cast<std::size_t>(kFaceOk)];
    if (rx < 0 || ry < 0 || rx >= s.w || ry >= s.h) return false;
    return s.pixels[static_cast<std::size_t>(ry) * s.w + rx].a != 0;
}
}  // namespace

WeekEndWindow::Geo WeekEndWindow::geo(int sw, int sh) const {
    Geo g;
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int lh = f ? f->line_height(1) : kLineH;
    const int w10 = btn_w(assets_, kFaceOk, kBtnW);
    const int h0 = btn_h(assets_, 0, kBtnH0);
    const int lines = static_cast<int>(
        wrap_text(f, week_text(state.week), kClientW - 2 * kMargin).size());
    // 0x4A5830: (200, 32 + h0), then one line at a time until the text fits.
    const int base = kRoom + h0;
    const int text = kMargin + lines * lh;
    const int steps = lh > 0 ? (text + lh - 1) / lh : 0;
    g.cw = kClientW;
    g.ch = base + steps * lh;
    g.bx = ((g.cw - 2 * kMargin - w10) >> 1) + kMargin;   // L189
    g.by = g.ch + kRoom - kMargin - base;                  // L211
    g.x = placed_ ? px_ : (((sw - g.cw) >> 1) & ~3);        // 0x4A6010 + 0x736B90
    g.y = placed_ ? py_ : ((sh - g.ch) >> 1);
    return g;
}

void WeekEndWindow::client_size(int& cw, int& ch) const {
    const Geo g = geo(640, 480);
    cw = g.cw;
    ch = g.ch;
}

void WeekEndWindow::origin(const present::Framebuffer& out, int S, int& x, int& y) const {
    const Geo g = geo(out.w / std::max(1, S), out.h / std::max(1, S));
    x = g.x * S;
    y = g.y * S;
}

WidgetRect WeekEndWindow::ok_rect(const present::Framebuffer& out, int S) const {
    const Geo g = geo(out.w / std::max(1, S), out.h / std::max(1, S));
    return {(g.x + kMargin + g.bx) * S, (g.y + 21 + g.by) * S, btn_w(assets_, kFaceOk, kBtnW) * S,
            btn_h(assets_, kFaceOk, 30) * S};
}

void WeekEndWindow::reset_latches() {
    placed_ = false;
    face_down_ = ret_latch_ = pressed_ = dragging_ = false;
    latched_code_ = 0;
}

void WeekEndWindow::layout(const FrameContext&) {
    if (!state.active) reset_latches();
}

// 0x735820 for this[17] == 3: never 400 (402 over the whole bar); 408 over fr 10's pixels.
int WeekEndWindow::code_at(int S, const present::Framebuffer& fb, float x, float y) const {
    if (!state.active) return 0;
    const Geo g = geo(fb.w / S, fb.h / S);
    int code = wnd_hit(S, g.x * S, g.y * S, g.cw, g.ch, 0, 0, x, y);
    if (code == 400) code = 402;
    if (code != 9) return code;
    const int rx = (static_cast<int>(std::floor(x)) - g.x * S) / S - kMargin;
    const int ry = (static_cast<int>(std::floor(y)) - g.y * S) / S - 21;
    return over_ok(assets_, rx - g.bx, ry - g.by) ? kOkId : 9;
}

bool WeekEndWindow::update(const FrameContext& fc, const platform::InputFrame& in,
                           bool text_focus) {
    if (!state.active) {
        reset_latches();
        return false;
    }
    const int S = std::max(1, fc.wnd_scale);
    if (const int sw = fc.fb.w / S, sh = fc.fb.h / S; sw != seen_w_ || sh != seen_h_) {
        if (placed_ && seen_w_ != 0) {   // B107: the picture shrank under a moved window
            const Geo g = geo(sw, sh);
            px_ = std::clamp(px_, 0, std::max(0, sw - g.cw - 2 * kMargin)) & ~3;
            py_ = std::clamp(py_, 0, std::max(0, sh - g.ch - 21 - kMargin));
        }
        seen_w_ = sw;
        seen_h_ = sh;
    }
    bool cue = false;
    face_down_ = false;   // bit 0x80 of the button ids clears every update
    if (!text_focus) {
        if (in.enter_held) {
            if (!ret_latch_) cue = true;   // 0x40745A -> 0x739130 once per arm
            ret_latch_ = true;
            face_down_ = true;
        } else if (ret_latch_) {
            ret_latch_ = false;
            state.ret_fired = true;        // release: close + the book (0x4045FC -> 0x738AA0)
        }
    }
    // 0x7368C0: the hit code is frozen while LMB is held; the title drag (0x7360C0 / 0x736110).
    const int live = code_at(S, fc.fb, in.mouse_x, in.mouse_y);
    if (in.clicked) {
        latched_code_ = code_at(S, fc.fb, in.click_x, in.click_y);
        if (latched_code_ == 402) {
            const Geo g = geo(fc.fb.w / S, fc.fb.h / S);
            if (!placed_) {
                placed_ = true;
                px_ = g.x;
                py_ = g.y;
            }
            dragging_ = true;
            last_x_ = static_cast<int>(in.click_x) / S;
            last_y_ = static_cast<int>(in.click_y) / S;
        }
    } else if (!in.lmb_down) {
        latched_code_ = live;
    }
    if (dragging_) {
        if (in.lmb_down) {
            const int sw = fc.fb.w / S, sh = fc.fb.h / S;
            const int mx = static_cast<int>(in.mouse_x) / S;
            const int my = static_cast<int>(in.mouse_y) / S;
            const Geo g = geo(sw, sh);
            px_ = std::clamp(px_ - (last_x_ & ~3) + mx, -g.cw, sw) & ~3;   // 0x736110
            py_ = std::clamp(py_ - last_y_ + my, 0, sh);
            last_x_ = mx;
            last_y_ = my;
        } else {
            dragging_ = false;
        }
    }
    if (live != 0) {   // only while the window is the hovered one
        if (in.lmb_down || in.clicked) {
            if (latched_code_ == kOkId) {
                if (!pressed_) cue = true;
                pressed_ = true;
                face_down_ = true;
            }
        }
        if (!in.lmb_down && pressed_) {
            pressed_ = false;
            if (live == kOkId) state.ok = true;   // only if the live hit is still 408
        }
    }
    return cue;
}

void WeekEndWindow::draw(FrameContext& fc) {
    if (!state.active) return;
    present::Framebuffer& out = fc.fb;
    const int S = std::max(1, fc.wnd_scale);
    const Geo g = geo(out.w / S, out.h / S);
    const int x = g.x * S, y = g.y * S;
    const int cx = x + kMargin * S, cy = y + 21 * S;
    const Rgba fill = assets_.pal ? (*assets_.pal)[245] : Rgba{209, 203, 165, 255};
    const Rgba ink = assets_.pal ? (*assets_.pal)[76] : Rgba{40, 28, 12, 255};
    fill_rect(out, cx, cy, g.cw * S, g.ch * S, fill);
    draw_chrome_frame(out, assets_, S, x, y, g.cw, g.ch, 18);   // this[17] = 3 -> cap fr 18
    if (assets_.ui_font) {
        const SprFont* f = &*assets_.ui_font;
        const int lh = f->line_height(S);
        int ty = cy + kMargin * S;
        for (const std::string& line : wrap_text(f, week_text(state.week), g.cw - 2 * kMargin)) {
            f->draw(out, cx + kMargin * S, ty, line, ink, S);
            ty += lh;
        }
    }
    if (assets_.msgbox_buttons) {
        const std::size_t fr = static_cast<std::size_t>(kFaceOk + (face_down_ ? 1 : 0));   // 0x4A5730
        if (fr < assets_.msgbox_buttons->size()) {
            const assets::Sprite& s = (*assets_.msgbox_buttons)[fr];
            if (s.w > 0)
                draw_sprite_scaled(out, s, cx + g.bx * S, cy + g.by * S, s.w * S, s.h * S);
        }
    }
}

int WeekEndWindow::hit(const FrameContext& fc, float x, float y) const {
    if (!state.active) return -1;
    const int S = std::max(1, fc.wnd_scale);
    switch (code_at(S, fc.fb, x, y)) {
        case 0: return -1;
        case kOkId: return 8;
        case 402: return 11;   // +0x2C: movable (the whole bar)
        case 9: return 10;
        default: return 9;     // the edges: no resize
    }
}

// The window swallows a press anywhere on it (its own update latches 408 / the title).
bool WeekEndWindow::click(FrameContext& fc, float x, float y) {
    if (!state.active) return false;
    return code_at(std::max(1, fc.wnd_scale), fc.fb, x, y) != 0;
}

// ---- pre-week planning plaque ----------------------------------------------

WidgetRect PlanningPlaque::button_rect(const present::Framebuffer& out) const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int wpre = hud_text_width(f, kPre, 2);
    const int wbtn = hud_text_width(f, kBtn, 2);
    const int lh = hud_line_height(f, 2);
    const int x2 = (out.w - (wpre + wbtn)) / 2;
    return {x2 + wpre - 6, kTop + lh + 12 - 4, wbtn + 12, lh + 8};
}

bool PlanningPlaque::up() const {
    return world_.planning() && !book_open_ && !week_end_.active;
}

void PlanningPlaque::layout(const FrameContext& fc) {
    widgets_.clear();
    widgets_.add(kBeginId, button_rect(fc.fb), [this] { on_begin_(); });
}

void PlanningPlaque::draw(FrameContext& fc) {
    if (!up()) return;
    if (widgets_.empty()) layout(fc);
    present::Framebuffer& out = fc.fb;
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    char l1[48];
    // 1-based display (the upcoming week; original 0x5EE370 titles
    // "Week %i [of %i]" with counter+1).
    std::snprintf(l1, sizeof(l1), "WEEK %u - PLANNING", world_.week() + 1);
    const int w1 = hud_text_width(f, l1, 2);
    const int wpre = hud_text_width(f, kPre, 2);
    const int wbtn = hud_text_width(f, kBtn, 2);
    const int lh = hud_line_height(f, 2);
    const int wall = std::max(w1, wpre + wbtn) + 24;
    const int x = (out.w - wall) / 2, y = kTop;
    const int hall = lh * 2 + 26;
    fill_rect_alpha(out, x, y, wall, hall, Rgba{34, 28, 16, 255}, 225);
    outline_rect(out, x, y, wall, hall, 2, kAccent);
    hud_text(out, f, (out.w - w1) / 2, y + 6, 2, kAccent, l1);
    const int x2 = (out.w - (wpre + wbtn)) / 2;
    hud_text(out, f, x2, y + lh + 12, 2, kWhite, kPre);
    const WidgetRect& r = widgets_.widgets().front().rect;
    fill_rect_alpha(out, r.x, r.y, r.w, r.h, Rgba{60, 50, 38, 255}, 230);
    outline_rect(out, r.x, r.y, r.w, r.h, 1, kAccent);
    hud_text(out, f, x2 + wpre, y + lh + 12, 2, Rgba{235, 225, 200, 255},
             kBtn);
}

// Only the begin-week hotspot is live: the plaque body neither shows the
// arrow nor swallows a press (the city click below it still lands).
int PlanningPlaque::hit(const FrameContext& fc, float x, float y) const {
    (void)fc;
    if (!up()) return -1;
    return widgets_.at(x, y) ? 8 : -1;
}

bool PlanningPlaque::click(FrameContext& fc, float x, float y) {
    (void)fc;
    if (!up()) return false;
    return widgets_.click(x, y);
}

// ---- tooltip chip -----------------------------------------------------------

void TooltipChip::draw(FrameContext& fc) {
    if (!state.active) return;
    present::Framebuffer& out = fc.fb;
    // Tooltip chip surface (0x754570): palette-253 fill, 213 rule,
    // colour-134 text — set in the ORIGINAL'S TOOLTIP FONT (spec §3.3;
    // TextFont was standing in before the bank was loaded).
    const auto& pal = assets_.pal;
    const Rgba bg = (*pal)[253], rule = (*pal)[213], tink = (*pal)[134];
    fill_rect_alpha(out, state.x, state.y, state.w, state.h, bg, 245);
    outline_rect(out, state.x, state.y, state.w, state.h, 1, rule);
    const SprFont* cf = assets_.tip_font
                            ? &*assets_.tip_font
                            : (assets_.ui_font ? &*assets_.ui_font : nullptr);
    hud_text(out, cf, state.x + 6, state.y + 4, 2, tink, state.label);
}

}  // namespace goc::game::ui
