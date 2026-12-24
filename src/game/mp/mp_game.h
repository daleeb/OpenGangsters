// A multiplayer game from hosting or joining to its end: who may come in, the
// lobby, building the same city everywhere, then the running Match. The app calls update() every
// frame, shows what it finds here and builds the city when asked (take_setup).
//
// A player is his connection: the host gives a connection one gang when it lets it in, and everything
// that arrives on that connection counts as that gang's, whatever the message says.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "game/mp/match.h"
#include "game/mp/protocol.h"
#include "net/net_session.h"

namespace goc::game::mp {

struct PlayerInfo {
    std::string name;
    Identity who;
    int colour = 0;
    std::string password;                  // for the game he joins; forgotten once it is used
};

class MpGame {
public:
    // reconnecting: a guest whose connection broke in the match; he calls the host until it answers.
    enum class Phase : std::uint8_t { idle, joining, lobby, building, playing, reconnecting };

    MpGame(std::unique_ptr<net::Transport> transport, Compat compat);
    ~MpGame();
    MpGame(const MpGame&) = delete;
    MpGame& operator=(const MpGame&) = delete;

    // Both return false with a reason to show.
    bool host(const net::NetSession::HostSettings& settings, const PlayerInfo& me,
              const MatchRules& rules, std::string& error);
    bool join(const std::string& address, const PlayerInfo& me, std::string& error);
    // Open a saved match again. Its players take their own seats; whoever is not there when
    // it starts gives up.
    bool host_saved(const net::NetSession::HostSettings& settings, MatchSave save, std::string& error);
    // Where the matches are saved; empty (the default) = nowhere, and then a player who loses his
    // connection cannot come back either.
    void set_save_dir(std::filesystem::path dir) { save_dir_ = std::move(dir); }
    void leave();                          // from any phase; the others are told

    void update(std::uint64_t now_ms);     // every frame, before the simulation
    // How a guest waits for the host's answer to an order given during planning: `step` lets about a
    // millisecond pass and returns the time. Without it such an order is pending like any other.
    void set_wait_step(std::function<std::uint64_t()> step) { wait_step_ = std::move(step); }
    static constexpr std::uint64_t kAnswerMs = 600;

    Phase phase() const { return phase_; }
    bool is_host() const { return host_; }
    int seat() const { return lobby_.your_seat; }
    const Lobby& lobby() const { return lobby_; }
    // Why the last game ended or a start failed; handed over once, "" when there is nothing new.
    std::string take_notice() { return std::exchange(notice_, {}); }

    // ---- the lobby --------------------------------------------------------------------------------
    void set_colour(int colour);           // refused silently when another player has it
    void set_ready(bool ready);
    bool ready() const;
    // The host alone:
    bool set_rules(const MatchRules& rules);          // everybody's readiness is taken back
    bool set_seat_ai(int seat, bool ai);              // an empty seat: a computer gang, or open again
    bool kick(int seat);
    void set_password(std::string password);          // "" = none. Kept only as its PBKDF2 key.
    bool locked() const { return locked_; }
    // Why the match cannot start yet; "" = start() will do it.
    std::string start_problem() const;
    bool start();

    // ---- the match --------------------------------------------------------------------------------
    // Set once when the city must be built. The app builds it (Session::start_match) and answers with
    // city_built or city_failed.
    // A match that was running until then is over with the call: its city may be replaced.
    std::optional<MatchSetup> take_setup();
    bool setup_waiting() const { return setup_.has_value(); }
    net::Transport* link() { return net_.transport(); }   // For its signals
    // With it, the city to put in the place of the setup's own: null = start at the beginning.
    const CityCopy* city_copy() const { return copy_ ? &*copy_ : nullptr; }
    // `scene`: the name the city's files carry; without one the match cannot be saved.
    void city_built(core::World& world, SimCommands& cmd, const std::string& scene = {});
    void city_failed(const std::string& why);
    // Stands still (Match::frozen) while phase() is not playing.
    Match* match() { return match_.get(); }

    // ---- a player is missing ---------------------------------------------------------------
    const Missing& missing() const { return missing_; }
    std::uint32_t missing_left() const { return missing_until_ > now_ ? static_cast<std::uint32_t>(missing_until_ - now_) : 0u; }
    // The host, when the time is over: play on without them, or give them as much again.
    bool may_go_on() const { return host_ && phase_ == Phase::playing && missing_.lost != 0 && missing_left() == 0; }
    void go_on();
    void wait_longer();
    // A guest who is calling: how much longer.
    std::uint32_t reconnect_left() const { return give_up_at_ > now_ ? static_cast<std::uint32_t>(give_up_at_ - now_) : 0u; }
    // The host asked for a password this player has not given, or gave wrong; told once.
    bool take_password_wanted() { return std::exchange(password_wanted_, false); }
    std::uint32_t repairs() const { return repairs_made_; }

    // ---- chat, from the lobby to the end; never part of the simulation -------------------
    // To everybody (kChatAll) or to one player. The host passes it on to its readers only; the writer
    // sees his line when it comes back.
    void say(std::uint8_t to, const std::string& text);
    std::vector<ChatLine> take_chat() { return std::exchange(chat_, {}); }
    static constexpr double kChatBurst = 6.0, kChatPerSecond = 1.0;

    std::uint16_t port() const { return port_; }
    int humans() const;

