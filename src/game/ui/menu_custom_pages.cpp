// The New Custom Game page, and the list of what "Fix original bugs" corrects.
// Neither is in the original. MenuScreen members like the multiplayer pages (menu_mp_pages.cpp); what the
// page holds and what its controls do is ui::CustomSetup.
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "core/map/city_gen.h"
#include "game/app_assets.h"
#include "game/easter_eggs.h"
#include "game/menu_catalog.h"
#include "game/mp/mp_front.h"
#include "game/mods.h"
#include "game/page_transitions.h"
#include "game/settings.h"
#include "game/spr_font.h"
#include "game/ui/bug_fixes.h"
#include "game/ui/hud_style.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/tip_surface.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using namespace menu_id;
using goc::assets::Rgba;

namespace {

// New Custom Game.
constexpr int kTabX = 12, kTabY = 42, kTabW = 128, kTabStep = 25;
constexpr int kPanelX = 148, kPanelY = 40, kPanelW = 480, kPanelH = 388;
constexpr int kRowY = 48, kRowPitch = 26, kRows = MenuScreen::kSetupRows;
constexpr int kLabelX = 158, kPrevX = 318, kTrackX = 342, kTrackW = 150, kNextX = 496, kValueX = 522;
constexpr int kCityNextX = 602;   // a map's name is longer than any setting's
constexpr int kHelpY = 392;
constexpr int kPresetY = 354;
constexpr int kModButtonsY = kRowY + kRowPitch * (kRows - 2) + 6;   // under the shorter list of the Mod Files tab
// What It Fixes.
constexpr int kListX = 36, kListY = 48, kListW = 540, kListPitch = 14, kListRows = 27;

constexpr Rgba kFixedInk{120, 220, 120, 255};
constexpr Rgba kPanelInk{10, 12, 10, 255}, kPanelRim{74, 76, 70, 255};
constexpr const char* kSettingsKey = "CUSTOM_GAME";
// The hoods who start in the gang, beside its leader on the tab You.
constexpr int kCrewX = 424, kCrewStep = 68;

void panel(present::Framebuffer& fb, const PageSpace& ps, int x, int y, int w, int h) {
    fill_rect_alpha(fb, ps.X(x), ps.Y(y), ps.W(w), ps.W(h), kPanelInk, 205);
    outline_rect(fb, ps.X(x), ps.Y(y), ps.W(w), ps.W(h), std::max(1, ps.W(1)), kPanelRim);
}

}  // namespace

// ---- New Custom Game -------------------------------------------------------------------------------------

// The tab Easter Eggs has the buttons of its five pages above the rows.
int MenuScreen::setup_rows_top() const { return setup_tab_ == CustomSetup::kEggs ? kRowY + 42 : kRowY; }

int MenuScreen::setup_visible() const { return setup_tab_ == CustomSetup::kMods ? kRows - 2 : kRows; }

void MenuScreen::read_mods() {
    const std::string was = setup_.mod;
    setup_.load_mods();
    if (setup_.mod != was) setup_note_ = "The mod " + was + " is gone. This game would use the original's tables.";
}

void MenuScreen::open_setup() {
    preset_naming_ = preset_asked_ = false;
    setup_note_.clear();
    setup_.folder = preset_folder;
    setup_.mod_folder = mod_folder;
    if (setup_.maps.empty() && setup_.shops.empty()) first_setup();   // else it is as the player left it
    setup_.load_presets();
    egg_reset_asked_ = false;
    read_eggs();
    read_mods();
}

