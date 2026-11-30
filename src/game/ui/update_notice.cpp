#include "game/ui/update_notice.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "game/app.h"
#include "game/pixel_font.h"
#include "game/settings.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/update_check.h"

namespace goc::game::ui {

const char* const UpdateNotice::kQuestion =
    "Check GitHub for new versions of OpenGangsters? The game sends one "
    "request to github.com at most once a day and nothing else.";
const char* const UpdateNotice::kStageEnv = "GOC_UPDATE_CHECK_STAGE";

namespace {

// The quit dialog's furniture (game/ui/quit_dialog.cpp): Buttons.spr sizes
// and TextFont's line if the art is missing, the 0x4A5480 margins.
constexpr int kBtnW = 55, kBtnH0 = 32, kLineH = 15;
constexpr int kMargin = 4, kRoom = 32;

const SprFont* text_font(const AppAssets& a) { return a.ui_font ? &*a.ui_font : nullptr; }

int frame_w(const AppAssets& a, int fr, int fallback) {
    if (!a.msgbox_buttons || static_cast<std::size_t>(fr) >= a.msgbox_buttons->size())
        return fallback;
    return (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].w;
}
int frame_h(const AppAssets& a, int fr, int fallback) {
    if (!a.msgbox_buttons || static_cast<std::size_t>(fr) >= a.msgbox_buttons->size())
        return fallback;
    return (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].h;
}
bool over_face(const AppAssets& a, int fr, int rx, int ry) {
    if (!a.msgbox_buttons) return rx >= 0 && ry >= 0 && rx < kBtnW && ry < 30;
    if (static_cast<std::size_t>(fr) >= a.msgbox_buttons->size()) return false;
    const assets::Sprite& s = (*a.msgbox_buttons)[static_cast<std::size_t>(fr)];
    if (rx < 0 || ry < 0 || rx >= s.w || ry >= s.h) return false;
    return s.pixels[static_cast<std::size_t>(ry) * s.w + rx].a != 0;
}

std::string env(const char* name) {
#if defined(_MSC_VER)
    char v[128] = {};
    std::size_t len = 0;
    if (getenv_s(&len, v, sizeof(v), name) != 0 || len == 0) return {};
    return v;
#else
    const char* v = std::getenv(name);
    return v ? v : "";
#endif
}

// The staged checker: the canned reply GitHub would give for `tag`, through
// the same parse; run inline (deterministic frames for a QA script).
UpdateChecker::Deps staged_deps(const std::string& tag) {
    UpdateChecker::Deps d = UpdateChecker::system_deps(update_check::built_in_version());
    d.fetch = [tag] {
        UpdateChecker::Reply r;
        r.ok = true;
        r.status = 200;
        r.body = "{\"html_url\":\"" + std::string(update_check::kReleasePrefix) +
                 "tag/" + tag + "\",\"tag_name\":\"" + tag + "\"}";
        return r;
    };
    d.run_async = [](std::function<void()> fn) { fn(); };
    return d;
}

std::optional<UpdateChecker> make_checker(Settings& settings, const AppConfig& cfg,
                                          const std::string& stage) {
    if (!stage.empty()) {
        if (!update_check::parse_version(stage)) {
            std::printf("[update] %s='%s' ignored (want a tag like v1.2)\n",
                        UpdateNotice::kStageEnv, stage.c_str());
            return std::nullopt;
        }
        std::printf("[update] staged: canned latest release %s, no network\n",
                    stage.c_str());
        return UpdateChecker(settings, update_check::built_in_version(),
                             staged_deps(stage));
    }
    if (!update_check_allowed(cfg)) return std::nullopt;
    return UpdateChecker(settings, update_check::built_in_version(),
                         UpdateChecker::system_deps(update_check::built_in_version()));
}

// The version tag menu_screen.cpp draws at (10,10) and the note's line under
// it, as window rects (the menu's canvas space and text scale).
struct Line {
    int x = 0, y = 0, w = 0, h = 0;
    bool hit(float px, float py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};
std::string version_text() {
    return std::string("OPENGANGSTERS V") + update_check::built_in_version();
}
// Two short lines, so the note stays left of the title art at every size.
std::vector<std::string> note_lines(const UpdateChecker::Notice& n) {
    return {"OpenGangsters " + n.version + " is available -",
            "click for the release page"};
}
Line text_line(const AppAssets& a, int fbw, int fbh, int row, const std::string& t) {
    const PageSpace ps = canvas_space(fbw, fbh);
    const SprFont* f = text_font(a);
    Line l;
    const int lh = f ? f->line_height(ps.s) : ps.W(kLineH);
    l.x = ps.X(10);
    l.y = ps.Y(10) + row * (lh + ps.W(3));
    l.w = f ? f->text_width(t, ps.s) : ps.W(7 * static_cast<int>(t.size()));
    l.h = lh;
    return l;
}

}  // namespace

UpdateNotice::UpdateNotice(Settings& settings, const AppAssets& assets,
                           const AppConfig& cfg)
    : assets_(assets),
      checker_(make_checker(settings, cfg, env(kStageEnv))),
      staged_(!env(kStageEnv).empty()) {
    if (checker_) checker_->maybe_start();
}

UpdateNotice::UpdateNotice(const AppAssets& assets,
                           std::optional<UpdateChecker> checker, bool staged)
    : assets_(assets), checker_(std::move(checker)), staged_(staged) {
    if (checker_) checker_->maybe_start();
}

void UpdateNotice::place(int sw, int sh) {
    const int w_no = frame_w(assets_, kFaceNo, kBtnW);
    const int h0 = frame_h(assets_, 0, kBtnH0);
    const SprFont* f = text_font(assets_);
    const int lh = f ? f->line_height(1) : kLineH;
    const int lines = static_cast<int>(
        wrap_text(f, kQuestion, kClientW - 2 * kMargin).size());
    // The quit dialog's measure (0x4A5830) with a wider client: 32 of room
    // over the button row, the text grown a line at a time, the buttons at
    // the bottom corners; centred on the client (0x4A6010), x down to 4.
    Geometry g;
    g.cw = kClientW;
    const int base = kRoom + h0;
    const int text = kMargin + lines * lh;
    g.ch = base + (lh > 0 ? (text + lh - 1) / lh : 0) * lh;
    g.btn_y = g.ch - kMargin - h0;
    g.yes_x = kMargin;
    g.no_x = g.cw - kMargin - w_no;
    g.x = ((sw - g.cw) >> 1) & ~3;
    g.y = (sh - g.ch) >> 1;
    geo_ = g;
}

void UpdateNotice::open_prompt(int sw, int sh) {
    prompt_ = true;
    asked_ = true;
    held_ = 0;
    pressed_ = false;
    place(sw, sh);
    std::printf("[update] asking (client %dx%d at %d,%d design px)\n", geo_.cw,
                geo_.ch, geo_.x, geo_.y);
}

void UpdateNotice::answer(bool yes) {
    prompt_ = false;
    held_ = 0;
    pressed_ = false;
    if (checker_) checker_->set_consent(yes);
}

int UpdateNotice::code_at(int S, float x, float y) const {
    if (!prompt_) return 0;
    const int code = wnd_hit(S, geo_.x * S, geo_.y * S, geo_.cw, geo_.ch, 0, 0, x, y);
    if (code != 9) return code;
    const int rx = (static_cast<int>(std::floor(x)) - geo_.x * S) / S - kMargin;
    const int ry = (static_cast<int>(std::floor(y)) - geo_.y * S) / S - 21;
    if (over_face(assets_, kFaceYes, rx - geo_.yes_x, ry - geo_.btn_y)) return kYesId;
    if (over_face(assets_, kFaceNo, rx - geo_.no_x, ry - geo_.btn_y)) return kNoId;
    return 9;
}

void UpdateNotice::update(FrameContext& fc, platform::InputFrame& in, bool on_main) {
    if (!checker_) return;
    checker_->poll();
    const int S = std::max(1, fc.wnd_scale);
    const int sw = fc.fb.w / S, sh = fc.fb.h / S;
    if (!prompt_ && on_main && !asked_ &&
        checker_->consent() == UpdateConsent::Unasked)
        open_prompt(sw, sh);
    if (prompt_) {
        if (sw != 0 && (geo_.x != (((sw - geo_.cw) >> 1) & ~3) ||
                        geo_.y != ((sh - geo_.ch) >> 1)))
            place(sw, sh);   // the window was resized under it: centred again
        if (in.escape) {
            answer(false);
        } else {
            if (in.clicked) {
                const int code = code_at(S, in.click_x, in.click_y);
                if (code == 400) {
                    answer(false);
                } else {
                    if (code != 0) pressed_ = true;
                    held_ = (code == kYesId || code == kNoId) ? code : 0;
                }
            }
            if (prompt_ && pressed_ && !in.lmb_down) {
                pressed_ = false;
                const int was = held_;
                held_ = 0;
                const int code = code_at(S, in.mouse_x, in.mouse_y);
                if (code == was && code == kYesId) answer(true);
                else if (code == was && code == kNoId) answer(false);
            }
        }
        // The question owns the frame: the menu below gets nothing.
        in.clicked = false;
        in.escape = false;
        in.enter = false;
        in.backspace = false;
        in.lmb_down = false;
        in.text.clear();
        in.keys.clear();
        in.pad.clear();
        in.mouse_x = -100000.0f;
        in.mouse_y = -100000.0f;
        return;
    }
    if (!on_main || !in.clicked) return;
    // The note opens the release page; the version tag asks again.
    if (const auto n = checker_->notice()) {
        const std::vector<std::string> lines = note_lines(*n);
        if (text_line(assets_, fc.fb.w, fc.fb.h, 1, lines[0]).hit(in.click_x, in.click_y) ||
            text_line(assets_, fc.fb.w, fc.fb.h, 2, lines[1]).hit(in.click_x, in.click_y)) {
            in.clicked = false;
            if (staged_) {
                std::printf("[update] staged: would open %s\n", n->url.c_str());
            } else {
                const bool ok = platform::open_url(n->url);
                std::printf("[update] open %s%s\n", n->url.c_str(),
                            ok ? "" : " (no browser answered)");
            }
            return;
        }
    }
    if (text_line(assets_, fc.fb.w, fc.fb.h, 0, version_text())
            .hit(in.click_x, in.click_y)) {
        in.clicked = false;
        open_prompt(sw, sh);
    }
}

void UpdateNotice::draw(FrameContext& fc, bool on_main) {
    if (!checker_) return;
    present::Framebuffer& out = fc.fb;
    if (on_main && assets_.ui_font) {
        if (const auto n = checker_->notice()) {
            const float ts = canvas_space(out.w, out.h).s;
            const int sh = std::max(1, static_cast<int>(ts));
            int row = 1;
            for (const std::string& t : note_lines(*n)) {
                const Line l = text_line(assets_, out.w, out.h, row++, t);
                assets_.ui_font->draw(out, l.x + sh, l.y + sh, t, assets::Rgba{0, 0, 0, 255}, ts);
                assets_.ui_font->draw(out, l.x, l.y, t, kGold, ts);
            }
        }
    }
    if (!prompt_) return;
    const int S = std::max(1, fc.wnd_scale);
    const int x = geo_.x * S, y = geo_.y * S;
    const int cx = x + kMargin * S, cy = y + 21 * S;
    const assets::Rgba fill =
        assets_.pal ? (*assets_.pal)[kFill] : assets::Rgba{212, 196, 160, 255};
    const assets::Rgba ink =
        assets_.pal ? (*assets_.pal)[kInk] : assets::Rgba{40, 28, 12, 255};
    fill_rect(out, cx, cy, geo_.cw * S, geo_.ch * S, fill);
    draw_chrome_frame(out, assets_, S, x, y, geo_.cw, geo_.ch);
    if (const SprFont* f = text_font(assets_)) {
        const int lh = f->line_height(S);
        int ty = cy + kMargin * S;
        for (const std::string& line : wrap_text(f, kQuestion, geo_.cw - 2 * kMargin)) {
            f->draw(out, cx + kMargin * S, ty, line, ink, S);
            ty += lh;
        }
    }
    if (assets_.msgbox_buttons) {
        const auto put = [&](int fr, int bx) {
            if (static_cast<std::size_t>(fr) >= assets_.msgbox_buttons->size()) return;
            const assets::Sprite& s = (*assets_.msgbox_buttons)[static_cast<std::size_t>(fr)];
            if (s.w > 0)
                draw_sprite_scaled(out, s, cx + bx * S, cy + geo_.btn_y * S, s.w * S,
                                   s.h * S);
        };
        put(kFaceYes + (held_ == kYesId ? 1 : 0), geo_.yes_x);
        put(kFaceNo + (held_ == kNoId ? 1 : 0), geo_.no_x);
    }
}

}  // namespace goc::game::ui
