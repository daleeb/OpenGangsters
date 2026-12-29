#include "game/mp/mp_front.h"

#include <algorithm>
#include <random>

namespace goc::game::mp {

bool MpFront::ready(std::string& error) {
    if (game_) return true;
    auto t = set_.transport ? set_.transport() : nullptr;
    if (!t) {
        error = "This copy of the game has no multiplayer.";
        return false;
    }
    Compat c = set_.compat ? set_.compat() : Compat{};
    build_ = c.build;
    game_ = std::make_unique<MpGame>(std::move(t), std::move(c));
    game_->set_wait_step(wait_step_);
    game_->set_save_dir(set_.saves);
    return true;
}

void MpFront::browse(bool on) {
    if (on == browsing_) return;
    browsing_ = on;
    if (on) finder_.open(set_.this_pc_only, set_.lan_port);
    else finder_.close();
}

bool MpFront::host(const std::string& session_name, const PlayerInfo& me, const MatchRules& rules,
                   std::string& error) {
    if (!ready(error) || !game_->host(host_settings(), me, rules, error)) return false;
    // B47: a name the lobby would see nothing of (online_room.cpp, utf8) is no name.
    const bool blank = std::none_of(session_name.begin(), session_name.end(), [](char ch) {
        const auto c = static_cast<unsigned char>(ch);
        return c > 0x20 && (c < 0x7F || c > 0xA0) && c != 0xAD;
    });
    hosting(blank ? me.name + "'s game" : session_name);
    return true;
}

std::vector<SavedMatch> MpFront::saved_matches() const {
    return set_.saves.empty() ? std::vector<SavedMatch>{} : list_match_saves(set_.saves);
}

bool MpFront::host_saved(const SavedMatch& m, std::string& error) {
    if (!ready(error)) return false;
    auto s = read_match_save(m.file);
    if (!s) {
        error = "This saved match is damaged.";
        return false;
    }
    const std::string name = s->names[s->seat] + "'s saved game";
    if (!game_->host_saved(host_settings(), std::move(*s), error)) return false;
    hosting(name);
    return true;
}

net::NetSession::HostSettings MpFront::host_settings() const {
    net::NetSession::HostSettings s;
    s.port = set_.port;
    // More than the seats: a player who comes back while his old connection has not been missed yet
    // must be heard. The game itself refuses whoever has no seat.
    s.max_guests = static_cast<int>(kMaxSeats) + 1;
    s.this_pc_only = set_.this_pc_only;
    return s;
}

void MpFront::hosting(const std::string& session_name) {
    session_name_ = session_name;
    address_ = set_.this_pc_only ? "127.0.0.1" : net::lan_address();
    std::random_device rd;
    id_ = (std::uint64_t{rd()} << 32) | rd();
    beacon_open_ = beacon_.open(set_.this_pc_only, set_.lan_port);
}

bool MpFront::join(const std::string& address, const PlayerInfo& me, std::string& error) {
    if (!ready(error)) return false;
    std::string a;
    for (const char c : address)
        if (c != ' ') a.push_back(c);
    // One colon at most: an address of the old kind, whose port may be left out.
    if (!a.empty() && std::count(a.begin(), a.end(), ':') == 0) a += ":" + std::to_string(net::kDefaultPort);
    return game_->join(a, me, error);
}

bool MpFront::join_online(const std::string& room, const std::string& code, const PlayerInfo& me,
                          std::string& error) {
    if (!ready(error)) return false;
    // The transport calls; its first signal makes the room ask for a ticket.
    if (!game_->join(std::string{net::kThroughLobby} + (code.empty() ? room : '#' + code), me, error)) return false;
    room_.enter(room, code);
    return true;
}

RoomFacts MpFront::facts() const {
    RoomFacts f;
    f.listed = reach_ == Reach::listed;
    f.started = game_->phase() != MpGame::Phase::lobby;
    f.locked = game_->locked();
    f.map = listed_city(game_->lobby().rules);
    f.planning_seconds = game_->lobby().rules.planning_seconds;
    f.players = f.seats = 0;
    for (const LobbySeat& s : game_->lobby().seats) {
        if (s.kind == SeatKind::human) ++f.players;
        if (s.kind != SeatKind::ai) ++f.seats;
    }
    f.players = std::max(f.players, 1);
    f.seats = std::max({f.seats, f.players, 2});
    return f;
}

void MpFront::set_reach(Reach r) {
    if (r == reach_ || !game_ || !game_->is_host() || game_->phase() != MpGame::Phase::lobby) return;
    const bool was = reach_ != Reach::off;
    reach_ = r;
    if (r == Reach::off) {
        room_.close();
    } else if (!was) {
        room_.host(session_name_, build_, facts());
        if (r == Reach::by_code) room_.want_code(true);
    } else if (r == Reach::by_code && room_.code().empty()) {
        room_.want_code(true);
    }
}

void MpFront::leave() {
    room_.close();
    reach_ = Reach::off;
    if (game_) game_->leave();
    beacon_.close();
    beacon_open_ = false;
}

void MpFront::quit() {
    leave();
    room_.finish(1000);
}

void MpFront::update(std::uint64_t now_ms) {
    finder_.update(now_ms);
    online_.update(now_ms);
    if (!game_) return;
    game_->update(now_ms);
    using Phase = MpGame::Phase;
    const Phase phase = game_->phase();
    if (phase == Phase::idle && (reach_ != Reach::off || was_ != Phase::idle)) {
        room_.close();                       // stops advertising, whatever ended the game
        reach_ = Reach::off;
    }
    was_ = phase;
    if (reach_ != Reach::off) {
        room_.change(facts());
        room_.expect_calls(game_->missing().lost != 0);
    }
    room_.coming_back(phase == Phase::reconnecting);
    room_.update(now_ms, game_->link(), phase == Phase::joining || phase == Phase::reconnecting);
    if (std::string p = room_.take_problem(); !p.empty() && phase == Phase::joining) {
        leave();
        notice_ = std::move(p);
    }
    if (!beacon_open_) return;
    if (game_->phase() == MpGame::Phase::idle) {
        beacon_.close();
        beacon_open_ = false;
        return;
    }
    net::LanGame g;
    g.id = id_;
    g.name = session_name_;
    g.version = build_;
    g.city = listed_city(game_->lobby().rules);
    g.started = game_->phase() != MpGame::Phase::lobby;
    for (const LobbySeat& s : game_->lobby().seats) {
        if (s.kind == SeatKind::human) ++g.players;
        if (s.kind != SeatKind::ai) ++g.seats;
    }
    beacon_.set(g, game_->port());
    beacon_.update(now_ms);
}

std::string MpFront::own_address() const {
    if (address_.empty() || !game_) return address_;
    return game_->port() == net::kDefaultPort ? address_ : address_ + ":" + std::to_string(game_->port());
}

void choose_city(MatchRules& rules, const CityChoice& c) {
    rules.city = c.city;
    rules.city_name = c.name;
    if (c.city == "new:") rules.city += std::to_string(std::random_device{}() % 899999999u + 100000000u);
}

std::size_t city_choice(const std::vector<CityChoice>& all, const MatchRules& rules) {
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].city == rules.city || (all[i].city == "new:" && rules.new_city())) return i;
    return 0;
}

}  // namespace goc::game::mp
