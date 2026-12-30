// The Multiplayer page (the original's own page art, multiplayer.bmp: names, address, session
// name, the games found on the network) and the lobby. MenuScreen members like every other page; the
// game behind them is mp::MpFront.
#include <algorithm>
#include <array>
#include <string>
#include <utility>

#include "game/app_assets.h"
#include "game/menu_catalog.h"
#include "game/mods.h"
#include "game/mp/mp_front.h"
#include "game/page_transitions.h"
#include "game/settings.h"
#include "game/ui/book_tables.h"
#include "game/ui/hud_style.h"
#include "game/ui/match_panel.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/status_plate.h"
#include "game/update_check.h"
#include "platform/sdl/sdl_platform.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using namespace menu_id;
using goc::assets::Rgba;
using Phase = mp::MpGame::Phase;

namespace {

constexpr int kGameRows = 4;              // in the "Available Sessions" frame
constexpr int kSeatY = 60, kSeatPitch = 24;
constexpr int kRuleY = 194, kRulePitch = 18;
constexpr int kTalkY = 364, kTalkPitch = 13, kTalkLines = 4;
constexpr int kCustomX = 320, kCustomButtonX = 510;   // In the players' frame, beside the colours
constexpr int kViewRows = 20, kViewY = 76, kViewPitch = 16, kViewColumns = 2;
constexpr int kPlanningSeconds[] = {0, 90, 180, 300, 600, 900};
constexpr int kPlanningChoices = 6;       // and after them: the host's own number of minutes
constexpr int kMostMinutes = 24 * 60;
constexpr Rgba kReadyInk{120, 220, 120, 255};

const char* kEconomyNames[3] = {"Weak", "Normal", "Strong"};
const char* kAiNames[4] = {"Passive", "Normal", "Aggressive", "Random"};

std::string goal_text(int type, int blocks, int wealth, int weeks) {
    switch (type) {
        case 1: return "Territory: " + std::to_string(blocks) + " blocks";
        case 2: return "Wealth: $" + std::to_string(wealth);
        case 3: return "Power: after " + std::to_string(weeks) + " weeks";
        case 4: return "No goal";   // a custom game's only
        default: return "Last gang standing";
    }
}

// The settings of a custom game's rules; none for a normal match.
std::optional<core::CustomRules> custom_settings(const mp::MatchRules& r) {
    return r.custom() ? core::CustomRules::parse(r.settings) : std::nullopt;
}

int planning_choice(int seconds) {
    for (int i = 0; i < kPlanningChoices; ++i)
        if (kPlanningSeconds[i] == seconds) return i;
    return kPlanningChoices;
}
std::string planning_text(int seconds) {
    if (seconds <= 0) return "No limit";
    if (seconds < 120) return std::to_string(seconds) + " seconds";
    return std::to_string(seconds / 60) + " minutes";
}

}  // namespace

// ---- what the pages need ----------------------------------------------------------------------------

const std::vector<mp::CityChoice>& MenuScreen::mp_cities() {
    if (mp_cities_.empty()) {
        mp_cities_.push_back({"new:", "New city"});
        for (const std::string& stem : catalog_.mp_entries) {
            const data::ScenarioEntry* e = catalog_.mp_manifest ? catalog_.mp_manifest->by_stem(stem) : nullptr;
            mp_cities_.push_back({"mp:" + stem, e ? e->display : stem});
        }
    }
    return mp_cities_;
}

mp::PlayerInfo MenuScreen::mp_me() const {
    mp::PlayerInfo p;
    p.name = state.first + " " + state.last;
    p.who.first = state.first;
    p.who.nick = state.nick;
    p.who.last = state.last;
    p.who.female = state.gender != 0;
    p.who.ethnic = state.ethnic & 0xF;
    if (app_.assets.heads_cat && !app_.assets.heads_cat->heads().empty()) p.who.face = face_bits();
    p.colour = state.colour;
    return p;
}

// The lobby's own choices as settings. A ready-made city has its own money, goal and so on.
static core::CustomRules own_choices(const mp::MatchRules& r) {
    using core::Rule;
    core::CustomRules s;
    s.set(Rule::FixOriginalBugs, r.fix_original_bugs ? 1 : 0);
    if (!r.new_city()) return s;
    s.set(Rule::Economy, kEconomyPct[std::clamp(r.economy, 0, 2)]);
    s.set(Rule::Attitude, r.ai);
    s.set(Rule::Money, r.money);
    s.set(Rule::Hoods, r.hoods);
    s.set(Rule::Businesses, r.businesses);
    s.set(Rule::Goal, r.gametype);
    s.set(Rule::GoalBlocks, r.sg_territory);
    s.set(Rule::GoalWealth, r.sg_wealth);
    s.set(Rule::GoalWeeks, r.sg_power);
    return s;
}

core::CustomRules MenuScreen::mp_own_choices() const { return own_choices(mp_->game()->lobby().rules); }

