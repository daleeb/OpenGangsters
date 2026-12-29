#include "game/mp/mp_game.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/command_log.h"
#include "util/path_text.h"

namespace goc::game::mp {

namespace {

std::uint64_t fresh_id() {
    std::random_device rd;
    const std::uint64_t id = (std::uint64_t{rd()} << 32) | rd();
    return id ? id : 1;
}

std::string clean_name(std::string s, const char* fallback) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > kNameMax) s.resize(kNameMax);
    return s.empty() ? fallback : s;
}

Loaded describe(const core::World& w, std::uint64_t match_id) {
    Loaded l;
    l.match_id = match_id;
    l.hash = replay_state_hash(w);
    for (const auto& [name, h] : core::debug_save_section_hashes(w)) l.sections.push_back(h);
    return l;
}

// The first part of the city that differs, for the log: hdr_meta is not part of the comparison.
std::string first_difference(const core::World& w, const Loaded& theirs) {
    const auto mine = core::debug_save_section_hashes(w);
    if (mine.size() != theirs.sections.size()) return "layout";
    for (std::size_t i = 0; i < mine.size(); ++i)
        if (mine[i].first != "hdr_meta" && mine[i].second != theirs.sections[i]) return mine[i].first;
    return "none";
}

}  // namespace

MpGame::MpGame(std::unique_ptr<net::Transport> transport, Compat compat)
    : net_(std::move(transport)), compat_(std::move(compat)) {}

MpGame::~MpGame() {
    scene_.clear();   // the city may be gone already: nothing is saved
    leave();
}

// ---- coming and going ---------------------------------------------------------------------------

bool MpGame::host(const net::NetSession::HostSettings& settings, const PlayerInfo& me,
                  const MatchRules& rules, std::string& error) {
    if (phase_ != Phase::idle) {
        error = "Leave the current game first.";
        return false;
    }
    if (!rules.valid()) {
        error = "These game settings cannot be used.";
        return false;
    }
    if (!net_.host(settings, error)) return false;
    host_ = true;
    port_ = settings.port;
    phase_ = Phase::lobby;
    me_ = me;
    lobby_ = {};
    lobby_.rules = rules;
    lobby_.seats.resize(kMaxSeats);
    for (std::size_t g = 0; g < kMaxSeats; ++g) lobby_.seats[g].colour = static_cast<std::int32_t>(g);
    LobbySeat& s = lobby_.seats[0];
    s.kind = SeatKind::human;
    s.host = true;
    s.name = clean_name(me.name, "Host");
    s.who = me.who;
    set_colour(me.colour);
    room_ = fresh_id();
    return true;
}

bool MpGame::host_saved(const net::NetSession::HostSettings& settings, MatchSave save, std::string& error) {
    if (phase_ != Phase::idle) {
        error = "Leave the current game first.";
        return false;
    }
    if (save.rules != compat_.rules || save.build != compat_.build) {
        error = "This match was saved by another version of the game (" + save.build + ").";
        return false;
    }
    if (save.city.empty() || !((save.playing >> save.seat) & 1)) {
        error = "This saved match cannot be opened.";
        return false;
    }
    if (!net_.host(settings, error)) return false;
    host_ = true;
    port_ = settings.port;
    phase_ = Phase::lobby;
    room_ = fresh_id();
    me_ = {save.names[save.seat], save.setup.seats[save.seat].who, save.setup.seats[save.seat].colour, {}};
    lobby_ = {};
    lobby_.rules = save.setup.rules;
    lobby_.saved_week = save.at.week + 1;
    lobby_.your_seat = save.seat;
    lobby_.seats.resize(kMaxSeats);
    for (std::size_t g = 0; g < kMaxSeats; ++g) {
        const SeatSetup& was = save.setup.seats[g];
        const bool plays = was.human && ((save.playing >> g) & 1);
        lobby_.seats[g] = {g == save.seat ? SeatKind::human : plays ? SeatKind::away : SeatKind::ai,
                           was.human ? save.names[g] : std::string{}, was.who, was.colour, false, g == save.seat};
    }
    proofs_ = save.proofs;
    my_key_ = save.key;
    saved_ = std::move(save);
    return true;
}

void MpGame::set_password(std::string password) {
    locked_ = false;
    if (password.empty()) return;
    // Without a key nobody could come in, which is the safe way to fail.
    locked_ = true;
    if (!net::random_bytes(salt_) || !net::pbkdf2_sha256(password, salt_, net::kPasswordRounds, derived_))
        (void)net::random_bytes(derived_);
    net::forget(password);
}

bool MpGame::join(const std::string& address, const PlayerInfo& me, std::string& error) {
    if (phase_ != Phase::idle) {
        error = "Leave the current game first.";
        return false;
    }
    if (!net_.join(address, error)) return false;
    address_ = address;
    host_ = false;
    phase_ = Phase::joining;
    me_ = me;
    lobby_ = {};
    return true;
}

void MpGame::leave() {
    if (phase_ == Phase::idle) return;
    net_.leave();
    end({});
}

void MpGame::end(const std::string& notice) {
    // Whoever stops while he plans finds his plans again. A city known to differ is not worth keeping.
    if (match_ && world_ && world_->planning() && match_->stopped().empty() && differing_.empty() &&
        (phase_ == Phase::playing || phase_ == Phase::reconnecting))
        save_match();
    match_.reset();   // gives the UI's verbs back before anything else runs
    guests_.clear();
    chat_.clear();
    host_peer_ = 0;
    held_.clear();
    setup_.reset();
    saved_.reset();
    copy_.reset();
    incoming_.reset();
    packed_.clear();
    early_.clear();
    differing_.clear();
    scene_.clear();
    net::forget(my_key_);
    net::forget(derived_);
    net::forget(me_.password);
    proofs_ = {};
    building_ = {};
    mod_files_.clear();
    mod_block_.clear();
    mod_stamp_ = 0;
    mod_size_ = 0;
    locked_ = in_match_ = over_ = false;
    missing_ = {};
    missing_until_ = missing_sent_ = give_up_at_ = 0;
    repairs_ = {};
    repairs_made_ = 0;
    world_ = nullptr;
    cmd_ = nullptr;
    phase_ = Phase::idle;
    host_ = false;
    if (!notice.empty()) notice_ = notice;
}

net::PeerId MpGame::peer_of(int seat) const {
    for (const auto& [peer, g] : guests_)
        if (g.seat == seat) return peer;
    return 0;
}

