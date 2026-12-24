// One running match on one PC. Every PC simulates the whole city itself; what they share is
// one stream of entries (orders, Begin, the clock) that the host numbers and hands out, and the tick
// up to which it is complete. A PC applies the entries in order, each at its tick, and never starts a
// tick the host has not cleared, so every copy runs the same orders at the same moments.
//
//   an order   UI -> SimCommands -> submit() -> host -> the stream -> every PC, the issuer's included
//   the host   takes its own player's orders by the same road and through the same checks
//   refusals   the city's own verdict (money, a man already hired) is reached on every PC alike and
//              returned by take_results() on the issuer's; a request that never enters the stream
//              comes back as Refusal
//   time       the host clears a few ticks beyond its own copy, and no further than the slowest player
//              can follow: a delayed PC first catches up, then holds everyone
//
// Knows nothing of connections: messages go out through Send and come in through on_message.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "game/mp/protocol.h"
#include "game/sim_commands.h"

namespace goc::core {
struct FrameClock;
}

namespace goc::game::mp {

class Match {
public:
    // To the host (a guest's messages, seat ignored) or to one guest (the host's).
    using Send = std::function<void(int seat, std::vector<std::uint8_t> message)>;

    // `world` stands parked in the first planning window on every PC. Takes over `cmd` until the match
    // is destroyed: the UI's verbs go to the host.
    Match(core::World& world, SimCommands& cmd, int seat, bool host, std::uint8_t players, Send send);
    ~Match();
    Match(const Match&) = delete;
    Match& operator=(const Match&) = delete;

    // ---- the frame driver ---------------------------------------------------------------------
    // Once per frame before the simulation: the host clears more time, a guest reports how far it is.
    void update(std::uint64_t now_ms);
    // Apply every entry that is due. Call before each World::advance; true = something was applied.
    bool apply_due();
    // World::advance must stop in front of the next tick when this is false.
    bool may_tick() const;
    // Ticks this PC should run at once to stop trailing the host.
    int catch_up() const;
    // may_tick and catch_up on a frame clock.
    void gate(core::FrameClock& clock) const;

    // ---- the local player ---------------------------------------------------------------------
    // What SimCommands hands over. While the city stands still (planning, a pause) the host has its
    // answer at once and a guest waits for his with the pump; without an answer, and in the running
    // week, the result is `pending` and comes with take_results().
    CmdResult submit(CmdId id, CmdPayload payload);
    // A guest's wait: let a moment pass and take in what the host sent; false = give up. `first` on
    // the first call of a wait.
    void set_pump(std::function<bool(bool first)> pump) { pump_ = std::move(pump); }
    void set_week_ready(bool ready);
    // He gives up; his gang gets no more orders. It is final once the entry has come round.
    void surrender();
    bool week_ready() const { return (status_.ready >> seat_) & 1; }

    struct Result {
        std::uint32_t ticket = 0;
        CmdId id{};
        CmdResult result;
    };
    // His own orders' outcomes that submit() could not give, in the order he gave them.
    std::vector<Result> take_results() { return std::exchange(results_, {}); }

    // ---- messages -----------------------------------------------------------------------------
    // The host: from the player of `seat`. A guest: from the host. false = the sender broke the
    // protocol and must be dropped.
    bool on_message(int seat, std::span<const std::uint8_t> message, std::uint64_t now_ms);
    // The host: this player is gone. The others play on; his gang stands without orders.
    void seat_left(int seat);
    // The host, once, before the first update: and.
    void set_rules(const MatchRules& r);
    // The host: this gang gets no more orders (a player who stays away).
    void concede(int seat);

    //..20: copies of the match -----------------------------------------------------
    // Go on from `at`: `world` holds the city that was copied there. Before anything else.
    // `all_new`: every PC starts from it (a saved match), so the host tells them who plays.
    void resume(const Checkpoint& at, bool all_new);
    // Where the match stands; the scene and the hash are the caller's to add.
    Checkpoint checkpoint() const;
    // Called on every PC just before a week begins, with everybody's orders given.
    void set_before_begin(std::function<void()> f) { before_begin_ = std::move(f); }
    // This PC's city is about to be replaced, or not all of them are there yet: nothing moves here.
    void freeze(bool on) { frozen_ = on; }
    bool frozen() const { return frozen_; }
    // The host. A player is away from seat_away to seat_back, and the match stands still for him.
    void seat_away(int seat);
    bool still();                         // it has come to stand, and the stream is sent: copy it now
    void seat_copied(int seat);           // the copy is on its way: he hears the stream from here on
    void seat_back(int seat);             // he has it
    std::uint8_t away() const;
    // The players whose city was found to differ since the last call; they are away.
    std::uint8_t take_differing() { return std::exchange(differs_, std::uint8_t{0}); }
    // A difference that cannot be repaired: the match is over everywhere.
    void halt_differing();