// A host starts from his own Game Options.
mp::MatchRules MenuScreen::mp_first_rules() {
    mp::MatchRules r;
    r.economy = state.economy;
    r.ai = state.opponents;
    r.money = state.money;
    r.hoods = state.hoods;
    r.businesses = state.businesses;
    r.gametype = state.gametype;
    r.sg_territory = state.sg_territory;
    r.sg_wealth = state.sg_wealth;
    r.sg_power = state.sg_power;
    r.fix_original_bugs = state.opt_fix_bugs;
    r.host_german = app_.settings.get_int("HOST_GERMAN", app_.assets.host_german ? 1 : 0) == 1;
    r.planning_seconds = std::clamp(app_.settings.get_int("MP_PLANNING_SECONDS", 0), 0, kMostMinutes * 60);
    r.double_first_week = app_.settings.get_int("MP_DOUBLE_FIRST_WEEK", 0) == 1;
    r.shared_clock = app_.settings.get_int("MP_SHARED_CLOCK", 1) == 1;
    mp_own_time_ = planning_choice(r.planning_seconds) == kPlanningChoices;
    if (mp_own_time_) state.mp_minutes = std::to_string(r.planning_seconds / 60);
    const std::string last = app_.settings.get_str("MP_CITY", "new:");
    const auto& all = mp_cities();
    std::size_t i = 0;
    while (i < all.size() && all[i].city != last) ++i;
    mp::choose_city(r, all[i < all.size() ? i : 0]);
    if (state.mp_custom && !state.mp_custom_mod.empty()) {   // the mod as it is in its folder now
        std::string problem;
        auto files = load_mod(mod_folder, state.mp_custom_mod, &problem);
        mp::MatchRules probe;
        if (files) probe.set_custom(core::CustomGame{state.mp_custom->rules, *files}, state.mp_custom_mod);
        if (files && probe.custom_valid()) state.mp_custom->files = std::move(*files);
        else {
            mp_say("The mod " + state.mp_custom_mod + " cannot be used now. The match has the original's tables.", 6.0);
            state.mp_custom->files.clear();
            state.mp_custom_mod.clear();
            if (!state.mp_custom->changed()) state.mp_custom.reset();
        }
    }
    r.set_custom(state.mp_custom, state.mp_custom_mod);
    return r;
}

bool MenuScreen::mp_set_custom(std::optional<core::CustomGame> game, const std::string& mod_name) {
    mp::MatchRules probe;
    probe.set_custom(game, mod_name);
    mp::MpGame* g = mp_ ? mp_->game() : nullptr;
    bool ok = probe.custom_valid();
    if (ok && g && g->is_host() && g->phase() == Phase::lobby && g->lobby().saved_week == 0) {
        mp::MatchRules r = g->lobby().rules;
        if (game && !probe.custom()) {   // chosen as the original has it: so are the lobby's own choices
            const mp::MatchRules plain;
            r.economy = plain.economy;
            r.ai = plain.ai;
            r.money = plain.money;
            r.hoods = plain.hoods;
            r.businesses = plain.businesses;
            r.gametype = plain.gametype;
            r.sg_territory = plain.sg_territory;
            r.sg_wealth = plain.sg_wealth;
            r.sg_power = plain.sg_power;
            r.fix_original_bugs = plain.fix_original_bugs;
        }
        r.set_custom(game, mod_name);
        ok = g->set_rules(r);
    }
    if (!ok) {
        mp_say("These settings or this mod are too large or damaged for a match.", 5.0);
        cues_.play(UiCue::Invalid);
        return false;
    }
    state.mp_custom_mod = probe.files.empty() ? std::string() : mod_name;
    state.mp_custom = probe.custom() ? std::move(game) : std::nullopt;
    state.mp_custom_for_map = g && !g->lobby().rules.new_city();
    return true;
}

int MenuScreen::mp_custom_pages() const {
    if (!mp_ || !mp_->game()) return 1;
    const int lines = static_cast<int>(mp::custom_lines(mp_->game()->lobby().rules).size());
    return std::max(1, (lines + kViewRows * kViewColumns - 1) / (kViewRows * kViewColumns));
}

void MenuScreen::mp_say(const std::string& text, double seconds) {
    state.status = plate_lines(text);
    state.status_t = seconds;
}