int MpGame::humans() const {
    return static_cast<int>(std::count_if(lobby_.seats.begin(), lobby_.seats.end(),
                                          [](const LobbySeat& s) { return s.kind == SeatKind::human; }));
}

void MpGame::update(std::uint64_t now_ms) {
    now_ = now_ms;
    if (phase_ == Phase::idle) return;
    for (net::NetEvent& e : std::exchange(held_, {}))
        if (phase_ != Phase::idle) on_event(e);
    if (phase_ == Phase::idle) return;
    net_.update(now_ms);
    for (net::NetEvent& e : net_.take_events())
        if (phase_ != Phase::idle) on_event(e);
    if (phase_ == Phase::idle) return;
    if (host_) {
        std::vector<net::PeerId> silent;
        for (const auto& [peer, g] : guests_)
            if (g.seat < 0 && now_ms >= g.hello_by) silent.push_back(peer);
        for (const net::PeerId p : silent) drop(p, net::EndReason::bad_data);
        if (phase_ == Phase::building && now_ms >= build_by_)
            fail_start("A player took too long to open the city.");
    }
    if (phase_ == Phase::reconnecting) {
        if (now_ >= give_up_at_) {
            net_.leave();
            const auto s = save_dir_.empty() ? std::nullopt : newest_match_save(save_dir_, building_.match_id, true);
            return end("The connection to the host was lost." +
                       (s ? "\nYou can open it again: Saved Matches, week " + std::to_string(s->at.week + 1) + "."
                          : std::string{}));
        }
        std::string why;
        if (net_.state() == net::NetSession::State::idle && now_ >= call_at_) {
            call_at_ = now_ + kCallAgainMs;
            (void)net_.join(address_, why);
        }
        return;
    }
    if (!match_ || phase_ != Phase::playing) return;
    match_->update(now_ms);
    if (host_) {
        const std::uint8_t differ = match_->take_differing();
        for (auto& [peer, g] : guests_) {
            if (g.seat < 0 || !((differ >> g.seat) & 1)) continue;
            g.copy = Guest::Copy::wanted;
            g.back = false;
            if (scene_.empty() || ++repairs_[static_cast<std::size_t>(g.seat)] > kMaxRepairs)
                match_->halt_differing();
        }
        serve_copies();
        tell_missing(false);
    }
    if (!over_ && world_->outcome() != core::Outcome::None) {
        over_ = true;                      // there is nothing to go on with
        if (!save_dir_.empty()) remove_match_saves(save_dir_, building_.match_id);
    }
    // The week that is over must not be lost if everybody stops here.
    if (world_->planning() && world_->week() != saved_week_) save_match();
    const std::uint8_t playing = match_->week_status().playing;
    for (std::size_t s = 0; !host_ && s < lobby_.seats.size(); ++s)
        if (((playing_ & ~playing) >> s) & 1) notice_ = lobby_.seats[s].name + " has left the match.";
    playing_ = playing;
}

void MpGame::on_event(net::NetEvent& e) {
    switch (e.kind) {
        case net::NetEvent::Kind::connected:
            if (host_) {
                Guest g;
                g.hello_by = now_ + kHelloMs;
                g.tokens_at = now_;
                (void)net::random_bytes(g.nonce);
                guests_[e.peer] = g;
                const bool going_on = phase_ == Phase::building || phase_ == Phase::playing || saved_;
                net_.send(e.peer, encode(Welcome{kProtocol, room_, locked_, salt_, g.nonce,
                                                 !going_on ? 0 : saved_ ? saved_->setup.match_id : building_.match_id}));
            } else {
                host_peer_ = e.peer;       // he speaks first
            }
            break;
        case net::NetEvent::Kind::message:
            if (host_) on_guest_message(e.peer, e.data);
            else on_host_message(e.data);
            break;
        case net::NetEvent::Kind::closed:
            if (host_) gone(e.peer, e.reason);
            else lost_host(e.reason);
            break;
    }
}

// Inside one of the player's own clicks (Match::submit): only the match's messages are taken in. An
// ending would pull the match from under the caller, so it waits for the next update.
bool MpGame::wait_a_moment(bool first) {
    if (!wait_step_ || !match_ || !held_.empty()) return false;
    const std::uint64_t t = wait_step_();
    if (first) wait_until_ = t + kAnswerMs;
    if (t >= wait_until_) return false;
    now_ = std::max(now_, t);
    net_.update(now_);
    for (net::NetEvent& e : net_.take_events()) {
        if (held_.empty() && e.kind == net::NetEvent::Kind::message &&
            (read_chat(e.data) || match_->on_message(0, e.data, now_)))
            continue;
        held_.push_back(std::move(e));
    }
    return held_.empty();
}

// ---- the host: who comes in -----------------------------------------------------------------------

void MpGame::refuse(net::PeerId peer, const std::string& why) {
    net_.send(peer, encode(Refused{why}));
    drop(peer, net::EndReason::kicked);
}

void MpGame::drop(net::PeerId peer, net::EndReason why) {
    net_.drop(peer, why);
    gone(peer, why);
}

int MpGame::free_colour(int wish) const {
    std::array<bool, 4> taken{};
    for (const LobbySeat& s : lobby_.seats)
        if (s.kind == SeatKind::human) taken[static_cast<std::size_t>(s.colour)] = true;
    if (wish >= 0 && wish < 4 && !taken[static_cast<std::size_t>(wish)]) return wish;
    for (int c = 0; c < 4; ++c)
        if (!taken[static_cast<std::size_t>(c)]) return c;
    return 0;
}