    static constexpr std::uint64_t kHelloMs = 10000;
    static constexpr std::uint64_t kBuildMs = 60000;
    static constexpr std::uint64_t kRestoreMs = 180000;    // the city has to travel first
    static constexpr std::uint64_t kMissingMs = 120000;    // the host waits for a lost player
    static constexpr std::uint64_t kCallMs = 180000;       // and he calls for so long
    static constexpr std::uint64_t kCallAgainMs = 2000;
    static constexpr int kMaxRepairs = 3;                  // per player and match
    // Wrong passwords the host will hear: a burst, then one in so many seconds, from everybody together.
    static constexpr double kPasswordBurst = 10.0, kPasswordSeconds = 5.0;
    // Messages one player may send: a burst, then so many a second. Beyond it the connection closes.
    static constexpr double kMessageBurst = 400.0, kMessagesPerSecond = 200.0;

private:
    struct Guest {
        int seat = -1;                     // -1 until he is let in
        std::uint64_t hello_by = 0;
        double tokens = kMessageBurst;
        std::uint64_t tokens_at = 0;
        double chat_tokens = kChatBurst;
        std::uint64_t chat_at = 0;
        bool loaded = false;
        Loaded answer;
        net::Key32 nonce{};
        enum class Copy : std::uint8_t { none, wanted, sent } copy = Copy::none;   // of the running match
        bool back = false;                 // the copy is for one who came back, not one who differs
        std::uint64_t copy_by = 0;
    };
    void on_event(net::NetEvent& e);
    bool wait_a_moment(bool first);
    void on_guest_message(net::PeerId peer, std::span<const std::uint8_t> m);
    void on_host_message(std::span<const std::uint8_t> m);
    void admit(net::PeerId peer, const Hello& h);
    void refuse(net::PeerId peer, const std::string& why);
    void drop(net::PeerId peer, net::EndReason why);
    void gone(net::PeerId peer, net::EndReason why);   // the host: a connection ended
    int claimed_seat(const Hello& h) const;
    bool password_right(net::PeerId peer, const Hello& h);
    void come_back(net::PeerId peer, int seat);
    void serve_copies();
    void tell_missing(bool now);
    bool copy_city(CityCopy& out);
    bool send_copy(net::PeerId peer, Restore::Why why, const CityCopy& c, const std::vector<std::uint8_t>& packed);
    void copy_failed(net::PeerId peer, int seat, const std::string& why);
    void save_match();
    void say_hello(const Welcome& w);
    void on_restore(Restore r);
    bool on_restore_part(RestorePart p);   // false = not what was announced
    void keep_differing_city();
    void lost_host(net::EndReason why);
    void changed(bool rules);              // the host: new revision, tell everyone
    void send_lobby();
    void relay(int from, const ChatSay& s);
    bool read_chat(std::span<const std::uint8_t> m);   // a guest: false = not a chat line
    void check_loaded();
    void fail_start(const std::string& why);
    void make_match(core::World& w, SimCommands& c);
    void begin_match(core::World& w, SimCommands& c);
    std::uint8_t present() const;          // the players in the lobby
    void end(const std::string& notice);
    net::PeerId peer_of(int seat) const;
    int free_colour(int wish) const;

    net::NetSession net_;
    Compat compat_;
    Phase phase_ = Phase::idle;
    bool host_ = false;
    std::uint16_t port_ = 0;
    std::uint64_t now_ = 0;
    PlayerInfo me_;
    Lobby lobby_;
    std::map<net::PeerId, Guest> guests_;
    net::PeerId host_peer_ = 0;

    std::optional<MatchSetup> setup_;      // for the app
    MatchSetup building_;
    std::uint64_t build_by_ = 0;
    core::World* world_ = nullptr;
    SimCommands* cmd_ = nullptr;
    Loaded mine_;
    std::unique_ptr<Match> match_;
    std::uint8_t playing_ = 0;             // who was in the match at the last update
    std::string notice_;
    std::vector<ChatLine> chat_;
    std::function<std::uint64_t()> wait_step_;
    std::uint64_t wait_until_ = 0;
    std::vector<net::NetEvent> held_;      // came during a wait, for the next update

    std::filesystem::path save_dir_;
    std::string scene_, address_;
    std::optional<MatchSave> saved_;       // the host: the match that is being opened again
    std::optional<CityCopy> copy_;         // the city to build
    net::Key16 my_key_{};
    SeatProofs proofs_{};
    std::uint64_t room_ = 0;
    bool locked_ = false;
    net::Key16 salt_{};
    net::Key32 derived_{};
    double password_tokens_ = kPasswordBurst;
    std::uint64_t password_at_ = 0;
    bool password_wanted_ = false;

    Missing missing_;
    std::uint64_t missing_until_ = 0, missing_sent_ = 0;
    std::array<int, kMaxSeats> repairs_{};
    std::uint32_t repairs_made_ = 0;

    std::optional<Restore> incoming_;      // a guest: a city on its way, and what has come of it
    std::vector<std::uint8_t> packed_;
    std::vector<std::vector<std::uint8_t>> early_;   // the stream behind it, until the city stands
    std::vector<std::pair<std::string, std::uint64_t>> differing_;   // this PC's own, before the repair
    std::uint64_t call_at_ = 0, give_up_at_ = 0;
    std::uint32_t saved_week_ = 0;         // the last one that save_match was asked for
    bool in_match_ = false;                // it was playing: a lost connection is worth calling again
    bool over_ = false;                    // the match has ended: its saves are gone
};

}  // namespace goc::game::mp
