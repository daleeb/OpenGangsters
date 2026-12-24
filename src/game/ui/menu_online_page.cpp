// The Internet Games page: the lobby's list with search and filters, and Join by Code.
// MenuScreen members like the other multiplayer pages (menu_mp_pages.cpp); the list is mp::OnlineList.
#include <algorithm>
#include <string>

#include "game/app_assets.h"
#include "game/mp/mp_front.h"
#include "game/page_transitions.h"
#include "game/ui/hud_style.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "game/update_check.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using namespace menu_id;
using goc::assets::Rgba;
using List = mp::OnlineList;

namespace {

constexpr int kRows = 10, kRowY = 116, kRowPitch = 17;
constexpr int kNameX = 38, kCityX = 206, kPlayersX = 344, kTimeX = 402, kLockX = 476, kStateX = 498;

std::string time_text(int seconds) {
    if (seconds == 0) return "No limit";
    return seconds % 60 == 0 ? std::to_string(seconds / 60) + " min" : std::to_string(seconds) + " s";
}
const char* state_text(const mp::OnlineGame& g) {
    if (g.build != update_check::built_in_version()) return "Other version";
    return g.joinable ? "Open" : "Full";
}
std::string count_text(std::size_t n) { return std::to_string(n) + (n == 1 ? " game" : " games"); }

}  // namespace

const mp::OnlineGame* MenuScreen::online_picked() const {
    for (const mp::OnlineGame& g : mp_->online().games())
        if (g.id == online_picked_) return &g;
    return nullptr;
}

void MenuScreen::layout_online() {
    MenuState& ms = state;
    if (mp_asking_) return layout_password_box();
    const bool idle = !mp_ || mp_->phase() == mp::MpGame::Phase::idle;
    mp_add(kIdPageCancel, 448, 440, 128, 24, idle ? "Back" : "Cancel", true);
    if (!mp_) return;
    const auto& games = mp_->online().games();
    const auto edit = [&](int id, int x, int y, int w, const std::string* text) {
        MenuWidget& wd = mp_add(id, x, y, w, 16, {}, true);
        wd.edit = true;
        wd.edit_text = text;
        wd.selected = ms.focus_id == id;
    };
    edit(kIdEditSearch, 80, 66, 150, &ms.mp_filter.search);
    mp_add(kIdMpOnlyOpen, 248, 66, 112, 18, ms.mp_filter.only_joinable ? "Games: Open" : "Games: All", true);
    mp_add(kIdMpOnlyMine, 368, 66, 112, 18, ms.mp_filter.only_mine ? "Version: Mine" : "Version: Any", true);
    mp_add(kIdMpNoPassword, 488, 66, 112, 18, ms.mp_filter.no_password ? "Password: None" : "Password: Any", true);

    online_view_ = mp::filter_games(games, ms.mp_filter, update_check::built_in_version());
    const int n = static_cast<int>(online_view_.size());
    ms.sel = -1;
    for (int i = 0; i < n; ++i)
        if (games[online_view_[static_cast<std::size_t>(i)]].id == online_picked_) ms.sel = i;
    ms.scroll = std::clamp(ms.scroll, 0, std::max(0, n - kRows));
    const auto fit = [&](std::string t, int width) {
        if (!app_.assets.ui_font) return t;
        const SprFont& font = *app_.assets.ui_font;
        if (font.text_width(t, 1) <= width) return t;
        while (!t.empty() && font.text_width(t + "...", 1) > width) t.pop_back();
        return t + "...";
    };
    for (int row = 0; row < kRows && ms.scroll + row < n; ++row) {
        const int i = ms.scroll + row;
        const mp::OnlineGame& g = games[online_view_[static_cast<std::size_t>(i)]];
        MenuWidget& wd = mp_add(kIdListBase + i, 32, kRowY + kRowPitch * row, 558, 16, g.name, true);
        wd.text_row = true;
        wd.cells = {{kNameX, fit(g.name, kCityX - kNameX - 8)},
                    {kCityX, fit(g.map, kPlayersX - kCityX - 8)},
                    {kPlayersX, std::to_string(g.players) + " of " + std::to_string(g.seats)},
                    {kTimeX, time_text(g.planning_seconds)},
                    {kStateX, state_text(g)}};
        if (g.locked) wd.cells.emplace_back(kLockX, "");
    }
    if (n > kRows) {
        mp_add(kIdScrollUp, 594, kRowY, 14, 14, {}, ms.scroll > 0).scroll_part = -1;
        mp_add(kIdScrollDown, 594, kRowY + kRowPitch * kRows - 15, 14, 14, {}, ms.scroll < n - kRows).scroll_part = 1;
    }

    edit(kIdEditCode, 128, 362, 110, &ms.mp_code);
    mp_add(kIdMpFindCode, 252, 358, 128, 24, "Join by Code",
           idle && !ms.mp_code.empty() && mp_->online().code_state() != List::CodeState::asking);
    const mp::OnlineGame* g = online_picked();
    mp_add(kIdPagePrimary, 64, 440, 128, 24, "Join Game",
           idle && g && g->joinable && g->build == update_check::built_in_version());
    mp_add(kIdMpRefresh, 256, 440, 128, 24, "Refresh", true);
}