void MpGame::admit(net::PeerId peer, const Hello& h) {
    const std::string problem = compat_problem(compat_, h.compat);
    if (!problem.empty()) return refuse(peer, problem);
    // His key proves more than the room's password does.
    const int seat = claimed_seat(h);
    if (seat < 0 && !password_right(peer, h)) return;
    if (phase_ == Phase::playing && !match_->stopped().empty()) return refuse(peer, "The match has been stopped.");
    if (phase_ == Phase::playing && seat >= 0) return come_back(peer, seat);
    if (phase_ != Phase::lobby) return refuse(peer, "The match has already started.");
    if (saved_) {
        if (seat < 0) return refuse(peer, "This is a saved match, and this PC holds none of its places.");
        if (const net::PeerId old = peer_of(seat); old != 0) {   // his old connection, not noticed yet
            guests_.erase(old);
            net_.drop(old, net::EndReason::lost);
        }
        guests_[peer].seat = seat;
        LobbySeat& s = lobby_.seats[static_cast<std::size_t>(seat)];
        s.kind = SeatKind::human;
        s.ready = false;
        send_mod(peer);
        return changed(false);
    }
    for (std::size_t g = 0; g < lobby_.seats.size(); ++g) {
        LobbySeat& s = lobby_.seats[g];
        if (s.kind != SeatKind::open) continue;
        const int colour = free_colour(h.colour);
        guests_[peer].seat = static_cast<int>(g);
        s = {};
        s.kind = SeatKind::human;
        s.who = h.who;
        s.name = clean_name(h.name, "Guest");
        // Two players with one name would be told apart by nothing.
        const std::string base = s.name.substr(0, kNameMax - 4);
        for (int n = 2; std::count_if(lobby_.seats.begin(), lobby_.seats.end(), [&](const LobbySeat& o) {
                 return &o != &s && o.kind == SeatKind::human && o.name == s.name;
             }) != 0; ++n)
            s.name = base + " (" + std::to_string(n) + ")";
        s.colour = colour;
        send_mod(peer);
        changed(false);
        return;
    }
    refuse(peer, "The game is full.");
}

int MpGame::claimed_seat(const Hello& h) const {
    const std::uint64_t id = saved_ ? saved_->setup.match_id : building_.match_id;
    if (h.match_id == 0 || h.match_id != id || phase_ == Phase::idle) return -1;
    const net::Key32 p = seat_proof(h.key);
    const MatchSetup& m = saved_ ? saved_->setup : building_;
    int seat = -1;
    for (std::size_t g = 0; g < kMaxSeats && g < m.seats.size(); ++g)
        if (m.seats[g].human && static_cast<int>(g) != lobby_.your_seat && net::same_secret(p, proofs_[g]))
            seat = static_cast<int>(g);
    if (seat < 0) return -1;
    if (phase_ == Phase::playing) return (match_->week_status().playing >> seat) & 1 ? seat : -1;
    return lobby_.seats[static_cast<std::size_t>(seat)].kind == SeatKind::ai ? -1 : seat;
}

bool MpGame::password_right(net::PeerId peer, const Hello& h) {
    if (!locked_) return true;
    password_tokens_ = std::min(kPasswordBurst, password_tokens_ + static_cast<double>(now_ - password_at_) / 1000.0 / kPasswordSeconds);
    password_at_ = now_;
    std::string why;
    if (password_tokens_ < 1.0) {
        why = "Too many wrong passwords have been tried. Wait a minute.";
    } else {
        net::Key32 want{};
        if (net::password_proof(derived_, guests_[peer].nonce, room_, want) && net::same_secret(want, h.password))
            return true;
        password_tokens_ -= 1.0;
        why = h.password == net::Key32{} ? "This game asks for a password." : "That is not the password.";
    }
    net_.send(peer, encode(Refused{why, Refused::Why::password}));
    drop(peer, net::EndReason::kicked);
    return false;
}

void MpGame::gone(net::PeerId peer, net::EndReason why) {
    const auto it = guests_.find(peer);
    if (it == guests_.end()) return;
    const int seat = it->second.seat;
    guests_.erase(it);
    if (seat < 0) return;
    // B42: the others don't stand still for one who was only watching.
    const bool watched = world_ && world_->seat_out(seat);
    if (phase_ == Phase::playing && match_ && match_->stopped().empty() && !scene_.empty() && !over_ && !watched &&
        (why == net::EndReason::lost || why == net::EndReason::failed)) {
        notice_ = lobby_.seats[static_cast<std::size_t>(seat)].name + " has lost the connection.";
        match_->seat_away(seat);
        missing_until_ = now_ + kMissingMs;   // also behind another one: "go on" is about all of them
        tell_missing(true);
        return;
    }
    const std::string name = lobby_.seats[static_cast<std::size_t>(seat)].name;
    if (phase_ == Phase::building) fail_start(name + " left while the city was opening.");
    if (phase_ == Phase::playing) {
        notice_ = name + " has left the match.";
        if (match_) match_->seat_left(seat);
        tell_missing(true);
        return;
    }
    if (saved_) {
        lobby_.seats[static_cast<std::size_t>(seat)].kind = SeatKind::away;
        lobby_.seats[static_cast<std::size_t>(seat)].ready = false;
        return changed(false);
    }
    lobby_.seats[static_cast<std::size_t>(seat)] = {};
    changed(false);
}

void MpGame::changed(bool rules) {
    ++lobby_.revision;
    if (rules) {
        ++lobby_.rules_revision;
        for (LobbySeat& s : lobby_.seats) s.ready = false;
    }
    if (saved_) return send_lobby();       // its colours are the match's own
    // Colours of the seats nobody has taken fill the gaps, so the four stay different.
    std::array<bool, 4> taken{};
    for (const LobbySeat& s : lobby_.seats)
        if (s.kind == SeatKind::human) taken[static_cast<std::size_t>(s.colour)] = true;
    int next = 0;
    for (LobbySeat& s : lobby_.seats) {
        if (s.kind == SeatKind::human) continue;
        while (next < 3 && taken[static_cast<std::size_t>(next)]) ++next;
        s.colour = next++;
    }
    send_lobby();
}

void MpGame::send_lobby() {
    for (const auto& [peer, g] : guests_) {
        if (g.seat < 0) continue;
        Lobby copy = lobby_;
        copy.your_seat = static_cast<std::uint8_t>(g.seat);
        net_.send(peer, encode(copy));
    }
}

// ---- the lobby ------------------------------------------------------------------------------------

void MpGame::set_colour(int colour) {
    if (phase_ != Phase::lobby || colour < 0 || colour > 3 || lobby_.saved_week != 0) return;
    LobbySeat& me = lobby_.seats[lobby_.your_seat];
    if (!host_) {
        net_.send(host_peer_, encode(SeatRequest{lobby_.rules_revision, colour, me.ready}));
        return;
    }
    for (const LobbySeat& s : lobby_.seats)
        if (&s != &me && s.kind == SeatKind::human && s.colour == colour) return;
    me.colour = colour;
    changed(false);
}

bool MpGame::ready() const {
    return phase_ == Phase::lobby && lobby_.seats[lobby_.your_seat].ready;
}