void MenuScreen::first_setup() {
    for (const std::string& stem : catalog_.scen_entries) {
        const data::ScenarioEntry* map = catalog_.manifest ? catalog_.manifest->by_stem(stem) : nullptr;
        setup_.maps.emplace_back(stem, map ? map->display : stem);
    }
    if (app_.assets.econ) {
        const std::vector<data::EconomicsRow>& kinds = app_.assets.econ->rows();
        for (std::size_t k = 0; k < kinds.size(); ++k)
            if (kinds[k].group <= 1 && !core::city_plan_sets_number(static_cast<int>(k)) &&
                std::ranges::find(setup_.shops, kinds[k].name) == setup_.shops.end())
                setup_.shops.push_back(kinds[k].name);
    }
    std::ranges::sort(setup_.shops);
    const std::string memo = app_.settings.get_str(kSettingsKey, {});
    setup_.recall(memo);
    // The first time the bug fixes are as Game Options has them.
    if (memo.empty()) setup_.rules.set(core::Rule::FixOriginalBugs, state.opt_fix_bugs ? 1 : 0);
}

void MenuScreen::open_lobby_setup() {
    open_setup();
    setup_own_ = setup_;
    const mp::MatchRules& r = mp_->game()->lobby().rules;
    setup_.match = true;
    if (setup_tab_ == CustomSetup::kEggs) setup_tab_ = 0;
    setup_.city = r.new_city() ? std::string() : r.city;
    setup_.rules = state.mp_custom ? state.mp_custom->rules : mp_own_choices();
    setup_.mod = state.mp_custom_mod;
    setup_note_.clear();
    read_mods();
    setup_touched_ = 0;
    to_page(MenuPage::CustomGame);
}

void MenuScreen::close_lobby_setup() {
    transitions_.begin(10, [this] {
        if (setup_own_) setup_ = std::move(*setup_own_);
        setup_own_.reset();
        setup_.load_presets();   // one may have been saved or deleted there
        setup_.load_mods();
        to_page_now(mp_->phase() == mp::MpGame::Phase::idle ? MenuPage::Multiplayer : MenuPage::Lobby);
    });
}