// Every menu frame: the page follows the game.
void MenuScreen::mp_tick() {
    if (!mp_) return;
    const Phase phase = mp_->phase();
    mp_->browse(state.page == MenuPage::Multiplayer);
    mp_->online().browse(state.page == MenuPage::Online);
    if (state.page != MenuPage::Lobby || !mp_->game() || !mp_->game()->lobby().rules.custom()) mp_custom_view_ = false;
    if (state.page != mp_was_page_) {
        mp_was_page_ = state.page;
        close_password_box();
        if (state.page == MenuPage::Multiplayer) mp_saved_ = mp_->saved_matches();
    }
    if (mp_->game() && mp_->game()->take_password_wanted() && phase == Phase::idle) {
        mp_asking_ = true;
        mp_ask_text_ = state.status;
        state.status_t = 0.0;
        state.focus_id = kIdEditMpAsk;
        state.caret_pos = 0;
    }
    if (online_code_asked_ && mp_->online().code_state() != mp::OnlineList::CodeState::asking) {
        online_code_asked_ = false;
        if (mp_->online().code_state() == mp::OnlineList::CodeState::open && phase == Phase::idle &&
            state.page == MenuPage::Online && mp_->online().code_game().build == update_check::built_in_version())
            mp_join("@#" + mp::clean_code(state.mp_code));
    }
    // The host's password counts once he has left its field: working it out takes a tenth of a second.
    if (phase == Phase::lobby && mp_->game()->is_host() && state.focus_id != kIdEditMpPassword &&
        state.mp_password != mp_password_set_) {
        mp_->game()->set_password(state.mp_password);
        mp_password_set_ = state.mp_password;
    }
    if ((state.page == MenuPage::Multiplayer || state.page == MenuPage::Online) && phase == Phase::joining) mp_say("Joining the game...", 0.3);
    if (state.page == MenuPage::Lobby && phase == Phase::building) mp_say("Opening the city...", 0.3);
    if (phase == Phase::idle) {
        mp_talk_.clear();
        state.mp_chat.clear();
        for (std::string* s : {&state.mp_password, &mp_password_set_}) {
            for (char& c : *s) c = 0;
            s->clear();
        }
    } else if (state.page == MenuPage::Lobby || state.page == MenuPage::Multiplayer) {
        mp::MpGame& g = *mp_->game();
        for (const mp::ChatLine& l : g.take_chat())
            if (l.from < g.lobby().seats.size()) mp_talk_.push_back(g.lobby().seats[l.from].name + ": " + l.text);
        if (mp_talk_.size() > kTalkLines) mp_talk_.erase(mp_talk_.begin(), mp_talk_.end() - kTalkLines);
    }
    if (transitions_.active()) return;
    if ((state.page == MenuPage::Multiplayer || state.page == MenuPage::Online) && phase >= Phase::lobby) to_page(MenuPage::Lobby);
    else if (state.page == MenuPage::Lobby && phase == Phase::idle) to_page(MenuPage::Multiplayer);
    else if (state.page == MenuPage::CustomGame && setup_.match && phase == Phase::idle) close_lobby_setup();
}

// The field holds a planning time: 1 minute to a day.
bool MenuScreen::mp_minutes_good() const {
    const int minutes = state.mp_minutes.empty() ? 0 : std::stoi(state.mp_minutes);
    return minutes >= 1 && minutes <= kMostMinutes;
}

// The lobby's two fields: the host's own planning time counts as it is typed, Enter sends a chat line.
void MenuScreen::mp_lobby_typing(const platform::InputFrame& in) {
    mp::MpGame* g = mp_ ? mp_->game() : nullptr;
    if (mp_asking_ && state.focus_id == kIdEditMpAsk && in.enter && !state.mp_ask.empty()) return mp_join_with_password();
    if (!g || g->phase() != Phase::lobby || state.page != MenuPage::Lobby) return;
    if (state.focus_id == kIdEditMpPassword && in.enter) state.focus_id = 0;
    if (state.focus_id == kIdEditMpChat && in.enter) {
        g->say(mp::kChatAll, state.mp_chat);
        state.mp_chat.clear();
        state.caret_pos = 0;
    }
    if (state.focus_id == kIdEditMpMinutes && g->is_host() && (!in.text.empty() || in.backspace)) {
        if (!mp_minutes_good()) return;   // Start Game waits until it is
        mp::MatchRules r = g->lobby().rules;
        r.planning_seconds = std::stoi(state.mp_minutes) * 60;
        app_.settings.set_int("MP_PLANNING_SECONDS", r.planning_seconds);
        g->set_rules(r);
    }
}

// ---- layout -------------------------------------------------------------------------------------------

MenuWidget& MenuScreen::mp_add(int id, int x, int y, int w, int h, const std::string& label, bool enabled) {
    const PageSpace ps = canvas_space(fb_w_, fb_h_);
    MenuWidget wd;
    wd.id = id;
    wd.rect = {ps.X(x), ps.Y(y), ps.W(w), ps.W(h)};
    wd.label = label;
    wd.enabled = enabled;
    wd.face_n = w >= 128 ? 9 : 1;
    wd.face_d = w >= 128 ? 12 : 11;
    items_.push_back(wd);
    return items_.back();
}