void MpGame::set_ready(bool ready) {
    if (phase_ != Phase::lobby) return;
    if (!host_) {
        net_.send(host_peer_, encode(SeatRequest{lobby_.rules_revision, -1, ready}));
        return;
    }
    lobby_.seats[lobby_.your_seat].ready = ready;
    changed(false);
}

bool MpGame::set_rules(const MatchRules& rules) {
    if (!host_ || phase_ != Phase::lobby || saved_ || !rules.valid()) return false;
    if (rules == lobby_.rules) return true;
    const bool new_files = rules.files != lobby_.rules.files;
    lobby_.rules = rules;
    if (new_files)
        for (const auto& [peer, g] : guests_)
            if (g.seat >= 0) send_mod(peer);
    changed(true);
    return true;
}

bool MpGame::set_seat_ai(int seat, bool ai) {
    if (!host_ || phase_ != Phase::lobby || saved_ || seat < 0 || seat >= static_cast<int>(lobby_.seats.size()))
        return false;
    LobbySeat& s = lobby_.seats[static_cast<std::size_t>(seat)];
    if (s.kind == SeatKind::human) return false;
    const SeatKind kind = ai ? SeatKind::ai : SeatKind::open;
    if (s.kind == kind) return true;
    s.kind = kind;
    changed(true);
    return true;
}

bool MpGame::kick(int seat) {
    const net::PeerId peer = host_ ? peer_of(seat) : 0;
    if (peer == 0) return false;
    refuse(peer, "The host removed you from the game.");
    return true;
}

std::string MpGame::start_problem() const {
    if (!host_ || phase_ != Phase::lobby) return "Only the host can start the match.";
    // A saved match in which everybody else has given up or is beaten goes on as it did: against the computer.
    bool alone = saved_.has_value();
    for (std::size_t g = 0; alone && g < lobby_.seats.size(); ++g)
        alone = lobby_.seats[g].kind != SeatKind::away || ((saved_->out >> g) & 1);
    if (humans() < 2 && !alone) return "Waiting for another player to join.";
    // The host is ready when he starts.
    for (const LobbySeat& s : lobby_.seats)
        if (s.kind == SeatKind::human && !s.host && !s.ready) return "Waiting for " + s.name + " to be ready.";
    return {};
}

// ---- chat -------------------------------------------------------------------------------------------

void MpGame::say(std::uint8_t to, const std::string& text) {
    if (phase_ == Phase::idle || phase_ == Phase::joining) return;
    ChatSay s{to, text.substr(0, kMaxChatBytes)};
    if (host_) relay(lobby_.your_seat, s);
    else net_.send(host_peer_, encode(s));
}

void MpGame::relay(int from, const ChatSay& s) {
    ChatLine l{static_cast<std::uint8_t>(from), s.to, {}};
    for (const char c : s.text)
        if (static_cast<unsigned char>(c) >= 32 && static_cast<unsigned char>(c) < 127) l.text += c;
    if (l.text.find_first_not_of(' ') == std::string::npos || s.to == from) return;
    const auto wire = encode(l);
    for (const auto& [peer, g] : guests_)
        if (g.seat >= 0 && (s.to == kChatAll || g.seat == s.to || g.seat == from)) net_.send(peer, wire);
    const int me = lobby_.your_seat;
    if (s.to == kChatAll || s.to == me || from == me) {
        if (chat_.size() >= 64) chat_.erase(chat_.begin());      // a page that does not show chat takes none
        chat_.push_back(std::move(l));
    }
}

bool MpGame::read_chat(std::span<const std::uint8_t> m) {
    ChatLine l;
    if (m.empty() || static_cast<Msg>(m[0]) != Msg::chat || !decode(m, l)) return false;
    if (chat_.size() < 64) chat_.push_back(std::move(l));
    return true;
}

// ---- building the city ------------------------------------------------------------------------------

bool MpGame::start() {
    if (!start_problem().empty()) return false;
    if (!saved_) {
        // A custom city may have fewer gangs than places in the lobby: nobody can sit above the last one.
        const int gangs = std::max(custom_gangs(lobby_.rules), humans());
        bool moved = false;
        for (int s = gangs; s < static_cast<int>(lobby_.seats.size()); ++s) {
            LobbySeat& from = lobby_.seats[static_cast<std::size_t>(s)];
            if (from.kind != SeatKind::human) continue;
            int to = 0;
            while (lobby_.seats[static_cast<std::size_t>(to)].kind == SeatKind::human) ++to;
            const net::PeerId peer = peer_of(s);
            std::swap(from, lobby_.seats[static_cast<std::size_t>(to)]);
            if (peer != 0) guests_[peer].seat = to;
            moved = true;
        }
        if (moved) changed(false);   // each learns his new place before the city is named
    }
    building_ = {};
    copy_.reset();
    std::vector<std::uint8_t> packed;
    if (saved_) {
        building_ = saved_->setup;
        copy_ = CityCopy{saved_->at, saved_->city};
        packed = squeeze(copy_->bytes);
    } else {
        building_.match_id = fresh_id();
        building_.career_stamp = static_cast<std::uint32_t>(fresh_id()) | 1u;
        building_.rules = lobby_.rules;
        for (const LobbySeat& s : lobby_.seats)
            building_.seats.push_back({s.kind == SeatKind::human, s.who, s.colour});
    }
    // New keys for everybody, the old ones of a saved match included.
    std::array<net::Key16, kMaxSeats> keys{};
    for (std::size_t g = 0; g < kMaxSeats; ++g) {
        proofs_[g] = {};
        if (building_.seats[g].human && net::random_bytes(keys[g])) proofs_[g] = seat_proof(keys[g]);
    }
    my_key_ = keys[lobby_.your_seat];
    phase_ = Phase::building;
    build_by_ = now_ + (saved_ ? kRestoreMs : kBuildMs);
    mine_ = {};
    for (auto& [peer, g] : guests_) {
        g.loaded = false;
        if (g.seat < 0) continue;
        net_.send(peer, encode(SeatKey{building_.match_id, keys[static_cast<std::size_t>(g.seat)], proofs_}));
        if (copy_) (void)send_copy(peer, Restore::Why::saved, *copy_, packed);
        else net_.send(peer, encode(building_));
    }
    for (net::Key16& k : keys) net::forget(k);
    setup_ = building_;
    return true;
}