void MenuScreen::layout_custom() {
    MenuState& ms = state;
    const bool eggs = setup_tab_ == CustomSetup::kEggs;
    setup_rows_ = eggs && egg_page_ != EggPage::Files ? std::vector<SetupRow>{} : setup_.rows(setup_tab_);
    const int n = static_cast<int>(setup_rows_.size()), visible = setup_visible();
    ms.scroll = std::clamp(ms.scroll, 0, std::max(0, n - visible));
    for (int t = 0; t < CustomSetup::kTabs; ++t) {
        if (setup_.match && t == CustomSetup::kEggs) continue;
        const bool players = setup_.match && t == static_cast<int>(core::RulePage::You);
        std::string label = players ? "The Players" : CustomSetup::tab_name(t);
        if (const int c = setup_.changes(t)) label += " (" + std::to_string(c) + ")";
        mp_add(kIdSetupTab0 + t, kTabX, kTabY + kTabStep * t, kTabW, 23, label, true).selected = t == setup_tab_;
    }
    for (int row = 0; row < visible && ms.scroll + row < n; ++row) {
        const SetupRow& r = setup_rows_[static_cast<std::size_t>(ms.scroll + row)];
        const int y = setup_rows_top() + kRowPitch * row + 4;
        if (r.kind == SetupRow::Kind::Mod) {
            mp_add(kIdSetupNext0 + row, kPrevX, y, 64, 18, r.at != 0 ? "In Use" : "Use", r.live && r.at == 0).selected = r.at != 0;
            continue;
        }
        if (r.kind == SetupRow::Kind::Number) {
            if (!r.live) continue;
            MenuWidget& wd = mp_add(kIdEditCityNumber, kTrackX, y, 80, 16, {}, true);
            wd.edit = true;
            wd.edit_text = &setup_.number;
            wd.selected = ms.focus_id == kIdEditCityNumber;
            continue;
        }
        mp_add(kIdSetupPrev0 + row, kPrevX, y, 20, 16, "<", r.live && (r.named || r.at > 0));
        const bool city = r.kind == SetupRow::Kind::City;
        mp_add(kIdSetupNext0 + row, city ? kCityNextX : kNextX, y, 20, 16, ">", r.live && (r.named || r.at < r.steps));
        if (!r.named) {
            MenuWidget& wd = mp_add(kIdSetupSlide0 + row, kTrackX, y, kTrackW, 16, {}, r.live);
            wd.slider = true;
            wd.s_max = std::max(1, r.steps);
            wd.s_pos = std::clamp(r.at, 0, r.steps);
        }
        if (r.kind == SetupRow::Kind::Rule && r.rule == core::Rule::FixOriginalBugs)
            mp_add(kIdBugFixes, kValueX, y - 1, 100, 18, bug_fixes_button_label(), true);
    }
    if (n > visible) add_scroll_bar(608, kRowY + 4, 14, kRowPitch * visible - 10, n - visible, visible);
    if (setup_tab_ == CustomSetup::kMods) {
        mp_add(kIdModNew, kLabelX, kModButtonsY, 110, 22, "New Mod", true);
        mp_add(kIdModFolder, kLabelX + 122, kModButtonsY, 110, 22, "Open Folder", static_cast<bool>(hooks.open_folder));
    }
    if (setup_tab_ == static_cast<int>(core::RulePage::You) && !setup_.match) {
        const int y = kRowY + kRowPitch * n + 16;
        mp_add(setup_.leader == 0 ? kIdChangeDetails : kIdOwnLeader, 240, y + 40, 128, 24,
               setup_.leader == 0 ? "Change Details" : "Your Own Leader", true);
    }
    if (eggs) layout_eggs();
    if (preset_naming_) {
        MenuWidget& wd = mp_add(kIdEditPresetName, kTabX, kPresetY + 16, kTabW, 18, {}, true);
        wd.edit = true;
        wd.edit_text = &preset_name_;
        wd.selected = ms.focus_id == kIdEditPresetName;
        mp_add(kIdPresetSave, kTabX, kPresetY + 46, 62, 20, "Save", preset_name_.find_first_not_of(' ') != std::string::npos);
        mp_add(kIdPresetDelete, kTabX + 66, kPresetY + 46, 62, 20, "Cancel", true);
    } else {
        mp_add(kIdSetupPresetPrev, kTabX, kPresetY + 16, 20, 18, "<", true);
        mp_add(kIdSetupPresetNext, kTabX + kTabW - 20, kPresetY + 16, 20, 18, ">", true);
        mp_add(kIdPresetSave, kTabX, kPresetY + 46, 62, 20, "Save As", setup_.preset() < 0);
        mp_add(kIdPresetDelete, kTabX + 66, kPresetY + 46, 62, 20, preset_asked_ ? "Sure?" : "Delete",
               setup_.preset_is_own());
    }
    mp_add(kIdPagePrimary, 64, 440, 128, 24, setup_.match ? "Use These Settings" : "Start Game", true);
    mp_add(kIdRestoreDefaults, 256, 440, 128, 24, "Reset This Page", setup_.changes(setup_tab_) != 0);
    mp_add(kIdPageCancel, 448, 440, 128, 24, "Back", true);
}

void MenuScreen::turn_setup_row(int row, int at) {
    const std::size_t i = static_cast<std::size_t>(state.scroll + row);
    if (i >= setup_rows_.size()) return;
    setup_.turn(setup_rows_[i], at);
    setup_touched_ = static_cast<int>(i);
}

void MenuScreen::save_preset() {
    const std::size_t from = preset_name_.find_first_not_of(' '), to = preset_name_.find_last_not_of(' ');
    if (from == std::string::npos) return;
    const std::string name = preset_name_.substr(from, to - from + 1);
    // The settings can have changed since Save As was pressed.
    setup_note_ = setup_.preset() >= 0
                      ? "Not saved: these settings are the preset " + setup_.preset_name() + " already."
                  : setup_.save_preset(name)
                      ? "Saved. It is the file " + name + ".txt in the folder " + preset_folder + ", beside your saves."
                      : "It could not be saved under this name.";
    preset_naming_ = false;
    state.focus_id = 0;
}