void MenuScreen::layout_multiplayer() {
    if (mp_asking_) return layout_password_box();
    MenuState& ms = state;
    const auto edit = [&](int id, int x, int y, int w, const std::string* text) {
        MenuWidget& wd = mp_add(id, x, y, w, 16, {}, true);
        wd.edit = true;
        wd.edit_text = text;
        wd.selected = ms.focus_id == id;
    };
    edit(kIdEditFirst, 416, 68, 96, &ms.first);
    edit(kIdEditNick, 416, 108, 96, &ms.nick);
    edit(kIdEditLast, 416, 148, 96, &ms.last);
    edit(kIdEditMpAddress, 118, 214, 128, &ms.mp_address);
    edit(kIdEditMpSession, 48, 294, 128, &ms.mp_session);
    const bool idle = mp_ && mp_->phase() == Phase::idle;
    mp_add(kIdMpJoinAddress, 118, 236, 128, 24, "Join Address", idle && !ms.mp_address.empty());
    mp_add(kIdMpHost, 48, 318, 128, 24, "Host Game", idle);
    mp_add(kIdMpSaves, 48, 350, 128, 24, "Saved Matches", idle && !mp_saved_.empty());

    static const std::vector<net::LanGame> kNone;
    const auto& games = mp_ ? mp_->games() : kNone;
    const int n = static_cast<int>(games.size());
    ms.sel = -1;
    for (int i = 0; i < n; ++i)
        if (games[static_cast<std::size_t>(i)].id == mp_picked_) ms.sel = i;
    ms.scroll = std::clamp(ms.scroll, 0, std::max(0, n - kGameRows));
    for (int row = 0; row < kGameRows && ms.scroll + row < n; ++row) {
        const int i = ms.scroll + row;
        mp_add(kIdListBase + i, 480, 192 + 16 * row, n > kGameRows ? 124 : 140, 15,
               games[static_cast<std::size_t>(i)].name, true)
            .text_row = true;
    }
    if (n > kGameRows) {
        mp_add(kIdScrollUp, 606, 193, 14, 14, {}, true).scroll_part = -1;
        mp_add(kIdScrollDown, 606, 241, 14, 14, {}, true).scroll_part = 1;
    }
    const net::LanGame* g = ms.sel >= 0 ? &games[static_cast<std::size_t>(ms.sel)] : nullptr;
    mp_add(kIdPagePrimary, 64, 440, 128, 24, "Join Game", idle && g && (g->started ? !mp_saved_.empty() : g->players < g->seats));
    mp_add(kIdMpInternet, 256, 440, 128, 24, "Internet Games", idle && mp_->online().available());
    mp_add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
}

void MenuScreen::layout_lobby() {
    if (!mp_ || !mp_->game() || mp_->game()->lobby().seats.empty()) {
        mp_add(kIdPageCancel, 448, 440, 128, 24, "Leave Game", true);
        return;
    }
    const mp::MpGame& g = *mp_->game();
    const mp::Lobby& l = g.lobby();
    const bool open = g.phase() == Phase::lobby, host = g.is_host();
    if (mp_custom_view_) return layout_custom_view();
    const bool custom = l.rules.custom();
    if (host && open && l.saved_week == 0)
        mp_add(kIdMpCustomChange, kCustomButtonX, 151, 62, 16, "Change", true);
    if (custom) mp_add(kIdMpCustomView, kCustomButtonX, 169, 62, 16, "View", true);
    const auto gang = mp::places_with_a_gang(l);
    for (int s = 0; s < static_cast<int>(l.seats.size()); ++s) {
        const mp::LobbySeat& seat = l.seats[static_cast<std::size_t>(s)];
        if (host && l.saved_week != 0 && seat.kind != mp::SeatKind::human) continue;   // a player's own place
        if (host && s != g.seat())
            mp_add(kIdMpSeat0 + s, 460, kSeatY + kSeatPitch * s, 96, 18,
                   seat.kind == mp::SeatKind::human  ? "Remove"
                   : seat.kind == mp::SeatKind::open ? gang[static_cast<std::size_t>(s)] ? "Computer" : "Close"
                                                     : "Open",
                   open);
    }
    for (int c = 0; c < 4; ++c) {
        bool taken = false;
        for (int s = 0; s < static_cast<int>(l.seats.size()); ++s)
            taken |= s != g.seat() && l.seats[static_cast<std::size_t>(s)].kind == mp::SeatKind::human &&
                     l.seats[static_cast<std::size_t>(s)].colour == c;
        MenuWidget& wd = mp_add(kIdMpColour0 + c, 200 + 28 * c, 160, 24, 20, {}, open && !taken);
        wd.swatch = true;
        wd.tint = gang_swatch(c);
        if (l.saved_week != 0) wd.enabled = false;
    }
    if (host && open) {
        MenuWidget& wd = mp_add(kIdEditMpPassword, 476, kRuleY + kRulePitch, 92, 16, {}, true);
        wd.edit = true;
        wd.edit_text = &state.mp_password;
        wd.selected = state.focus_id == kIdEditMpPassword;
        using Reach = mp::MpFront::Reach;
        const Reach r = mp_->reach();
        mp_add(kIdMpReach, 476, kRuleY + kRulePitch * 4, 92, 16,
               r == Reach::listed ? "Listed" : r == Reach::by_code ? "By Code" : "Off", mp_->room().available());
        if (r == Reach::by_code)
            mp_add(kIdMpNewCode, 476, kRuleY + kRulePitch * 6 + 2, 92, 16, "New Code", !mp_->room().code().empty());
    }
    if (host && l.saved_week == 0) {
        const bool gen = l.rules.new_city();
        const auto arrows = [&](int row, int id, bool enabled) {
            mp_add(id, 200, kRuleY + kRulePitch * row, 24, 16, "<", open && enabled);
            mp_add(id + 1, 440, kRuleY + kRulePitch * row, 24, 16, ">", open && enabled);
        };
        arrows(0, kIdMpCityPrev, mp_cities().size() > 1);
        arrows(1, kIdMpEcoPrev, gen && !custom);   // a custom game's settings decide these
        arrows(2, kIdMpAiPrev, gen && !custom);
        arrows(3, kIdMpGoalPrev, gen && !custom);
        arrows(4, kIdMpTimePrev, true);
        arrows(5, kIdMpFirstPrev, l.rules.planning_seconds > 0);
        arrows(6, kIdMpClockPrev, true);
        if (mp_own_time_ && open) {
            // Left with something that is no time, the field shows the match's again.
            if (state.focus_id != kIdEditMpMinutes) state.mp_minutes = std::to_string(l.rules.planning_seconds / 60);
            MenuWidget& wd = mp_add(kIdEditMpMinutes, 292, kRuleY + kRulePitch * 4, 32, 16, {}, true);
            wd.edit = true;
            wd.edit_text = &state.mp_minutes;
            wd.selected = state.focus_id == kIdEditMpMinutes;
        }
    }
    if (open) {
        MenuWidget& wd = mp_add(kIdEditMpChat, 116, 418, 460, 16, {}, true);
        wd.edit = true;
        wd.edit_text = &state.mp_chat;
        wd.selected = state.focus_id == kIdEditMpChat;
    }
    if (host) mp_add(kIdPagePrimary, 64, 440, 128, 24, "Start Game",
                     g.start_problem().empty() && (!mp_own_time_ || l.saved_week != 0 || !open || mp_minutes_good()));
    else mp_add(kIdPagePrimary, 64, 440, 128, 24, g.ready() ? "Not Ready" : "Ready", open);
    mp_add(kIdPageCancel, 448, 440, 128, 24, "Leave Game", true);
}

