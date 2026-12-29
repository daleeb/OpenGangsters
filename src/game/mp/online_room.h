// This PC's own dealings with the online lobby, apart from
// reading the list: as a host, the game's line, its lease and its invite code; as a guest, the ticket for
// one connection. For both it carries the short messages with which two PCs find each other through their
// routers (net::Signal).
//
// The room's password is not the lobby's business: it learns that there is one, nothing else. The host's
// token and a guest's ticket stay in memory and never reach a log.
//
// Nothing is contacted before host() or enter(). When the lobby cannot be reached the game goes on without
// it: players on the network and by address come in as always, and a match does not notice.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "net/json.h"
#include "net/transport.h"
#include "net/web.h"

namespace goc::game::mp {

// What the list shows and can change. Texts are Latin-1, as the game's own.
struct RoomFacts {
    bool listed = true, started = false, locked = false;
    std::string map;
    int players = 1, seats = 4, planning_seconds = 0;
    bool operator==(const RoomFacts&) const = default;
};

class OnlineRoom {
public:
    using MakeWeb = std::function<std::unique_ptr<net::Web>()>;
    enum class State : std::uint8_t { off, opening, open, failing };   // failing: tried again by itself

    OnlineRoom(MakeWeb make, std::string key) : make_(std::move(make)), key_(std::move(key)) {}
    bool available() const { return !key_.empty() && !no_web_; }

    // Host.
    void host(const std::string& name, const std::string& build, const RoomFacts& facts);
    void change(const RoomFacts& facts);
    void close();                              // takes the line away; safe when there is none
    void finish(int most_ms);                  // the program ends: waits so long for the lobby to hear of it
    void expect_calls(bool on) { expect_ = on; }   // a player is missing: listen more often
    State state() const { return state_; }
    const std::string& code() const { return code_; }   // empty = none
    void want_code(bool on);                   // on: a new one, the old stops working

    // Guest: calls made from now on go to this room; `code` instead of a room when he was given one.
    void enter(const std::string& room, const std::string& code);
    void coming_back(bool on) { back_ = on; }  // into a match under way
    // Why the lobby lets him in nowhere, once; empty = nothing to say.
    std::string take_problem() { return std::exchange(problem_, {}); }

    // Every frame. `calling`: the guest's call is not through yet.
    void update(std::uint64_t now_ms, net::Transport* transport, bool calling);

    static constexpr std::uint64_t kLobbyMs = 4'000, kMatchMs = 40'000, kBusyMs = 1'000, kExpectMs = 2'000;
    static constexpr std::uint64_t kQuietMs = 15'000;      // no signal for so long: not busy any more
    static constexpr std::uint64_t kSoonMs = 500;          // between two requests at the least
    static constexpr std::uint64_t kRetryMs = 4'000, kRetryMostMs = 60'000, kAnswerMs = 40'000;

private:
    enum class Ask : std::uint8_t { none, open, beat, join, talk };
    void ask(Ask what, const std::string& action, const std::string& body);
    void tell(const std::string& action, const std::string& body);   // the answer does not matter
    void on_answer(Ask what, long status, const std::string& text);
    bool on_goodbye(const net::WebEvent& e);
    void on_signals(const net::Json& list, net::Transport* t);
    std::string facts_json(bool all) const;
    std::string send_json(bool host) const;
    std::string secret_json() const;
    void failed(const char* why);
    void forget();

    MakeWeb make_;
    std::string key_;
    std::unique_ptr<net::Web> web_;
    bool no_web_ = false;
    std::uint64_t now_ = 0;
    int next_id_ = 1;

    Ask asking_ = Ask::none;
    int ask_id_ = 0, orphan_ = 0;              // orphan_: an "open" whose game was closed meanwhile
    int closing_ = 0;                          // the "close" that is under way
    std::uint64_t ask_by_ = 0, next_ = 0, busy_until_ = 0;
    std::size_t sending_ = 0;                  // of out_: in the request under way
    int fails_ = 0;
    std::vector<net::Signal> out_;
    std::vector<std::string> settled_;
    std::size_t settling_ = 0;
    std::string after_ = "0";

    bool host_ = false, expect_ = false;
    State state_ = State::off;
    std::string name_, build_, room_, token_, code_;
    RoomFacts facts_, told_;
    int code_wish_ = 0, code_asked_ = 0;       // 1 new, -1 none

    bool guest_ = false, back_ = false, hung_up_ = true;
    std::uint32_t call_ = 0;
    std::string enter_room_, enter_code_, ticket_, problem_;
};

}  // namespace goc::game::mp