void MenuScreen::draw_custom(present::Framebuffer& fb) {
    if (!app_.assets.ui_font) return;
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const auto text = [&](int x, int y, const std::string& t, Rgba c) { font.draw(fb, ps.X(x), ps.Y(y), t, c, ps.s); };
    const auto centred = [&](int x, int y, const std::string& t, Rgba c) {
        font.draw_centred(fb, ps.X(x), ps.Y(y), t, c, ps.s);
    };
    centred(320, 20, setup_.match ? "Settings of the Match" : "New Custom Game", kWhite);
    panel(fb, ps, kPanelX, kPanelY, kPanelW, kPanelH);
    panel(fb, ps, kTabX - 2, kPresetY - 4, kTabW + 4, 44);
    fill_rect(fb, ps.X(kPanelX + 8), ps.Y(kHelpY - 5), ps.W(kPanelW - 16), std::max(1, ps.W(1)), kPanelRim);

    const auto over = [&](int x, int y, int w, int h) {
        return point_in_rect(setup_mouse_x_, setup_mouse_y_, ps.X(x), ps.Y(y), ps.W(w), ps.W(h));
    };
    const int n = static_cast<int>(setup_rows_.size());
    int told = std::clamp(setup_touched_, 0, std::max(0, n - 1));   // the row the help line is about
    const auto cut = [&](std::string t, int w) {   // a name can be longer than its place
        while (t.size() > 3 && font.text_width(t, ps.s) > ps.W(w)) t.replace(t.size() - 3, 3, "..");
        return t;
    };
    for (int row = 0; row < setup_visible() && state.scroll + row < n; ++row) {
        const int i = state.scroll + row;
        const SetupRow& r = setup_rows_[static_cast<std::size_t>(i)];
        const int y = setup_rows_top() + kRowPitch * row;
        if (over(kPanelX, y, kPanelW, kRowPitch)) told = i;
        text(kLabelX, y + 6, cut(r.label, kPrevX - kLabelX - 4), r.live ? kWhite : kGrey);
        const Rgba ink = !r.live ? kGrey : r.changed ? kGold : kWhite;
        if (r.kind == SetupRow::Kind::Mod) text(kPrevX + 74, y + 6, r.value, ink);
        else if (r.kind == SetupRow::Kind::City) centred((kTrackX + kCityNextX) / 2, y + 6, r.value, ink);
        else if (r.named) centred(kTrackX + kTrackW / 2, y + 6, r.value, ink);
        else if (r.kind != SetupRow::Kind::Number) text(kValueX, y + 6, r.value, ink);
        else if (!r.live) centred(kTrackX + kTrackW / 2, y + 6, r.value, ink);
        else if (setup_.number.empty()) text(kTrackX + 88, y + 6, "any", kGrey);
    }
    std::string help = n > 0 ? setup_rows_[static_cast<std::size_t>(told)].help : std::string();
    if (over(kTabX, kPresetY, kTabW, 40)) help = setup_.preset_help();
    else if (setup_tab_ == CustomSetup::kEggs && n == 0)
        help = eggs_help(egg_page_, eggs_.may_lead(egg_character(egg_picked_)), egg_reset_asked_);
    if (!setup_note_.empty()) help = setup_note_;
    const auto lines = wrap_static_lines([&](const std::string& t) { return font.text_width(t, ps.s); }, help,
                                         ps.W(kPanelW - 24));
    for (std::size_t i = 0; i < lines.size() && i < 2; ++i)
        text(kPanelX + 12, kHelpY + 14 * static_cast<int>(i), lines[i], kGrey);

    centred(kTabX + kTabW / 2, kPresetY, preset_naming_ ? "Save As" : "Presets", kGrey);
    if (!preset_naming_) {
        centred(kTabX + kTabW / 2, kPresetY + 19, cut(setup_.preset_name(), kTabW - 44),
                setup_.rules.changed() ? kGold : kWhite);
    }

    if (setup_tab_ == CustomSetup::kEggs) draw_eggs(fb);
    if (setup_tab_ == CustomSetup::kMods && setup_.mods().empty()) {
        const auto told_lines = wrap_static_lines(
            [&](const std::string& t) { return font.text_width(t, ps.s); },
            "A mod is a folder with copies of the game's tables that somebody has edited: prices, profits, the police, "
            "weapons, skills and more. New Mod makes one to start from, with the original's tables as text files. "
            "A mod from another player goes into the same folder.",
            ps.W(kPanelW - 24));
        for (std::size_t i = 0; i < told_lines.size(); ++i)
            text(kLabelX, kRowY + 40 + 16 * static_cast<int>(i), told_lines[i], kGrey);
    }

    if (setup_tab_ == static_cast<int>(core::RulePage::You) && !setup_.match) {
        const int y = kRowY + kRowPitch * n + 16;
        const bool own = setup_.leader == 0;
        if (const assets::Sprite* pt = own ? leader_portrait() : &character_picture(setup_.leader, true))
            draw_sprite_scaled(fb, *pt, ps.X(kLabelX), ps.Y(y), ps.W(64), ps.W(64));
        text(240, y, "Gang Leader", kGrey);
        text(240, y + 16, cut(own ? state.first + " \"" + state.nick + "\" " + state.last
                                  : character_name(setup_.leader), kCrewX - 240 - 8), kWhite);
        for (std::size_t i = 0; i < setup_.crew.size(); ++i)
            if (setup_.crew[i] != 0) {
                if (i == 0) text(kCrewX, y - 16, "On the first day", kGrey);
                draw_sprite_scaled(fb, character_picture(setup_.crew[i], false), ps.X(kCrewX + kCrewStep * static_cast<int>(i)),
                                   ps.Y(y), ps.W(64), ps.W(64));
            }
    }
}