void MenuScreen::layout_custom_view() {
    if (mp_custom_pages() > 1) mp_add(kIdMpCustomMore, 180, 402, 128, 20, "More", true);
    mp_add(kIdMpCustomClose, 332, 402, 128, 20, "Close", true);
    mp_add(kIdPageCancel, 448, 440, 128, 24, "Leave Game", true);
}

// ---- clicks -------------------------------------------------------------------------------------------

void MenuScreen::mp_join_with_password() {
    mp_password_try_ = state.mp_ask;
    close_password_box();
    mp_join(mp_ask_address_);
}

void MenuScreen::mp_join(const std::string& address) {
    std::string why;
    mp_ask_address_ = address;
    mp::PlayerInfo me = mp_me();
    me.password = std::exchange(mp_password_try_, {});
    // "@room" and "@#code" go through the internet lobby.
    const bool through = !address.empty() && address[0] == '@', code = through && address.size() > 1 && address[1] == '#';
    const bool ok = !through ? mp_->join(address, me, why)
                    : mp_->join_online(code ? "" : address.substr(1), code ? address.substr(2) : "", me, why);
    if (!ok) {
        mp_say(why, 5.0);
        cues_.play(UiCue::Invalid);
    }
}

bool MenuScreen::activate_mp(const MenuWidget& w) {
    MenuState& m = state;
    if (mp_ && w.id == kIdMpReach && !mp_->room().available()) return true;
    if (mp_ && mp_asking_ && !w.edit) {
        if (w.id == kIdPagePrimary) mp_join_with_password();
        else close_password_box();
        return true;
    }
    if (mp_ && m.page == MenuPage::Online && !w.edit) return activate_online(w);
    if (mp_ && m.page == MenuPage::MpSaves && !w.edit) return activate_saves(w);
    if (!mp_ || (m.page != MenuPage::Multiplayer && m.page != MenuPage::Lobby) || w.edit) return false;
    Settings& settings = app_.settings;
    if (m.page == MenuPage::Multiplayer) {
        const auto& games = mp_->games();
        if (w.id == kIdMpHost) {
            std::string why;
            if (!mp_->host(m.mp_session, mp_me(), mp_first_rules(), why)) {
                mp_say(why, 5.0);
                cues_.play(UiCue::Invalid);
            }
        } else if (w.id == kIdMpInternet) {
            mp_->online().forget_code();
            to_page(MenuPage::Online);
        } else if (w.id == kIdMpSaves) {
            m.sel = -1;
            m.scroll = 0;
            to_page(MenuPage::MpSaves);
        } else if (w.id == kIdMpJoinAddress) {
            mp_join(m.mp_address);
        } else if (w.id == kIdPagePrimary) {
            if (m.sel >= 0 && m.sel < static_cast<int>(games.size()))
                mp_join(games[static_cast<std::size_t>(m.sel)].address);
        } else if (w.id == kIdPageCancel) {
            // A join under way is what Cancel cancels first.
            if (mp_->phase() != Phase::idle) {
                mp_->leave();
                m.status_t = 0.0;
            } else {
                to_page(MenuPage::Main);
            }
        } else if (w.scroll_part != 0) {
            m.scroll += w.scroll_part;   // kept in range by the layout
        } else if (w.id >= kIdListBase) {
            const auto i = static_cast<std::size_t>(w.id - kIdListBase);
            if (i < games.size()) mp_picked_ = games[i].id;
        }
        return true;
    }
    mp::MpGame* g = mp_->game();
    if (w.id == kIdPageCancel) {
        mp_->leave();
        to_page(MenuPage::Multiplayer);
        return true;
    }
    if (w.id == kIdMpCustomView) {
        mp_custom_view_ = true;
        mp_custom_page_ = 0;
        return true;
    }
    if (w.id == kIdMpCustomClose) {
        mp_custom_view_ = false;
        return true;
    }
    if (w.id == kIdMpCustomMore) {
        mp_custom_page_ = (mp_custom_page_ + 1) % mp_custom_pages();
        return true;
    }
    if (!g || g->phase() != Phase::lobby) return true;
    if (w.id == kIdMpCustomChange) {
        open_lobby_setup();
        return true;
    }
    const mp::Lobby& l = g->lobby();
    if (w.id == kIdPagePrimary) {
        if (g->is_host()) g->start();
        else g->set_ready(!g->ready());
    } else if (w.id == kIdMpReach) {
        using Reach = mp::MpFront::Reach;
        const Reach r = mp_->reach();
        mp_->set_reach(r == Reach::off ? Reach::listed : r == Reach::listed ? Reach::by_code : Reach::off);
    } else if (w.id == kIdMpNewCode) {
        mp_->room().want_code(true);
    } else if (w.id >= kIdMpColour0 && w.id < kIdMpColour0 + 4) {
        g->set_colour(w.id - kIdMpColour0);
    } else if (w.id >= kIdMpSeat0 && w.id < kIdMpSeat0 + 4) {
        const int s = w.id - kIdMpSeat0;
        const mp::SeatKind kind = l.seats[static_cast<std::size_t>(s)].kind;
        if (kind == mp::SeatKind::human) g->kick(s);
        else g->set_seat_ai(s, kind == mp::SeatKind::open);
    } else if (w.id >= kIdMpCityPrev && w.id <= kIdMpClockNext) {
        mp::MatchRules r = l.rules;
        const int row = (w.id - kIdMpCityPrev) / 2;
        const int step = (w.id - kIdMpCityPrev) % 2 != 0 ? 1 : -1;
        const auto turn = [&](std::int32_t v, int n) { return (v + step + n) % n; };
        if (row == 0) {
            const auto& all = mp_cities();
            const int n = static_cast<int>(all.size());
            const auto& c = all[static_cast<std::size_t>(turn(static_cast<int>(mp::city_choice(all, r)), n))];
            mp::choose_city(r, c);
            settings.set_str("MP_CITY", c.city);
            if (r.new_city() && m.mp_custom && std::exchange(m.mp_custom_for_map, false)) {
                // What was left to the ready-made city is the lobby's own choice in a new one.
                core::CustomRules& s = m.mp_custom->rules;
                const core::CustomRules own = own_choices(r);
                for (const core::RuleDef& d : core::rule_defs())
                    if (d.id != core::Rule::FixOriginalBugs && s.is_stock(d.id)) s.set(d.id, own.get(d.id));
                s.set(core::Rule::Attitude, core::rivals_attitude(s, false));
                r.set_custom(m.mp_custom, m.mp_custom_mod);
            }
        } else if (row == 1) {
            r.economy = turn(r.economy, 3);
        } else if (row == 2) {
            r.ai = turn(r.ai, 4);
        } else if (row == 3) {
            r.gametype = turn(r.gametype, 4);
        } else if (row == 4) {
            const int at = turn(mp_own_time_ ? kPlanningChoices : planning_choice(r.planning_seconds), kPlanningChoices + 1);
            mp_own_time_ = at == kPlanningChoices;
            r.planning_seconds = mp_own_time_ ? 20 * 60 : kPlanningSeconds[at];
            m.mp_minutes = "20";
            settings.set_int("MP_PLANNING_SECONDS", r.planning_seconds);
        } else if (row == 5) {
            r.double_first_week = !r.double_first_week;
            settings.set_int("MP_DOUBLE_FIRST_WEEK", r.double_first_week ? 1 : 0);
        } else {
            r.shared_clock = !r.shared_clock;
            settings.set_int("MP_SHARED_CLOCK", r.shared_clock ? 1 : 0);
        }
        g->set_rules(r);
    }
    return true;
}

