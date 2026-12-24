// The internet's games, kept current while the player looks at them.
//
// The list comes from the lobby's public table: one request for all of it, and then
// every change as it happens, over a WebSocket. When live updates cannot be had, the list is asked for
// again every little while instead. A row counts by its room's id and its revision, so whatever order an
// answer and the changes arrive in, no game shows twice and no old state replaces a newer one.
//
// Nothing is contacted unless browse(true) or find_code() is called. Strangers write the rows: each is
// checked, and one that breaks the rules is left out.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "net/json.h"
#include "net/web.h"

namespace goc::game::mp {

struct OnlineGame {
    std::string id;                        // the room's, a uuid
    std::string name, build, map;          // Latin-1, as the game's fonts draw them
    int players = 0, seats = 0;
    int planning_seconds = 0;              // 0 = no limit
    bool joinable = false, locked = false;
    std::int64_t revision = 0;
    bool operator==(const OnlineGame&) const = default;
};
std::optional<OnlineGame> read_online_game(const net::Json& row);

struct OnlineFilter {
    std::string search;                    // in the game's name or its city
    bool only_joinable = false, only_mine = false, no_password = false;
};
// Indices into `games`, those one can join first, then by name.
std::vector<std::size_t> filter_games(const std::vector<OnlineGame>& games, const OnlineFilter& f,
                                      const std::string& my_build);

// "abcde fghjk" -> "ABCDEFGHJK"; empty when it cannot be a code.
std::string clean_code(std::string_view typed);

class OnlineList {
public:
    enum class State : std::uint8_t {
        off,
        loading,     // no list yet
        live,        // changes arrive as they happen
        polling,     // a list, asked for again every kPollMs
        offline,     // the last request failed
    };
    enum class CodeState : std::uint8_t { none, asking, open, full, started, expired, unknown, failed };
    using MakeWeb = std::function<std::unique_ptr<net::Web>()>;

    // key: the project's public one. Without a key or a web connection the list stays unavailable.
    OnlineList(MakeWeb make, std::string key) : make_(std::move(make)), key_(std::move(key)) {}

    bool available() const { return !key_.empty() && !no_web_; }
    void browse(bool on);
    void refresh();                        // the player's own; more than one in kRefreshMs is ignored
    void update(std::uint64_t now_ms);

    State state() const { return state_; }
    const std::vector<OnlineGame>& games() const { return games_; }

    void find_code(const std::string& typed);
    void forget_code() { code_state_ = CodeState::none; code_id_ = 0; }
    CodeState code_state() const { return code_state_; }
    const OnlineGame& code_game() const { return code_game_; }   // open, full, started

    static constexpr std::uint64_t kPollMs = 20'000, kRecheckMs = 120'000, kRefreshMs = 2'000;
    static constexpr std::uint64_t kAnswerMs = 40'000;     // a request that never ends (WinHTTP's own limits are shorter)
    static constexpr std::uint64_t kJoinMs = 15'000, kHeartbeatMs = 20'000;
    static constexpr std::uint64_t kRetryMs = 3'000, kRetryMostMs = 120'000;
    static constexpr std::uint64_t kStaleMs = 60'000;      // offline this long: the old list goes
    static constexpr std::size_t kMost = 500;

private:
    enum class Link : std::uint8_t { closed, opening, joining, joined };
    struct Change { bool removed = false; OnlineGame game; };

    bool web();
    void fetch();
    void on_list(const net::WebEvent& e);
    void on_message(const std::string& text);
    void on_code(const net::WebEvent& e);
    void apply(const Change& c);
    void drop_link(const char* why);
    void settle();

    MakeWeb make_;
    std::string key_;
    std::unique_ptr<net::Web> web_;
    bool no_web_ = false, on_ = false;
    std::uint64_t now_ = 0;
    int next_id_ = 1;

    State state_ = State::off;
    std::vector<OnlineGame> games_;
    bool have_list_ = false, failed_ = false, want_ = false;
    int fetch_id_ = 0, fails_ = 0;
    std::uint64_t fetch_at_ = 0, next_fetch_ = 0, good_at_ = 0, asked_at_ = 0;
    std::vector<Change> since_;            // changes that came while the request was on its way

    Link link_ = Link::closed;
    int link_id_ = 0, drops_ = 0;
    std::uint64_t link_by_ = 0, retry_at_ = 0, beat_at_ = 0, joined_at_ = 0;
    bool beat_open_ = false, fresh_ = false;   // fresh_: a whole list has come since this link joined
    int ref_ = 0;

    CodeState code_state_ = CodeState::none;
    int code_id_ = 0;
    std::uint64_t code_by_ = 0;
    OnlineGame code_game_;
};

}  // namespace goc::game::mp