std::optional<MatchSetup> MpGame::take_setup() {
    if (setup_) match_.reset();
    return std::exchange(setup_, std::nullopt);
}

void MpGame::city_built(core::World& world, SimCommands& cmd, const std::string& scene) {
    if (phase_ != Phase::building) return;
    world_ = &world;
    cmd_ = &cmd;
    scene_ = scene;
    mine_ = describe(world, building_.match_id);
    if (!differing_.empty()) {
        std::string parts;
        const auto now = core::debug_save_section_hashes(world);
        for (std::size_t i = 0; i < now.size() && i < differing_.size(); ++i)
            if (now[i] != differing_[i] && now[i].first != "hdr_meta") parts += " " + now[i].first;
        std::printf("[mp] repaired: this PC's city differed in%s\n", parts.empty() ? " nothing" : parts.c_str());
        differing_.clear();
    }
    if (copy_) {
        if (mine_.hash != copy_->at.hash) {
            std::printf("[mp] the copied city came out as %016llx, not %016llx\n",
                        static_cast<unsigned long long>(mine_.hash), static_cast<unsigned long long>(copy_->at.hash));
            if (host_) return fail_start("The saved match could not be restored.");
        }
        if (!host_) {
            // It takes in the stream at once and stands still until the host says Go.
            make_match(world, cmd);
            match_->resume(copy_->at, false);
            match_->freeze(true);
            for (const auto& m : std::exchange(early_, {})) {
                if (match_->on_message(0, m, now_)) continue;
                std::printf("[mp] kept message %d makes no sense behind the copied city\n", m.empty() ? -1 : static_cast<int>(m[0]));
                net_.leave();
                return end("The host sent something this game does not understand.");
            }
        }
    }
    if (host_) check_loaded();
    else net_.send(host_peer_, encode(mine_));
}

void MpGame::city_failed(const std::string& why) {
    if (phase_ != Phase::building) return;
    if (host_) {
        fail_start(why);
        return;
    }
    Loaded l;
    l.match_id = building_.match_id;
    l.error = why.empty() ? "the city could not be opened" : why;
    net_.send(host_peer_, encode(l));
}

void MpGame::check_loaded() {
    if (phase_ != Phase::building || world_ == nullptr) return;
    for (const auto& [peer, g] : guests_) {
        if (g.seat < 0) continue;
        if (!g.loaded) return;
        const std::string& name = lobby_.seats[static_cast<std::size_t>(g.seat)].name;
        if (!g.answer.error.empty()) {
            fail_start(name + ": " + g.answer.error);
            return;
        }
        if (g.answer.hash != mine_.hash) {
            std::printf("[mp] start refused: %s's city differs in '%s'\n", name.c_str(),
                        first_difference(*world_, g.answer).c_str());
            fail_start(name + "'s city came out different from the host's, so the match cannot start.");
            return;
        }
    }
    for (const auto& [peer, g] : guests_)
        if (g.seat >= 0) net_.send(peer, encode(Go{building_.match_id}));
    begin_match(*world_, *cmd_);
}

void MpGame::fail_start(const std::string& why) {
    if (phase_ != Phase::building) return;
    setup_.reset();
    world_ = nullptr;
    cmd_ = nullptr;
    match_.reset();
    copy_.reset();
    incoming_.reset();
    early_.clear();
    phase_ = Phase::lobby;
    notice_ = why;
    if (!host_) return;
    // Whoever has to come in again has only the key in his file: the new ones were never saved.
    if (saved_) proofs_ = saved_->proofs;
    for (const auto& [peer, g] : guests_)
        if (g.seat >= 0) net_.send(peer, encode(StartFailed{why}));
    changed(true);
}

std::uint8_t MpGame::present() const {
    std::uint8_t m = 0;
    for (std::size_t g = 0; g < lobby_.seats.size(); ++g)
        if (lobby_.seats[g].kind == SeatKind::human) m = static_cast<std::uint8_t>(m | (1u << g));
    return m;
}

void MpGame::make_match(core::World& w, SimCommands& c) {
    match_ = std::make_unique<Match>(w, c, seat(), host_, present(),
                                     [this](int to, std::vector<std::uint8_t> m) {
                                         const net::PeerId peer = host_ ? peer_of(to) : host_peer_;
                                         if (peer != 0) net_.send(peer, m);
                                     });
    match_->set_rules(building_.rules);
    match_->set_before_begin([this] { save_match(); });
    if (!host_) match_->set_pump([this](bool first) { return wait_a_moment(first); });
}

void MpGame::begin_match(core::World& w, SimCommands& c) {
    if (!match_) make_match(w, c);
    match_->freeze(false);
    phase_ = Phase::playing;
    in_match_ = true;
    playing_ = match_->week_status().playing;
    if (host_ && copy_) {
        match_->resume(copy_->at, true);
        // Whoever is not here gives up, on every PC at the same place in the stream.
        for (int g = 0; g < static_cast<int>(kMaxSeats); ++g)
            if (building_.seats[static_cast<std::size_t>(g)].human && !((playing_ >> g) & 1)) match_->concede(g);
    }
    save_match();
    copy_.reset();
    saved_.reset();
}

// ---- the match on disk ------------------------------------------------------------------------

void MpGame::save_match() {
    if (world_) saved_week_ = world_->week();
    if (save_dir_.empty() || scene_.empty() || !match_ || !world_ || world_->outcome() != core::Outcome::None) return;
    CityCopy c;
    std::string why = "The match could not be saved: is the disk full?";
    if (copy_city(c)) {
        MatchSave s;
        s.build = compat_.build;
        s.rules = compat_.rules;
        s.saved_at = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
        s.setup = building_;
        for (std::size_t g = 0; g < kMaxSeats && g < lobby_.seats.size(); ++g)
            if (building_.seats[g].human) s.names[g] = lobby_.seats[g].name;
        s.proofs = proofs_;
        s.seat = lobby_.your_seat;
        s.key = my_key_;
        s.playing = match_->week_status().playing;
        for (std::size_t g = 0; g < kMaxSeats; ++g)
            if (world_->seat_out(static_cast<int>(g))) s.out = static_cast<std::uint8_t>(s.out | (1u << g));
        s.at = std::move(c.at);
        s.city = std::move(c.bytes);
        if (write_match_save(save_dir_, s, why)) return;
    }
    std::printf("[mp] %s\n", why.c_str());
    notice_ = why;
}