    // ---- what to show -------------------------------------------------------------------------
    int seat() const { return seat_; }
    bool host() const { return host_; }
    const WeekStatus& week_status() const { return status_; }
    // The players who still plan and are waited for.
    std::uint8_t still_planning() const;
    // Milliseconds of planning left; none = no limit, or not running yet.
    std::optional<std::uint32_t> planning_left() const;
    bool planning_held() const { return clock_known_ && !clock_running_; }
    // What each player wants of the clock. Speeds count while his gang plays.
    const ClockWishes& clock_wishes() const { return wishes_; }
    bool shared_clock() const { return cmd_.shared_clock(); }
    // The match cannot go on; empty while it can.
    const std::string& stopped() const { return stopped_; }
    // Host: the players it is waiting for (bit per gang). Guest: its own bit while the host is silent.
    std::uint8_t waiting_for() const { return waiting_; }
    // The last week's check: how many the host has compared, for tests and the log.
    std::uint32_t checks_passed() const { return checks_passed_; }
    std::uint32_t entries_applied() const { return applied_; }
    // Every record applied, with its tick and seat: a normal command log.
    void set_trace(std::function<void(const Entry&, const CmdResult&)> t) { trace_ = std::move(t); }

    // The host's limits on one player's orders: a burst, then so many a second.
    static constexpr double kBurst = 80.0, kPerSecond = 40.0;
    // Ticks the host clears beyond its own copy, and how far the slowest player may trail it.
    static constexpr int kLead = 4, kLag = 50;
    static constexpr int kFastLead = 200, kFastLag = 1000;   // the unpaced top speed
    static constexpr std::uint64_t kProgressMs = 50;
    static constexpr std::uint64_t kWaitShownMs = 1000;
    static constexpr std::uint64_t kClockSyncMs = 5000;   // the time left is sent again this often

private:
    struct Player {
        bool playing = false;
        std::uint32_t next_ticket = 1;
        double tokens = kBurst;
        std::uint64_t tokens_at = 0;
        std::uint64_t tick = 0;                 // how far his copy has run
        std::map<std::uint32_t, std::uint64_t> checks;   // hashes that await the host's own
        bool away = false;                      // The match waits for him
        bool deaf = false;                      // and he is not sent the stream
    };
    std::uint64_t here() const;                 // the match's tick: a loaded city counts from 0 again
    bool held() const { return away() != 0; }
    void let_go();
    bool parked() const;                        // no tick runs whatever the limit says
    void take_command(int seat, const Command& c, std::uint64_t now_ms);
    void append(Entry e);                       // host: number it, stamp it, queue it for everyone
    void flush();                               // host: send the queued entries and the limit
    void apply(const Entry& e);
    void take_check();                          // after a Begin or a rollover
    void compare_checks();
    void try_begin();
    void begin_now();
    bool active(int seat) const;                // still in the match and not beaten
    void planning_clock();                      // host
    void send_planning_clock();
    void wish(int seat, ClockWish w);           // host
    void follow_wishes();                       // host: put a changed speed or pause in the stream
    CmdResult wish_for(const CmdPayload& payload);
    void send_status();
    void stop(const std::string& why, bool tell);
    void to_all(const std::vector<std::uint8_t>& m);
    std::optional<CmdResult> take_result(std::uint32_t ticket);

    core::World& w_;
    SimCommands& cmd_;
    const int seat_;
    const bool host_;
    Send send_;
    std::array<Player, kMaxSeats> players_{};

    std::deque<Entry> queue_;                   // received or appended, not yet applied
    std::vector<Entry> outbox_;                 // host: not yet sent
    std::uint64_t offset_ = 0;
    bool frozen_ = false;
    std::uint8_t differs_ = 0;
    std::function<void()> before_begin_;
    std::uint64_t limit_ = 0;
    std::uint64_t limit_sent_ = 0;
    std::uint32_t next_seq_ = 1;                // the next entry to number (host) or to receive (guest)
    std::uint32_t applied_ = 0;                 // the last seq applied
    std::uint32_t begun_week_ = UINT32_MAX;     // host: the week whose Begin is in the stream
    std::uint32_t next_ticket_ = 1;
    std::map<std::uint32_t, CmdId> asked_;      // tickets that wait for their outcome

    std::uint32_t check_ = 0;
    std::uint32_t seen_week_ = 0;
    std::map<std::uint32_t, std::uint64_t> own_checks_;
    std::uint32_t checks_passed_ = 0;

    // . Host: this week's limit. Guest: what the host last said, on this PC's own clock.
    std::uint64_t planning_ms_ = 0;
    bool double_first_ = false, clock_known_ = false, clock_running_ = false;
    std::uint32_t first_week_ = 0, clock_week_ = 0;
    std::uint64_t deadline_ = 0, clock_sent_ = 0;
    std::uint32_t held_left_ = 0;

    ClockWishes wishes_;
    // A guest: what he asked for last. It counts for his next request until the host has confirmed it.
    ClockWish my_wish_;
    bool wish_out_ = false;

    WeekStatus status_;
    std::optional<WeekStatus> ahead_;           // guest: about a week its own copy has not reached
    std::uint8_t early_ready_ = 0;              // host: ready for a week its own copy has not reached
    std::vector<Result> results_;
    std::function<bool(bool)> pump_;
    std::string stopped_;
    std::uint8_t waiting_ = 0;
    std::uint64_t now_ = 0, progress_at_ = 0, held_since_ = 0;
    std::uint64_t progress_tick_ = UINT64_MAX;
    std::uint32_t progress_seq_ = UINT32_MAX;
    std::function<void(const Entry&, const CmdResult&)> trace_;
};

}  // namespace goc::game::mp
