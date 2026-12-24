// The Saved Matches page, and the box that asks a joining player for the password.
// MenuScreen members like the other multiplayer pages (menu_mp_pages.cpp).
#include <algorithm>
#include <chrono>
#include <ctime>
#include <string>

#include "game/app_assets.h"
#include "game/mp/mp_front.h"
#include "game/page_transitions.h"
#include "game/ui/hud_style.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "platform/sdl/sdl_platform.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using namespace menu_id;
using goc::assets::Rgba;

namespace {

constexpr int kRows = 16, kRowY = 92, kRowPitch = 17;
constexpr int kPlayersX = 38, kCityX = 318, kWeekX = 436, kWhenX = 496;

std::string when_text(std::int64_t seconds) {
    const std::time_t t = static_cast<std::time_t>(seconds);
    std::tm tm{};
#if defined(_WIN32)
    if (localtime_s(&tm, &t) != 0) return {};
#else
    if (!localtime_r(&t, &tm)) return {};
#endif
    char s[32];
    return std::strftime(s, sizeof s, "%d.%m. %H:%M", &tm) ? s : std::string{};
}
std::string players_text(const mp::MatchSave& s) {
    std::string t;
    for (std::size_t g = 0; g < s.names.size(); ++g)
        if (s.setup.seats[g].human && ((s.playing >> g) & 1)) t += (t.empty() ? "" : ", ") + s.names[g];
    return t;
}

}  // namespace

void MenuScreen::layout_saves() {
    mp_add(kIdPageCancel, 448, 440, 128, 24, "Back", true);
    if (!mp_) return;
    const auto fit = [&](std::string t, int width) {
        if (!app_.assets.ui_font) return t;
        const SprFont& font = *app_.assets.ui_font;
        if (font.text_width(t, 1) <= width) return t;
        while (!t.empty() && font.text_width(t + "...", 1) > width) t.pop_back();
        return t + "...";
    };
    const int n = static_cast<int>(mp_saved_.size());
    state.sel = std::clamp(state.sel, -1, n - 1);
    state.scroll = std::clamp(state.scroll, 0, std::max(0, n - kRows));
    for (int row = 0; row < kRows && state.scroll + row < n; ++row) {
        const int i = state.scroll + row;
        const mp::MatchSave& s = mp_saved_[static_cast<std::size_t>(i)].head;
        MenuWidget& wd = mp_add(kIdListBase + i, 32, kRowY + kRowPitch * row, 558, 16, players_text(s), true);
        wd.text_row = true;
        wd.cells = {{kPlayersX, fit(players_text(s), kCityX - kPlayersX - 8)},
                    {kCityX, fit(s.setup.rules.city_name, kWeekX - kCityX - 8)},
                    {kWeekX, std::to_string(s.at.week + 1)},
                    {kWhenX, when_text(s.saved_at)}};
    }
    if (n > kRows) {
        mp_add(kIdScrollUp, 594, kRowY, 14, 14, {}, state.scroll > 0).scroll_part = -1;
        mp_add(kIdScrollDown, 594, kRowY + kRowPitch * kRows - 15, 14, 14, {}, state.scroll < n - kRows).scroll_part = 1;
    }
    mp_add(kIdPagePrimary, 64, 440, 128, 24, "Open Again", state.sel >= 0 && mp_->phase() == mp::MpGame::Phase::idle);
}

bool MenuScreen::activate_saves(const MenuWidget& w) {
    if (w.id == kIdPageCancel) {
        to_page(MenuPage::Multiplayer);
    } else if (w.id == kIdPagePrimary) {
        std::string why;
        if (state.sel < 0 || state.sel >= static_cast<int>(mp_saved_.size())) return true;
        if (mp_->host_saved(mp_saved_[static_cast<std::size_t>(state.sel)], why)) {
            to_page(MenuPage::Lobby);
        } else {
            mp_say(why, 6.0);
            cues_.play(UiCue::Invalid);
        }
    } else if (w.scroll_part != 0) {
        state.scroll += w.scroll_part;
    } else if (w.id >= kIdListBase) {
        state.sel = w.id - kIdListBase;
    }
    return true;
}

void MenuScreen::draw_saves(present::Framebuffer& fb) {
    if (!app_.assets.ui_font || !mp_) return;
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const auto text = [&](int x, int y, const std::string& t, Rgba c) { font.draw(fb, ps.X(x), ps.Y(y), t, c, ps.s); };
    const auto centred = [&](int x, int y, const std::string& t, Rgba c) {
        font.draw_centred(fb, ps.X(x), ps.Y(y), t, c, ps.s);
    };
    fill_rect_alpha(fb, ps.X(26), ps.Y(66), ps.W(588), ps.W(304), Rgba{10, 12, 10, 255}, 205);
    outline_rect(fb, ps.X(26), ps.Y(66), ps.W(588), ps.W(304), std::max(1, ps.W(1)), Rgba{74, 76, 70, 255});
    centred(320, 16, "Saved Matches", kWhite);
    centred(320, 40, "Every player's game saves the match each week, so any of them can open it again.", kWhite);
    text(kPlayersX, 72, "Players", kGrey);
    text(kCityX, 72, "City", kGrey);
    text(kWeekX, 72, "Week", kGrey);
    text(kWhenX, 72, "Saved", kGrey);
    if (mp_saved_.empty()) centred(320, 200, "No match has been saved on this PC.", kGrey);
    centred(320, 382, "The match goes on from the planning of that week. The other players join you as usual", kWhite);
    centred(320, 396, "and get their own gangs back. Whoever is missing when you start gives up.", kWhite);
}

// ---- the password box -------------------------------------------------------------------------------------

void MenuScreen::layout_password_box() {
    MenuWidget& wd = mp_add(kIdEditMpAsk, 246, 226, 148, 16, {}, true);
    wd.edit = true;
    wd.edit_text = &state.mp_ask;
    wd.selected = state.focus_id == kIdEditMpAsk;
    mp_add(kIdPagePrimary, 214, 256, 96, 24, "Join", !state.mp_ask.empty());
    mp_add(kIdPageCancel, 330, 256, 96, 24, "Cancel", true);
}

void MenuScreen::draw_password_box(present::Framebuffer& fb) {
    if (!app_.assets.ui_font) return;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    fill_rect_alpha(fb, 0, 0, fb.w, fb.h, Rgba{0, 0, 0, 255}, 120);
    fill_rect(fb, ps.X(196), ps.Y(186), ps.W(248), ps.W(106), Rgba{10, 12, 10, 255});
    outline_rect(fb, ps.X(196), ps.Y(186), ps.W(248), ps.W(106), std::max(1, ps.W(1)), Rgba{74, 76, 70, 255});
    app_.assets.ui_font->draw_centred(fb, ps.X(320), ps.Y(200), mp_ask_text_, kWhite, ps.s);
}

void MenuScreen::close_password_box() {
    mp_asking_ = false;
    for (char& c : state.mp_ask) c = 0;
    state.mp_ask.clear();
}

}  // namespace goc::game::ui