// ---- paint (before the widgets) -------------------------------------------------------------------------

void MenuScreen::draw_mp(present::Framebuffer& fb) {
    if (!app_.assets.ui_font) return;
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const float ts = ps.s;
    const auto text = [&](int x, int y, const std::string& t, Rgba c = kWhite) {
        font.draw(fb, ps.X(x), ps.Y(y), t, c, ts);
    };
    const auto centred = [&](int x, int y, const std::string& t, Rgba c = kWhite) {
        font.draw_centred(fb, ps.X(x), ps.Y(y), t, c, ts);
    };
    const auto panel = [&](int x, int y, int w, int h) {
        fill_rect_alpha(fb, ps.X(x), ps.Y(y), ps.W(w), ps.W(h), Rgba{10, 12, 10, 255}, 205);
        outline_rect(fb, ps.X(x), ps.Y(y), ps.W(w), ps.W(h), std::max(1, ps.W(1)), Rgba{74, 76, 70, 255});
    };
    if (state.page == MenuPage::Multiplayer) {
        centred(464, 53, "First Name");
        centred(464, 93, "Nickname");
        centred(464, 133, "Last Name");
        if (const assets::Sprite* pt = leader_portrait())
            draw_sprite_scaled(fb, *pt, ps.X(289), ps.Y(40), ps.W(64), ps.W(64));
        centred(182, 199, "Host's Address");
        if (!mp_) return;
        const auto& games = mp_->games();
        if (games.empty()) centred(550, 217, "Searching...", kGrey);
        if (state.sel < 0 || state.sel >= static_cast<int>(games.size())) return;
        const net::LanGame& g = games[static_cast<std::size_t>(state.sel)];
        std::string city = g.city;
        const auto fits = [&](const std::string& t) { return font.text_width(t, ts) <= ps.W(138); };
        if (city.ends_with(mp::kCustomMark)) city = mp::fit_city(city, fits);
        else while (city.size() > 1 && !fits(city)) city.pop_back();
        centred(550, 288, city);
        centred(550, 304, std::to_string(g.players) + " of " + std::to_string(g.seats) + " players");
        centred(550, 320, g.started ? "Already playing" : g.players >= g.seats ? "Full" : "Open", kGrey);
        return;
    }
    centred(320, 20, mp_ && mp_->game() && mp_->game()->lobby().saved_week != 0
                         ? "Lobby: week " + std::to_string(mp_->game()->lobby().saved_week) + " of a saved match" : "Lobby");
    if (!mp_ || !mp_->game() || mp_->game()->lobby().seats.empty()) return;
    const mp::MpGame& g = *mp_->game();
    const mp::Lobby& l = g.lobby();
    if (mp_custom_view_) return draw_custom_view(fb);
    const mp::MatchRules& r = l.rules;
    const std::optional<core::CustomRules> custom = custom_settings(r);
    panel(62, 38, 516, 148);
    text(76, 42, "Players", kGrey);
    const auto gang = mp::places_with_a_gang(l);
    for (int s = 0; s < static_cast<int>(l.seats.size()); ++s) {
        const mp::LobbySeat& seat = l.seats[static_cast<std::size_t>(s)];
        const int y = kSeatY + kSeatPitch * s;
        fill_rect(fb, ps.X(76), ps.Y(y), ps.W(18), ps.W(16), gang_swatch(seat.colour));
        outline_rect(fb, ps.X(76), ps.Y(y), ps.W(18), ps.W(16), 1, Rgba{10, 10, 10, 255});
        if (seat.kind != mp::SeatKind::human) {
            if (!gang[static_cast<std::size_t>(s)]) {
                text(104, y, seat.kind == mp::SeatKind::open ? "Open: no gang here unless somebody joins" : "No gang",
                     kGrey);
                continue;
            }
            text(104, y, seat.kind == mp::SeatKind::away ? seat.name + " is not here yet"
                         : seat.kind == mp::SeatKind::ai ? seat.name.empty() ? "Computer" : seat.name + " has left the match"
                                                         : "Open: a computer plays if nobody joins",
                 kGrey);
            continue;
        }
        text(104, y, seat.name, s == g.seat() ? kGold : kWhite);
        text(340, y, seat.host ? "Host" : seat.ready ? "Ready" : "Not ready",
             seat.host || seat.ready ? kReadyInk : kGrey);
    }
    text(76, 162, "Your colour", kGrey);
    {
        const std::size_t changed = custom ? custom->changed_count() : 0;
        text(kCustomX, 154, !custom ? "Custom settings: none" : "Custom settings: " + std::to_string(changed) + " changed",
             custom ? kGold : kGrey);
        if (!r.files.empty()) {
            const auto fits = [&](const std::string& t) {
                return font.text_width(t, ts) <= ps.W(kCustomButtonX - kCustomX - 6);
            };
            text(kCustomX, 170, mp::fit_city("Mod: " + r.mod, fits), kGold);
        }
    }

    panel(62, 188, 516, 134);
    const bool gen = r.new_city();
    const std::string fixed = "Set by this city";
    // A custom game's settings stand for these three; on a ready-made city only the ones it changes.
    const auto own = [&](core::Rule id) { return custom && (gen || !custom->is_stock(id)); };
    const auto value = [&](core::Rule id) { return core::rule_value_text(core::rule_def(id), custom->get(id)); };
    const std::string goal =
        custom && own(core::Rule::Goal) ? goal_text(custom->get(core::Rule::Goal), custom->get(core::Rule::GoalBlocks),
                                          custom->get(core::Rule::GoalWealth), custom->get(core::Rule::GoalWeeks))
        : gen ? goal_text(r.gametype, r.sg_territory, r.sg_wealth, r.sg_power)
              : fixed;
    const std::pair<const char*, std::string> rows[] = {
        {"City", r.city_name},
        {"Economy", own(core::Rule::Economy) ? value(core::Rule::Economy)
                    : gen ? kEconomyNames[std::clamp(r.economy, 0, 2)] : fixed},
        {"Computer gangs", own(core::Rule::Attitude) ? value(core::Rule::Attitude)
                           : gen ? kAiNames[std::clamp(r.ai, 0, 3)] : fixed},
        {"Goal", goal},
        {"Planning time", planning_text(r.planning_seconds)},
        {"First week", r.planning_seconds == 0 ? "-" : r.double_first_week ? "Twice the time" : "The same time"},
        {"Pause and speed", r.shared_clock ? "Everybody agrees" : "The host decides"},
    };
    int y = kRuleY;
    for (const auto& [name, shown] : rows) {
        text(76, y, name, kGrey);
        if (g.is_host() && l.saved_week == 0 && mp_own_time_ && g.phase() == Phase::lobby && y == kRuleY + kRulePitch * 4)
            text(328, y, "minutes");
        else
            centred(332, y, shown);
        y += kRulePitch;
    }
    if (g.is_host()) {
        text(476, kRuleY, "Password", kGrey);
        text(476, kRuleY + kRulePitch * 2, state.mp_password.empty() ? "Open to anybody" : g.locked() ? "Needed to join" : "Press Enter", kGrey);
    }
    if (g.is_host() && g.phase() == Phase::lobby) {
        text(476, kRuleY + kRulePitch * 3, "Internet", kGrey);
        const mp::OnlineRoom& room = mp_->room();
        using State = mp::OnlineRoom::State;
        std::string line;
        if (!room.available()) line = "Not in this version";
        else if (room.state() == State::opening) line = "Asking the lobby...";
        else if (room.state() == State::failing) line = "No answer. Retrying.";
        else if (room.state() == State::open && mp_->reach() == mp::MpFront::Reach::listed) line = "In the public list";
        else if (room.state() == State::open)
            line = room.code().size() == 10 ? room.code().substr(0, 5) + "-" + room.code().substr(5) : "Making a code...";
        text(476, kRuleY + kRulePitch * 5, line, room.state() == State::failing ? kGold : room.code().empty() ? kGrey : kWhite);
    }
    y = kTalkY;
    std::vector<std::string> talk;
    for (const std::string& t : mp_talk_)
        for (std::string& part : break_rows(font, t, ps.W(500), ts)) talk.push_back(std::move(part));
    if (talk.size() > kTalkLines) talk.erase(talk.begin(), talk.end() - kTalkLines);
    for (const std::string& t : talk) {
        text(76, y, t);
        y += kTalkPitch;
    }
    if (g.phase() == Phase::lobby) text(76, 418, "Say:", kGrey);
    panel(62, 322, 516, g.is_host() ? 42 : 18);
    if (g.is_host()) {
        // B35: a saved match has its own planning time, and no field for another.
        const std::string problem = mp_own_time_ && l.saved_week == 0 && g.phase() == Phase::lobby && !mp_minutes_good()
                                        ? "The planning time can be 1 to " + std::to_string(kMostMinutes) + " minutes."
                                        : g.start_problem();
        centred(320, 325, g.phase() != Phase::lobby ? "" : problem.empty() ? "Everyone is ready." : problem);
        const std::string at = mp_->own_address();
        if (!at.empty()) centred(320, 337, "In your own network, others can join at " + at);
        if (!mp_->answers_searches())
            centred(320, 349, "This game is not listed on the network: join by address.");
        else if (g.phase() == Phase::lobby && mp_->reach() == mp::MpFront::Reach::off && mp_->room().available())
            centred(320, 349, "To play over the internet, press the button under Internet.", kGold);
    } else if (g.phase() == Phase::lobby) {
        centred(320, 325, g.ready() ? "Waiting for the host to start." : "Press Ready when you agree with the settings.");
    }
}