// ---- What It Fixes ----------------------------------------------------------------------------------------

const std::vector<MenuScreen::BugLine>& MenuScreen::bug_lines() {
    if (!bug_lines_.empty() || !app_.assets.ui_font) return bug_lines_;
    const SprFont& font = *app_.assets.ui_font;
    const auto wrap = [&](const std::string& t) {
        return wrap_static_lines([&](const std::string& s) { return font.text_width(s, 1); }, t, kListW);
    };
    int number = 0;
    for (const BugGroup& g : bug_groups()) {
        if (!bug_lines_.empty()) bug_lines_.push_back({});
        bug_lines_.push_back({g.title, BugLine::Kind::title});
        for (const BugFix& f : g.fixes) {
            for (const std::string& l : wrap(std::to_string(++number) + ". " + f.was))
                bug_lines_.push_back({l, BugLine::Kind::was});
            for (const std::string& l : wrap("Fixed: " + std::string(f.now))) bug_lines_.push_back({l, BugLine::Kind::now});
            bug_lines_.push_back({});
        }
        bug_lines_.pop_back();
    }
    return bug_lines_;
}

void MenuScreen::layout_bug_fixes() {
    const int n = static_cast<int>(bug_lines().size());
    state.scroll = std::clamp(state.scroll, 0, std::max(0, n - kListRows));
    if (n > kListRows) add_scroll_bar(598, kListY, 14, kListPitch * kListRows, n - kListRows, kListRows);
    mp_add(kIdPagePrimary, 256, 440, 128, 24, "OK", true);
}

void MenuScreen::draw_bug_fixes(present::Framebuffer& fb) {
    if (!app_.assets.ui_font) return;
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    font.draw_centred(fb, ps.X(320), ps.Y(20),
                      "Fix original bugs: " + std::to_string(bug_fix_count()) + " corrections", kWhite, ps.s);
    panel(fb, ps, 24, 40, 592, kListPitch * kListRows + 14);
    const auto& lines = bug_lines();
    for (int row = 0; row < kListRows && state.scroll + row < static_cast<int>(lines.size()); ++row) {
        const BugLine& l = lines[static_cast<std::size_t>(state.scroll + row)];
        const Rgba ink = l.kind == BugLine::Kind::title ? kGold : l.kind == BugLine::Kind::now ? kFixedInk : kWhite;
        font.draw(fb, ps.X(kListX), ps.Y(kListY + kListPitch * row), l.text, ink, ps.s);
    }
}

// ---- both -------------------------------------------------------------------------------------------------