bool MpGame::copy_city(CityCopy& out) {
    std::error_code ec;
    std::filesystem::path dir = save_dir_;
    if (dir.empty()) dir = std::filesystem::temp_directory_path(ec);
    std::filesystem::create_directories(dir, ec);
    char name[48];
    std::snprintf(name, sizeof name, "city-%016llx-%d.tmp", static_cast<unsigned long long>(building_.match_id), seat());
    const auto file = dir / name;
    const bool ok = core::save_world_state(*world_, scene_, util::path_text(file)) && read_file(file, out.bytes);
    std::filesystem::remove(file, ec);
    out.at = match_->checkpoint();
    out.at.scene = scene_;
    out.at.hash = replay_state_hash(*world_);
    return ok;
}

// ---- a player is given the host's city ------------------------------------------------

bool MpGame::send_copy(net::PeerId peer, Restore::Why why, const CityCopy& c, const std::vector<std::uint8_t>& packed) {
    bool ok = net_.send(peer, encode(Restore{why, building_, c.at, static_cast<std::uint32_t>(c.bytes.size()),
                                             static_cast<std::uint32_t>(packed.size())}));
    for (std::size_t at = 0; ok && at < packed.size(); at += kPartBytes) {
        const std::size_t n = std::min(kPartBytes, packed.size() - at);
        const auto b = packed.begin() + static_cast<std::ptrdiff_t>(at);
        ok = net_.send(peer, encode(RestorePart{static_cast<std::uint32_t>(at), {b, b + static_cast<std::ptrdiff_t>(n)}}));
    }
    return ok;
}

void MpGame::come_back(net::PeerId peer, int seat) {
    if (const net::PeerId old = peer_of(seat); old != 0) {   // the host had not noticed yet that it broke
        guests_.erase(old);
        net_.drop(old, net::EndReason::lost);
    }
    Guest& g = guests_[peer];
    g.seat = seat;
    g.copy = Guest::Copy::wanted;
    g.back = true;
    notice_ = lobby_.seats[static_cast<std::size_t>(seat)].name + " is back.";
    match_->seat_away(seat);
    send_mod(peer);
    Lobby copy = lobby_;
    copy.your_seat = static_cast<std::uint8_t>(seat);
    net_.send(peer, encode(copy));
    tell_missing(true);
}

void MpGame::serve_copies() {
    std::vector<net::PeerId> late;
    bool wanted = false;
    for (const auto& [peer, g] : guests_) {
        if (g.copy == Guest::Copy::sent && now_ >= g.copy_by) late.push_back(peer);
        wanted = wanted || g.copy == Guest::Copy::wanted;
    }
    for (const net::PeerId p : late) drop(p, net::EndReason::lost);
    if (!wanted || !match_->stopped().empty() || !match_->still()) return;
    CityCopy c;
    const bool ok = copy_city(c);
    const auto packed = squeeze(c.bytes);
    std::vector<net::PeerId> broken;
    for (auto& [peer, g] : guests_) {
        if (g.copy != Guest::Copy::wanted) continue;
        if (!ok || !send_copy(peer, g.back ? Restore::Why::came_back : Restore::Why::differed, c, packed)) {
            broken.push_back(peer);
            continue;
        }
        g.copy = Guest::Copy::sent;
        g.copy_by = now_ + kRestoreMs;
        g.answer.hash = c.at.hash;         // what his must come out as
        match_->seat_copied(g.seat);
        ++repairs_made_;
        std::printf("[mp] the city goes to gang %d: week %u tick %llu, %zu bytes\n", g.seat, c.at.week,
                    static_cast<unsigned long long>(c.at.tick), packed.size());
    }
    for (const net::PeerId p : broken) drop(p, net::EndReason::lost);
    tell_missing(true);
}

void MpGame::copy_failed(net::PeerId peer, int seat, const std::string& why) {
    std::printf("[mp] gang %d could not go on from the copy: %s\n", seat, why.c_str());
    if (++repairs_[static_cast<std::size_t>(seat)] > kMaxRepairs) return match_->halt_differing();
    match_->seat_away(seat);
    guests_[peer].copy = Guest::Copy::wanted;
}

void MpGame::tell_missing(bool now) {
    if (!match_) return;
    Missing m;
    const std::uint8_t away = match_->away();
    for (const auto& [peer, g] : guests_)
        if (g.seat >= 0 && g.copy != Guest::Copy::none) m.copying = static_cast<std::uint8_t>(m.copying | (1u << g.seat));
    m.lost = static_cast<std::uint8_t>(away & ~m.copying);
    now = now || m.lost != missing_.lost || m.copying != missing_.copying;
    if (!now && (away == 0 || now_ - missing_sent_ < 5000)) return;
    missing_ = m;
    missing_.left_ms = m.lost != 0 ? missing_left() : 0;
    missing_sent_ = now_;
    for (const auto& [peer, g] : guests_)
        if (g.seat >= 0 && g.copy == Guest::Copy::none) net_.send(peer, encode(missing_));
}

void MpGame::go_on() {
    if (!may_go_on()) return;
    const std::uint8_t lost = missing_.lost;
    for (int g = 0; g < static_cast<int>(kMaxSeats); ++g) {
        if (!((lost >> g) & 1)) continue;
        notice_ = lobby_.seats[static_cast<std::size_t>(g)].name + " did not come back.";
        match_->seat_left(g);
    }
    tell_missing(true);
}

void MpGame::wait_longer() {
    if (!host_ || missing_.lost == 0) return;
    missing_until_ = now_ + kMissingMs;
    tell_missing(true);
}

// The guest's side.

void MpGame::lost_host(net::EndReason why) {
    host_peer_ = 0;
    if (phase_ == Phase::reconnecting) return;   // the next call follows
    if (in_match_ && !scene_.empty() && !over_ && (why == net::EndReason::lost || why == net::EndReason::failed)) {
        std::printf("[mp] the connection to the host broke: calling again\n");
        if (match_) match_->freeze(true);
        setup_.reset();
        incoming_.reset();
        packed_.clear();
        early_.clear();
        phase_ = Phase::reconnecting;
        give_up_at_ = now_ + kCallMs;
        call_at_ = now_;
        return;
    }
    end(notice_.empty() ? net::end_reason_text(why) : notice_);
}