bool MenuScreen::activate_online(const MenuWidget& w) {
    MenuState& m = state;
    List& list = mp_->online();
    // Ignore a late code lookup if the player leaves or joins from the list instead.
    if (online_code_asked_ && (w.id == kIdPageCancel || w.id == kIdPagePrimary)) list.forget_code();
    if (w.id == kIdPageCancel) {
        // A join under way is what Cancel cancels first.
        if (mp_->phase() == mp::MpGame::Phase::idle) return to_page(MenuPage::Multiplayer), true;
        mp_->leave();
        m.status_t = 0.0;
    } else if (w.id == kIdMpRefresh) {
        list.refresh();
    } else if (w.id == kIdMpFindCode) {
        list.find_code(m.mp_code);
        online_code_asked_ = true;
    } else if (w.id == kIdPagePrimary) {
        if (const mp::OnlineGame* g = online_picked()) mp_join("@" + g->id);
    } else if (w.id == kIdMpOnlyOpen) {
        m.mp_filter.only_joinable = !m.mp_filter.only_joinable;
    } else if (w.id == kIdMpOnlyMine) {
        m.mp_filter.only_mine = !m.mp_filter.only_mine;
    } else if (w.id == kIdMpNoPassword) {
        m.mp_filter.no_password = !m.mp_filter.no_password;
    } else if (w.scroll_part != 0) {
        m.scroll += w.scroll_part;       // kept in range by the layout
    } else if (w.id >= kIdListBase) {
        const auto i = static_cast<std::size_t>(w.id - kIdListBase);
        if (i < online_view_.size() && online_view_[i] < list.games().size())
            online_picked_ = list.games()[online_view_[i]].id;
    }
    return true;
}

void MenuScreen::draw_online(present::Framebuffer& fb) {
    if (!app_.assets.ui_font || !mp_) return;
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const auto text = [&](int x, int y, const std::string& t, Rgba c = kWhite) {
        font.draw(fb, ps.X(x), ps.Y(y), t, c, ps.s);
    };
    const auto centred = [&](int x, int y, const std::string& t, Rgba c = kWhite) {
        font.draw_centred(fb, ps.X(x), ps.Y(y), t, c, ps.s);
    };
    const auto panel = [&](int x, int y, int w, int h) {
        fill_rect_alpha(fb, ps.X(x), ps.Y(y), ps.W(w), ps.W(h), Rgba{10, 12, 10, 255}, 205);
        outline_rect(fb, ps.X(x), ps.Y(y), ps.W(w), ps.W(h), std::max(1, ps.W(1)), Rgba{74, 76, 70, 255});
    };
    const List& list = mp_->online();
    const std::size_t n = list.games().size();
    centred(320, 16, "Internet Games");
    std::string line;
    switch (list.state()) {
        case List::State::off:
        case List::State::loading: line = "Getting the list of games..."; break;
        case List::State::live: line = count_text(n) + ". The list is live."; break;
        case List::State::polling:
            line = count_text(n) + ". No live updates: checked every " + std::to_string(List::kPollMs / 1000) +
                   " seconds, or press Refresh.";
            break;
        case List::State::offline:
            line = n == 0 ? "The list of games cannot be reached. Trying again..."
                          : "The connection is lost. This list may be out of date. Trying again...";
            break;
    }
    panel(24, 36, 592, 256);
    centred(320, 42, line, list.state() == List::State::offline ? kGold : kGrey);
    text(36, 66, "Search", kGrey);
    text(kNameX, 98, "Game", kGrey);
    text(kCityX, 98, "City", kGrey);
    text(kPlayersX, 98, "Players", kGrey);
    text(kTimeX, 98, "Planning", kGrey);
    if (online_view_.empty() && (list.state() == List::State::live || list.state() == List::State::polling))
        centred(320, 190, n == 0 ? "No internet games are open right now." : "No game matches the search and filters.", kGrey);

    panel(24, 298, 592, 108);
    const auto describe = [&](const mp::OnlineGame& g, int y) {
        centred(320, y, g.name);
        centred(320, y + 16, g.map + ", " + std::to_string(g.players) + " of " + std::to_string(g.seats) +
                                 " players. Planning time: " + time_text(g.planning_seconds) + "." +
                                 (g.locked ? " Password needed." : ""), kGrey);
    };
    if (const mp::OnlineGame* g = online_picked()) {
        describe(*g, 304);
        if (g->build != update_check::built_in_version())
            centred(320, 336, "It needs version " + g->build + " of the game. You have " +
                                  update_check::built_in_version() + ".", kGold);
        else if (!g->joinable) centred(320, 336, "This game is full.", kGold);
    } else if (!online_picked_.empty() && list.state() == List::State::live) {
        centred(320, 304, "The game you chose has started or closed.", kGrey);
    } else {
        centred(320, 304, "Choose a game from the list, or enter an invite code.", kGrey);
    }
    for (const MenuWidget& w : items_)
        if (w.edit) outline_rect(fb, w.rect.x - 1, w.rect.y - 1, w.rect.w + 2, w.rect.h + 2, 1, Rgba{150, 150, 140, 255});
    text(36, 362, "Invite Code", kGrey);
    const auto answer = [&](const std::string& t, Rgba c) { text(392, 362, t, c); };
    switch (list.code_state()) {
        case List::CodeState::none: break;
        case List::CodeState::asking: answer("Looking for the game...", kGrey); break;
        case List::CodeState::open: answer("Game found.", kWhite); break;
        case List::CodeState::full: answer("This game is full.", kGold); break;
        case List::CodeState::started: answer("This game has started.", kGold); break;
        case List::CodeState::expired: answer("This code has expired. Ask for a new one.", kGold); break;
        case List::CodeState::unknown: answer("No game has this code.", kGold); break;
        case List::CodeState::failed: answer("No answer. Try again.", kGold); break;
    }
    if (list.code_state() == List::CodeState::open) {
        const mp::OnlineGame& g = list.code_game();
        centred(320, 386, g.name + ", " + g.map + ", " + std::to_string(g.players) + " of " +
                              std::to_string(g.seats) + " players." +
                              (g.build != update_check::built_in_version() ? " It needs version " + g.build + "." : ""), kGrey);
    }
}

}  // namespace goc::game::ui