void MenuScreen::add_scroll_bar(int x, int y, int w, int h, int last_top, int visible) {
    mp_add(kIdScrollUp, x, y, w, w, {}, true).scroll_part = -1;
    MenuWidget& track = mp_add(kIdScrollTrack, x, y + w, w, h - 2 * w, {}, true);
    track.scroll_part = 2;
    track.s_max = last_top;
    track.s_pos = state.scroll;
    track.s_page = visible;
    mp_add(kIdScrollDown, x, y + h - w, w, w, {}, true).scroll_part = 1;
}

// The pointer for the help line, the wheel and the keys for a list. The layout keeps the place in range.
void MenuScreen::custom_input(const platform::InputFrame& in) {
    setup_mouse_x_ = in.mouse_x;
    setup_mouse_y_ = in.mouse_y;
    // The hit boxes still belong to this frame's layout. A simultaneous wheel
    // or End key must not move the row underneath an arrow or slider press.
    if (in.clicked) return;
    // A slider that is held is known by its row on the page: the list stays where it is.
    if (state.drag_id >= kIdSetupSlide0 && state.drag_id < kIdSetupEnd) return;
    const bool list = state.page == MenuPage::BugFixes;
    const int visible = list ? kListRows : setup_visible();
    const int rows = static_cast<int>(list ? bug_lines().size() : setup_rows_.size());
    const int last = std::max(0, rows - visible);
    const int page = visible - 1;
    if (in.zoom_mul != 1.0f) state.scroll += in.zoom_mul > 1.0f ? -3 : 3;
    if (state.focus_id == kIdEditPresetName && in.enter) save_preset();
    if (state.focus_id == 0) for (const platform::Key k : in.keys) {
        if (k == platform::Key::Up) --state.scroll;
        if (k == platform::Key::Down) ++state.scroll;
        if (k == platform::Key::PageUp) state.scroll -= page;
        if (k == platform::Key::PageDown) state.scroll += page;
        if (k == platform::Key::Home) state.scroll = 0;
        if (k == platform::Key::End) state.scroll = last;
    }
    state.scroll = std::clamp(state.scroll, 0, last);
}