void MpGame::say_hello(const Welcome& w) {
    Hello h{compat_, clean_name(me_.name, "Guest"), me_.who, me_.colour, {}, 0, {}};
    if (w.match_id != 0) {
        // The key of a match this PC was in: in memory, or in its last save.
        if (!in_match_ || w.match_id != building_.match_id) {
            if (auto s = save_dir_.empty() ? std::nullopt : newest_match_save(save_dir_, w.match_id, true)) {
                my_key_ = s->key;
                proofs_ = s->proofs;
                h.match_id = w.match_id;
            }
        } else {
            h.match_id = w.match_id;
        }
        if (h.match_id != 0) h.key = my_key_;
    }
    if (w.locked && h.match_id == 0 && !me_.password.empty()) {
        net::Key32 d{};
        if (!net::pbkdf2_sha256(me_.password, w.salt, net::kPasswordRounds, d) ||
            !net::password_proof(d, w.nonce, w.room, h.password))
            h.password = {};
        net::forget(d);
    }
    net::forget(me_.password);
    net_.send(host_peer_, encode(h));
}

void MpGame::on_restore(Restore r) {
    early_.clear();
    setup_.reset();
    copy_.reset();
    packed_.clear();
    packed_.reserve(r.packed);
    if (r.why == Restore::Why::differed && match_ && world_) keep_differing_city();
    if (match_) match_->freeze(true);
    building_ = r.setup;
    phase_ = Phase::building;
    incoming_ = std::move(r);
}

bool MpGame::on_restore_part(RestorePart p) {
    if (!incoming_ || p.at != packed_.size() || p.bytes.empty() || p.bytes.size() > incoming_->packed - packed_.size())
        return false;
    packed_.insert(packed_.end(), p.bytes.begin(), p.bytes.end());
    if (packed_.size() < incoming_->packed) return true;
    CityCopy c{incoming_->at, {}};
    if (!unsqueeze(packed_, incoming_->size, c.bytes)) return false;
    copy_ = std::move(c);
    setup_ = building_;
    incoming_.reset();
    packed_.clear();
    return true;
}

// The mod's files travel once, ahead of the first message whose rules name them: a lobby can
// change often and a message has a largest size.
void MpGame::send_mod(net::PeerId peer) {
    if (lobby_.rules.files.empty()) return;
    const std::vector<std::uint8_t> block = pack_mod(lobby_.rules.files);
    for (std::size_t at = 0; at < block.size(); at += kPartBytes) {
        const std::size_t n = std::min(kPartBytes, block.size() - at);
        const auto b = block.begin() + static_cast<std::ptrdiff_t>(at);
        if (!net_.send(peer, encode(ModPart{static_cast<std::uint32_t>(block.size()), static_cast<std::uint32_t>(at),
                                            {b, b + static_cast<std::ptrdiff_t>(n)}})))
            return;   // the lobby that follows names files he has not got, and he leaves
    }
}

bool MpGame::on_mod_part(ModPart p) {
    if (p.at == 0) {
        mod_block_.clear();
        mod_size_ = p.size;
    }
    if (p.size != mod_size_ || p.at != mod_block_.size()) return false;
    mod_block_.insert(mod_block_.end(), p.bytes.begin(), p.bytes.end());
    if (mod_block_.size() < mod_size_) return true;
    std::vector<core::ModFile> files;
    const bool ok = unpack_mod(mod_block_, files);
    mod_block_.clear();
    mod_size_ = 0;
    if (!ok) return false;
    mod_stamp_ = mod_stamp(files);
    mod_files_ = std::move(files);
    return true;
}

bool MpGame::take_mod(MatchRules& rules) const {
    if (rules.files_wanted == 0) return true;
    if (rules.files_wanted != mod_stamp_) return false;
    rules.files = mod_files_;
    rules.files_wanted = 0;
    return rules.custom_valid();
}

// For whoever looks for the cause: what this PC had in place of the host's city.
void MpGame::keep_differing_city() {
    differing_ = core::debug_save_section_hashes(*world_);
    if (save_dir_.empty()) return;
    char name[64];
    std::snprintf(name, sizeof name, "differed-%016llx-week%u.sav", static_cast<unsigned long long>(building_.match_id),
                  world_->week());
    (void)core::save_world_state(*world_, scene_, util::path_text(save_dir_ / name));
    std::printf("[mp] this PC's city differed from the host's; kept as %s\n", name);
}

// ---- messages ------------------------------------------------------------------------------------

void MpGame::on_guest_message(net::PeerId peer, std::span<const std::uint8_t> m) {
    const auto it = guests_.find(peer);
    if (it == guests_.end()) return;   // dropped earlier in this frame
    Guest& g = it->second;
    g.tokens = std::min(kMessageBurst,
                        g.tokens + kMessagesPerSecond * static_cast<double>(now_ - g.tokens_at) / 1000.0);
    g.tokens_at = now_;
    if (g.tokens < 1.0 || m.empty()) return drop(peer, net::EndReason::bad_data);
    g.tokens -= 1.0;
    const Msg id = static_cast<Msg>(m[0]);
    if (g.seat < 0) {   // nothing but a Hello until he has a seat
        Hello h;
        if (id != Msg::hello || !decode(m, h)) return drop(peer, net::EndReason::bad_data);
        return admit(peer, h);
    }
    switch (id) {
        case Msg::seat_request: {
            SeatRequest r;
            if (!decode(m, r) || r.colour > 3) return drop(peer, net::EndReason::bad_data);
            if (phase_ != Phase::lobby) return;   // sent before he saw the start
            LobbySeat& s = lobby_.seats[static_cast<std::size_t>(g.seat)];
            if (!saved_ && r.colour >= 0 && std::none_of(lobby_.seats.begin(), lobby_.seats.end(), [&](const LobbySeat& o) {
                    return &o != &s && o.kind == SeatKind::human && o.colour == r.colour;
                }))
                s.colour = r.colour;
            // A colour click can echo stale readiness while the previous click is on its way.
            if (r.colour == -1 && r.rules_revision == lobby_.rules_revision) s.ready = r.ready;
            changed(false);
            return;
        }
        case Msg::chat_say: {
            ChatSay s;
            if (!decode(m, s)) return drop(peer, net::EndReason::bad_data);
            g.chat_tokens = std::min(kChatBurst, g.chat_tokens + kChatPerSecond *
                                                      static_cast<double>(now_ - g.chat_at) / 1000.0);
            g.chat_at = now_;
            if (g.chat_tokens < 1.0) return;   // too many: this one is lost
            g.chat_tokens -= 1.0;
            return relay(g.seat, s);
        }
        case Msg::loaded: {
            Loaded l;
            if (!decode(m, l)) return drop(peer, net::EndReason::bad_data);
            if (phase_ == Phase::playing && g.copy == Guest::Copy::sent && l.match_id == building_.match_id) {
                const int seat = g.seat;
                if (!l.error.empty()) return copy_failed(peer, seat, l.error);
                if (l.hash != g.answer.hash) return copy_failed(peer, seat, "it came out different");
                g.copy = Guest::Copy::none;
                net_.send(peer, encode(Go{building_.match_id}));
                match_->seat_back(seat);
                return tell_missing(true);
            }
            if (phase_ != Phase::building || l.match_id != building_.match_id || g.loaded) return;
            g.loaded = true;
            g.answer = std::move(l);
            if (!g.answer.error.empty()) {
                fail_start(lobby_.seats[static_cast<std::size_t>(g.seat)].name + ": " + g.answer.error);
                return;
            }
            check_loaded();
            return;
        }
        case Msg::command:
        case Msg::progress:
        case Msg::week_ready:
        case Msg::clock_wish:
        case Msg::surrender:
            if (phase_ == Phase::playing && match_) {
                if (g.copy != Guest::Copy::none) return;   // about the city he is giving up
                if (!match_->on_message(g.seat, m, now_)) drop(peer, net::EndReason::bad_data);
                return;
            }
            return drop(peer, net::EndReason::bad_data);
        default:
            return drop(peer, net::EndReason::bad_data);
    }
}

