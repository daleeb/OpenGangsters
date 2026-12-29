// What the Multiplayer and Lobby pages stand on: the game being hosted or joined, the search
// for games on the local network and the host's answers to such searches. Nothing opens a socket
// before the player opens the Multiplayer page, and nothing leaves the network before he opens the
// Internet Games page.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "game/mp/mp_game.h"
#include "game/mp/online_list.h"
#include "game/mp/online_room.h"
#include "net/lan_discovery.h"

namespace goc::game::mp {

class MpFront {
public:
    struct Settings {
        bool this_pc_only = false;                       // --mp-this-pc
        std::uint16_t port = net::kDefaultPort;
        std::uint16_t lan_port = net::kLanPort;
        std::function<std::unique_ptr<net::Transport>()> transport;   // null result = none in this build
        std::function<Compat()> compat;                  // reads the game data: asked for once
        OnlineList::MakeWeb web{};                       // the lobby server
        std::string lobby_key{};
        std::filesystem::path saves{};                   // Where the matches are kept
    };
    explicit MpFront(Settings s)
        : set_(std::move(s)), online_(set_.web, set_.lobby_key), room_(set_.web, set_.lobby_key) {}

    // The Multiplayer page is open: look for games.
    void browse(bool on);
    const std::vector<net::LanGame>& games() const { return finder_.games(); }

    OnlineList& online() { return online_; }
    const OnlineList& online() const { return online_; }

    // Both return false with a reason to show. `address`: "192.168.1.20", with ":port" if not ours.
    bool host(const std::string& session_name, const PlayerInfo& me, const MatchRules& rules, std::string& error);
    bool join(const std::string& address, const PlayerInfo& me, std::string& error);
    // Through the internet lobby: a game of the list, or one the player has an invite code for.
    bool join_online(const std::string& room, const std::string& code, const PlayerInfo& me, std::string& error);
    // Whether the game being hosted can be reached that way. Off until the host says so.
    enum class Reach : std::uint8_t { off, listed, by_code };
    Reach reach() const { return reach_; }
    void set_reach(Reach r);
    OnlineRoom& room() { return room_; }
    const OnlineRoom& room() const { return room_; }
    // The matches this PC can open again, and opening one.
    std::vector<SavedMatch> saved_matches() const;
    bool host_saved(const SavedMatch& m, std::string& error);
    void leave();
    void quit();                               // the program ends: leaves, and lets the lobby hear of it
    void update(std::uint64_t now_ms);     // every frame, before the menu and the simulation

    MpGame* game() { return game_.get(); }
    const MpGame* game() const { return game_.get(); }
    MpGame::Phase phase() const { return game_ ? game_->phase() : MpGame::Phase::idle; }
    Match* match() { return game_ ? game_->match() : nullptr; }
    std::string take_notice() {
        if (!notice_.empty()) return std::exchange(notice_, {});
        return game_ ? game_->take_notice() : std::string{};
    }
    void set_wait_step(std::function<std::uint64_t()> step) { wait_step_ = std::move(step); }

    // The host: the address to tell the others ("" = none), and whether the network search answers.
    std::string own_address() const;
    bool answers_searches() const { return beacon_open_; }
    const std::string& session_name() const { return session_name_; }

private:
    bool ready(std::string& error);        // game_ exists
    net::NetSession::HostSettings host_settings() const;
    void hosting(const std::string& session_name);
    RoomFacts facts() const;

    Settings set_;
    std::unique_ptr<MpGame> game_;
    std::function<std::uint64_t()> wait_step_;
    OnlineList online_;
    OnlineRoom room_;
    Reach reach_ = Reach::off;
    MpGame::Phase was_ = MpGame::Phase::idle;
    std::string notice_;
    net::LanFinder finder_;
    net::LanBeacon beacon_;
    bool beacon_open_ = false, browsing_ = false;
    std::string session_name_, address_, build_;
    std::uint64_t id_ = 0;
};

// The cities a host can choose from: a new one, then the original's multiplayer cities.
struct CityChoice {
    std::string city;                      // MatchRules::city; "new:" = a new city, seeded when chosen
    std::string name;
};
void choose_city(MatchRules& rules, const CityChoice& c);
// The choice `rules` holds, 0 when none matches.
std::size_t city_choice(const std::vector<CityChoice>& all, const MatchRules& rules);

}  // namespace goc::game::mp