bool MenuScreen::activate_custom(const MenuWidget& w) {
    MenuState& m = state;
    if (w.id == kIdBugFixes) {
        bug_back_ = m.page;
        to_page(MenuPage::BugFixes);
        return true;
    }
    if (w.id == kIdExtra) {   // the next one, or on to the page behind it
        transitions_.begin(10, [this] {
            if (const auto read = secret_in_the_news(app_.settings)) secret_was_in_the_news(app_.settings, *read);
            if (!secret_in_the_news(app_.settings)) state.page = state.after_extra;
        });
        return true;
    }
    if (w.id == kIdNewCustomGame) {
        open_setup();
        to_page(MenuPage::CustomGame);
        return true;
    }
    const bool list = m.page == MenuPage::BugFixes;
    if (!list && m.page != MenuPage::CustomGame) return false;
    const bool sure = preset_asked_ && w.id == kIdPresetDelete;
    preset_asked_ = false;
    setup_note_.clear();
    if (w.scroll_part != 0) {
        const int rows = static_cast<int>(list ? bug_lines().size() : setup_rows_.size());
        const int visible = list ? kListRows : setup_visible();
        scroll_press(w, visible, std::max(0, rows - visible));
        return true;
    }
    if (list) {
        to_page(bug_back_);
        return true;
    }
    if (activate_eggs(w)) return true;
    if (w.id >= kIdSetupTab0 && w.id < kIdSetupTab0 + CustomSetup::kTabs) {
        setup_tab_ = w.id - kIdSetupTab0;
        setup_touched_ = 0;
        m.scroll = 0;
        if (setup_tab_ == CustomSetup::kMods) read_mods();
        if (setup_tab_ == CustomSetup::kEggs) read_eggs();
    } else if (w.id == kIdModNew) {
        std::string problem;
        setup_note_ = setup_.new_mod(app_.vfs.root(), &problem)
                          ? "Made: the folder " + setup_.mod + " in " + mod_folder + ". Open its files with any text editor."
                          : problem;
    } else if (w.id == kIdModFolder) {
        std::error_code ec;
        std::filesystem::create_directories(mod_folder, ec);
        if (!hooks.open_folder(std::filesystem::absolute(mod_folder, ec)))
            setup_note_ = "The folder could not be opened: " + to_font_bytes(std::filesystem::absolute(mod_folder, ec));
    } else if (w.id >= kIdSetupPrev0 && w.id < kIdSetupPrev0 + kRows) {
        const int row = w.id - kIdSetupPrev0;
        turn_setup_row(row, setup_rows_[static_cast<std::size_t>(m.scroll + row)].at - 1);
    } else if (w.id >= kIdSetupNext0 && w.id < kIdSetupNext0 + kRows) {
        const int row = w.id - kIdSetupNext0;
        turn_setup_row(row, setup_rows_[static_cast<std::size_t>(m.scroll + row)].at + 1);
    } else if (w.id == kIdSetupPresetPrev || w.id == kIdSetupPresetNext) {
        setup_.turn_preset(w.id == kIdSetupPresetNext ? 1 : -1);
    } else if (w.id == kIdPresetSave && preset_naming_) {
        save_preset();
    } else if (w.id == kIdPresetSave) {
        preset_naming_ = true;
        preset_name_.clear();
        m.focus_id = kIdEditPresetName;
        m.caret_pos = 0;
    } else if (w.id == kIdPresetDelete && preset_naming_) {
        preset_naming_ = false;
        m.focus_id = 0;
    } else if (w.id == kIdPresetDelete && !sure) {
        preset_asked_ = true;
        setup_note_ = "Delete the preset " + setup_.preset_name() + "? Your settings stay as they are.";
    } else if (w.id == kIdPresetDelete) {
        setup_note_ = setup_.delete_preset() ? "The preset is deleted." : "Its file could not be deleted.";
    } else if (w.id == kIdRestoreDefaults) {
        setup_.reset(setup_tab_);
    } else if (w.id == kIdOwnLeader) {
        setup_.leader = 0;
    } else if (w.id == kIdPageCancel && setup_.match) {
        close_lobby_setup();
    } else if (w.id == kIdPageCancel) {
        app_.settings.set_str(kSettingsKey, setup_.memo());
        to_page(MenuPage::Main);
    } else if (w.id == kIdPagePrimary) {
        if (!setup_.match) read_eggs();   // nothing that is still locked
        core::CustomGame game{setup_.rules, {}};
        if (!setup_.mod.empty()) {
            std::string problem;
            std::optional<std::vector<core::ModFile>> files = load_mod(setup_.mod_folder, setup_.mod, &problem);
            if (!files) {
                setup_note_ = "The mod " + setup_.mod + " cannot be used. " + problem;
                return true;
            }
            game.files = std::move(*files);
        }
        if (setup_.match) {   // these three are for one player: a preset can bring them along
            for (const core::Rule r : {core::Rule::TeamNames, core::Rule::FailedOrders, core::Rule::HistoricalRivals})
                game.rules.reset(r);
        } else {
            game.leader = setup_.leader;
            game.crew = setup_.crew;
        }
        if (setup_.match) {
            // Without a mod, and with the settings as the lobby had them, it stays an ordinary match.
            std::optional<core::CustomGame> chosen;
            if (!game.files.empty() || game.rules != mp_own_choices()) chosen = std::move(game);
            if (mp_set_custom(std::move(chosen), setup_.mod)) close_lobby_setup();
            return true;
        }
        app_.settings.set_str(kSettingsKey, setup_.memo());
        transitions_.begin(10, [this, start = std::make_shared<const core::CustomGame>(std::move(game))] {
            // Always a custom game, changed or not: the page's values count, not Game Options'.
            if (hooks.start_custom) hooks.start_custom(setup_.pick(), start);
        });
    } else {
        return false;   // a slider, the edit field, Change Details: like every page's
    }
    return true;
}

}  // namespace goc::game::ui