void MpGame::on_host_message(std::span<const std::uint8_t> m) {
    const auto bad = [&, before = phase_] {
        std::printf("[mp] message %d of %zu bytes from the host makes no sense here (phase %d, match %d)\n",
                    m.empty() ? -1 : static_cast<int>(m[0]), m.size(), static_cast<int>(before), match_ ? 1 : 0);
        net_.leave();
        end("The host sent something this game does not understand.");
    };
    if (m.empty()) return bad();
    switch (static_cast<Msg>(m[0])) {
        case Msg::refused: {
            Refused r;
            if (!decode(m, r)) return bad();
            net_.leave();
            end(r.why);
            password_wanted_ = r.kind == Refused::Why::password;
            return;
        }
        case Msg::welcome: {
            Welcome w;
            if (!decode(m, w) || (phase_ != Phase::joining && phase_ != Phase::reconnecting)) return bad();
            return say_hello(w);
        }
        case Msg::seat_key: {
            SeatKey k;
            if (!decode(m, k) || phase_ != Phase::lobby) return bad();
            my_key_ = k.key;
            proofs_ = k.proofs;
            return;
        }
        case Msg::restore: {
            Restore r;
            if (!decode(m, r) || phase_ == Phase::joining || !r.setup.seats[lobby_.your_seat].human ||
                !take_mod(r.setup.rules))
                return bad();
            return on_restore(std::move(r));
        }
        case Msg::restore_part: {
            RestorePart p;
            if (!decode(m, p) || phase_ != Phase::building || !on_restore_part(std::move(p))) return bad();
            return;
        }
        case Msg::mod_part: {
            ModPart p;
            if (!decode(m, p) || (phase_ != Phase::joining && phase_ != Phase::lobby && phase_ != Phase::reconnecting) ||
                !on_mod_part(std::move(p)))
                return bad();
            return;
        }
        case Msg::missing: {
            Missing w;
            if (!decode(m, w)) return bad();
            missing_ = w;
            missing_until_ = now_ + w.left_ms;
            return;
        }
        case Msg::lobby: {
            Lobby l;
            if (!decode(m, l) || !take_mod(l.rules)) return bad();
            if (phase_ != Phase::joining && phase_ != Phase::lobby && phase_ != Phase::reconnecting) return bad();
            lobby_ = std::move(l);
            if (phase_ != Phase::reconnecting) phase_ = Phase::lobby;
            return;
        }
        case Msg::start: {
            MatchSetup s;
            if (phase_ != Phase::lobby || !decode(m, s) || !s.seats[lobby_.your_seat].human || !take_mod(s.rules))
                return bad();
            building_ = s;
            setup_ = std::move(s);
            world_ = nullptr;
            phase_ = Phase::building;
            return;
        }
        case Msg::chat:
            if (phase_ == Phase::joining || !read_chat(m)) return bad();
            return;
        case Msg::start_failed: {
            StartFailed f;
            if (!decode(m, f) || phase_ != Phase::building) return bad();
            return fail_start(f.why);
        }
        case Msg::go: {
            Go g;
            if (!decode(m, g) || phase_ != Phase::building || !world_ || g.match_id != building_.match_id)
                return bad();
            return begin_match(*world_, *cmd_);
        }
        case Msg::turn:
        case Msg::refusal:
        case Msg::week_status:
        case Msg::stopped:
        case Msg::clock_wishes:
        case Msg::planning_clock:
            // Behind a city that is still on its way or being built.
            if (phase_ == Phase::building && (incoming_ || (copy_ && (setup_ || !match_)))) {
                if (early_.size() >= 20000) return bad();
                early_.emplace_back(m.begin(), m.end());
                return;
            }
            if (match_ && phase_ != Phase::reconnecting && match_->on_message(0, m, now_)) return;
            return bad();
        default:
            return bad();
    }
}

std::array<bool, kMaxSeats> places_with_a_gang(const Lobby& lobby) {
    std::array<bool, kMaxSeats> out{true, true, true, true};
    const auto& seats = lobby.seats;
    int gangs = custom_gangs(lobby.rules);
    if (lobby.saved_week != 0) {   // a saved city has its gangs in their places, and a person always had one
        for (std::size_t s = 0; s < seats.size(); ++s)
            if (seats[s].kind != SeatKind::ai || !seats[s].name.empty()) gangs = std::max(gangs, static_cast<int>(s) + 1);
        for (std::size_t s = 0; s < out.size(); ++s) out[s] = static_cast<int>(s) < gangs;
        return out;
    }
    int people = 0;
    for (const LobbySeat& seat : seats) people += seat.kind == SeatKind::human;
    int computers = std::max(gangs, people) - people;
    for (std::size_t s = 0; s < seats.size() && s < out.size(); ++s)
        if (seats[s].kind != SeatKind::human) out[s] = computers-- > 0;
    return out;
}

}  // namespace goc::game::mp