// What the host changed, two columns of "label: value".
void MenuScreen::draw_custom_view(present::Framebuffer& fb) {
    const SprFont& font = *app_.assets.ui_font;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const float ts = ps.s;
    fill_rect_alpha(fb, ps.X(40), ps.Y(38), ps.W(560), ps.W(390), Rgba{10, 12, 10, 255}, 230);
    outline_rect(fb, ps.X(40), ps.Y(38), ps.W(560), ps.W(390), std::max(1, ps.W(1)), Rgba{74, 76, 70, 255});
    const mp::MatchRules& r = mp_->game()->lobby().rules;
    const std::vector<std::string> lines = mp::custom_lines(r);
    const auto fits = [&](const std::string& t) { return font.text_width(t, ts) <= ps.W(264); };
    const int pages = mp_custom_pages(), page = std::min(mp_custom_page_, pages - 1);
    std::string title = "Custom settings: " + std::to_string(lines.size()) + " changed";
    if (pages > 1) title += " (" + std::to_string(page + 1) + " of " + std::to_string(pages) + ")";
    font.draw_centred(fb, ps.X(320), ps.Y(44), title, kWhite, ts);
    if (!r.files.empty())
        font.draw_centred(fb, ps.X(320), ps.Y(59), mp::fit_city("Mod: " + r.mod, fits), kGold, ts);
    const int first = page * kViewRows * kViewColumns;
    for (int i = 0; i < kViewRows * kViewColumns && first + i < static_cast<int>(lines.size()); ++i)
        font.draw(fb, ps.X(52 + 276 * (i / kViewRows)), ps.Y(kViewY + kViewPitch * (i % kViewRows)),
                  mp::fit_city(lines[static_cast<std::size_t>(first + i)], fits), kWhite, ts);
}

}  // namespace goc::game::ui
