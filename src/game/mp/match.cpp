#include "game/mp/match.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "game/command_log.h"

namespace goc::game::mp {

namespace {

constexpr std::size_t kMaxTurnBytes = 128 * 1024;

CmdResult not_yet() {
    CmdResult r;
    r.pending = true;
    return r;
}
CmdResult refuse(const char* why) {
    CmdResult r;
    r.reason = why;
    return r;
}
const char* refusal_text(Refusal::Why w) {
    switch (w) {
        case Refusal::Why::too_fast: return "Too many orders at once. Try again.";
        case Refusal::Why::already_ready: return "You have finished planning this week.";
        case Refusal::Why::not_the_host: return "Only the host can do that.";
        case Refusal::Why::not_a_player_order: break;
    }
    return "Not available in a multiplayer game.";
}

}  // namespace

Match::Match(core::World& world, SimCommands& cmd, int seat, bool host, std::uint8_t players, Send send)
    : w_(world), cmd_(cmd), seat_(seat), host_(host), send_(std::move(send)) {
    for (std::size_t g = 0; g < kMaxSeats; ++g) players_[g].playing = (players >> g) & 1;
    limit_ = limit_sent_ = here();
    for (Player& p : players_) p.tick = limit_;
    seen_week_ = w_.week();
    status_.week = seen_week_;
    first_week_ = seen_week_;
    status_.playing = players;
    cmd_.set_divert([this](CmdId id, CmdPayload p) { return submit(id, std::move(p)); });
}

Match::~Match() {
    cmd_.set_divert(nullptr);
    cmd_.set_shared_clock(false);
}

void Match::set_rules(const MatchRules& r) {
    planning_ms_ = static_cast<std::uint64_t>(std::max(0, r.planning_seconds)) * 1000;
    double_first_ = r.double_first_week;
    cmd_.set_shared_clock(r.shared_clock);
}

void Match::resume(const Checkpoint& at, bool all_new) {
    offset_ = at.tick - w_.sim_ticks();
    limit_ = limit_sent_ = at.limit;     // may lie behind at.tick: the last tick stepped over it
    applied_ = at.seq;
    next_seq_ = at.seq + 1;
    check_ = at.check;
    first_week_ = at.first_week;
    for (Player& p : players_) p.tick = at.tick;
    if (host_ && all_new) {
        send_status();
        to_all(encode(wishes_));
    }
}

Checkpoint Match::checkpoint() const {
    Checkpoint c;
    c.week = w_.week();
    c.first_week = first_week_;
    c.tick = here();
    c.limit = limit_;
    c.seq = applied_;
    c.check = check_;
    c.planning = w_.planning();
    c.paused = w_.scheduler().paused();
    c.speed = w_.scheduler().speed_level();
    return c;
}

std::uint64_t Match::here() const { return w_.sim_ticks() + offset_; }

// ---- somebody is missing ------------------------------------------------------------------
// The host clears no more time and holds the planning clock; everybody comes to stand at one place.
// Orders are still taken: they go into the stream behind the copy that the missing player is given.

void Match::seat_away(int seat) {
    if (!host_ || seat < 0 || seat >= static_cast<int>(kMaxSeats) || seat == seat_) return;
    Player& p = players_[static_cast<std::size_t>(seat)];
    if (!p.playing) return;
    const bool first = !held();
    p.away = p.deaf = true;
    p.checks.clear();
    if (first && clock_known_ && clock_running_) {
        held_left_ = planning_left().value_or(0);
        clock_running_ = false;
        send_planning_clock();
    }
}

bool Match::still() {
    if (!host_ || !queue_.empty() || !(parked() || here() >= limit_)) return false;
    flush();
    return true;
}

void Match::seat_copied(int seat) {
    Player& p = players_[static_cast<std::size_t>(seat)];
    p.deaf = false;
    p.next_ticket = 1;
    p.tokens = kBurst;
    p.tick = here();
    p.checks.clear();
    send_(seat, encode(status_));
    send_(seat, encode(wishes_));
    if (clock_known_) send_(seat, encode(PlanningClock{clock_week_, planning_left().value_or(0), clock_running_}));
}

void Match::seat_back(int seat) {
    players_[static_cast<std::size_t>(seat)].away = players_[static_cast<std::size_t>(seat)].deaf = false;
    let_go();
}

void Match::let_go() {
    if (held()) return;
    held_since_ = now_;
    if (clock_known_ && !clock_running_ && clock_week_ == w_.week()) {
        clock_running_ = true;
        deadline_ = now_ + held_left_;
        send_planning_clock();
    }
    try_begin();
}

std::uint8_t Match::away() const {
    std::uint8_t m = 0;
    for (std::size_t g = 0; g < kMaxSeats; ++g)
        if (players_[g].playing && players_[g].away) m = static_cast<std::uint8_t>(m | (1u << g));
    return m;
}

bool Match::parked() const {
    return w_.planning() || w_.scheduler().paused() || w_.outcome() != core::Outcome::None;
}

// ---- the stream -----------------------------------------------------------------------------

void Match::append(Entry e) {
    e.seq = next_seq_++;
    // Nobody may have started a tick at limit_ or later, so every PC can still apply it there.
    e.tick = limit_;
    outbox_.push_back(e);
    queue_.push_back(std::move(e));
}

void Match::flush() {
    if (outbox_.empty() && limit_ == limit_sent_) return;
    std::size_t at = 0;
    do {
        Turn t;
        std::size_t bytes = 0;
        while (at < outbox_.size() && t.entries.size() < kMaxEntries && bytes < kMaxTurnBytes) {
            bytes += outbox_[at].body.size() + 32;
            t.entries.push_back(std::move(outbox_[at++]));
        }
        // The new limit goes with the last part: no guest runs past an order it has not got yet.
        t.limit = at == outbox_.size() ? limit_ : limit_sent_;
        to_all(encode(t));
    } while (at < outbox_.size());
    outbox_.clear();
    limit_sent_ = limit_;
}

bool Match::apply_due() {
    bool any = false;
    if (!stopped_.empty() || frozen_) return false;
    if (w_.week() != seen_week_) {   // the rollover ran inside the last advance
        seen_week_ = w_.week();
        status_ = {seen_week_, std::exchange(early_ready_, std::uint8_t{0}), status_.playing};
        if (ahead_ && ahead_->week == seen_week_) status_ = *ahead_;
        ahead_.reset();
        // The original goes back to normal speed at every week's end, so the agreement does too.
        wish_out_ = false;
        if (host_) {
            wishes_ = {};
            to_all(encode(wishes_));
        }
        send_status();
        take_check();
    }
    while (!queue_.empty() && (here() >= queue_.front().tick || parked())) {
        const Entry e = std::move(queue_.front());
        queue_.pop_front();
        apply(e);
        any = true;
    }
    return any;
}

bool Match::may_tick() const {
    if (!stopped_.empty() || frozen_ || here() >= limit_ || w_.outcome() != core::Outcome::None) return false;
    return queue_.empty() || here() < queue_.front().tick;
}

void Match::gate(core::FrameClock& clock) const {
    clock.may_tick = [this] { return may_tick(); };
    clock.catch_up = catch_up();
}

int Match::catch_up() const {
    if (host_ || frozen_ || parked() || limit_ <= here()) return 0;
    const auto scale = static_cast<std::uint64_t>(std::max(1, w_.scheduler().tick_scale()));
    const auto behind = static_cast<int>((limit_ - here()) / scale);
    return std::clamp(behind - kLead, 0, 32);   // a frame's worth: the rest in the next frames
}

void Match::apply(const Entry& e) {
    if (e.kind == Entry::Kind::begin_week && w_.planning() && before_begin_) before_begin_();
    applied_ = e.seq;
    CmdResult r;
    switch (e.kind) {
        case Entry::Kind::command: {
            CommandRecord rec;
            rec.tick = here();
            if (!decode_command(e.body, rec.id, rec.payload)) r = refuse("bad payload");
            else if (e.week != w_.week() || e.planning != w_.planning())
                r = refuse(e.planning ? "The Working Week had already begun." : "The week had already ended.");
            else r = apply_seat_record(cmd_, w_, e.seat, rec);
            if (e.seat == seat_) {
                asked_.erase(e.ticket);
                results_.push_back({e.ticket, rec.id, r});
            }
            break;
        }
        case Entry::Kind::surrender:
            r.ok = w_.concede(e.seat);
            status_.ready = static_cast<std::uint8_t>(status_.ready & ~(1u << e.seat));
            break;
        case Entry::Kind::begin_week:
        case Entry::Kind::speed:
        case Entry::Kind::pause: {
            CommandRecord rec;
            rec.tick = here();
            if (e.kind == Entry::Kind::begin_week) {
                rec.id = CmdId::BeginWeek;
            } else if (e.kind == Entry::Kind::speed) {
                rec.id = CmdId::SetSpeed;
                rec.payload = SetSpeedCmd{std::clamp(e.value, 0, 4)};
            } else {
                rec.id = e.value ? CmdId::Pause : CmdId::Unpause;
                rec.payload = SetPausedCmd{e.value != 0};
            }
            if (e.kind != Entry::Kind::begin_week || w_.planning()) r = apply_record(cmd_, rec);
            if (e.kind == Entry::Kind::begin_week) {
                status_.ready = 0;
                clock_known_ = false;
                take_check();
            }
            break;
        }
    }
    if (trace_) trace_(e, r);
}

// ---- the weekly check -------------------------------------------------------------------------
// The copies are compared at every rollover and every Begin. A player whose city differs is held like
// one who is missing, and MpGame gives him the host's.

void Match::take_check() {
    ++check_;
    const std::uint64_t h = replay_state_hash(w_);
    // One line a week in every player's log: two logs side by side show where copies parted.
    std::printf("[mp] check %llu: week %u tick %llu state %016llx\n", static_cast<unsigned long long>(check_),
                w_.week(), static_cast<unsigned long long>(here()), static_cast<unsigned long long>(h));
    if (host_) {
        own_checks_[check_] = h;
        compare_checks();
    } else {
        send_(0, encode(Progress{here(), applied_, check_, h}));
    }
}

void Match::compare_checks() {
    for (std::size_t g = 0; g < kMaxSeats; ++g) {
        Player& p = players_[g];
        while (!p.checks.empty()) {
            const auto [n, h] = *p.checks.begin();
            const auto mine = own_checks_.find(n);
            if (mine == own_checks_.end()) break;   // the host is not there yet
            p.checks.erase(p.checks.begin());
            if (mine->second != h) {
                std::printf("[mp] check %u: gang %d has another city\n", n, static_cast<int>(g));
                differs_ = static_cast<std::uint8_t>(differs_ | (1u << g));
                seat_away(static_cast<int>(g));   // clears p.checks
                break;
            }
            ++checks_passed_;
        }
    }
    while (own_checks_.size() > 64) own_checks_.erase(own_checks_.begin());
}

void Match::halt_differing() {
    stop("The players' cities no longer match (week " + std::to_string(w_.week() + 1) + "). The match has been stopped.",
         true);
}

void Match::stop(const std::string& why, bool tell) {
    if (!stopped_.empty()) return;
    stopped_ = why;
    if (!tell || !host_) return;
    for (std::size_t g = 0; g < kMaxSeats; ++g)      // also whoever has been kept out of the stream
        if (players_[g].playing && static_cast<int>(g) != seat_) send_(static_cast<int>(g), encode(Stopped{why}));
}

void Match::to_all(const std::vector<std::uint8_t>& m) {
    for (std::size_t g = 0; g < kMaxSeats; ++g)
        if (players_[g].playing && !players_[g].deaf && static_cast<int>(g) != seat_) send_(static_cast<int>(g), m);
}

// ---- the local player --------------------------------------------------------------------------

CmdResult Match::submit(CmdId id, CmdPayload payload) {
    if (!stopped_.empty() || frozen_) return refuse("");
    if (id == CmdId::BeginWeek) {
        set_week_ready(true);
        return not_yet();
    }
    if (is_clock_command(id)) {
        if (shared_clock()) return wish_for(payload);
        if (!host_) return refuse(refusal_text(Refusal::Why::not_the_host));
        Entry e;
        if (const auto* s = std::get_if<SetSpeedCmd>(&payload)) {
            e.kind = Entry::Kind::speed;
            e.value = std::clamp(s->level, 0, 4);
        } else if (const auto* p = std::get_if<SetPausedCmd>(&payload)) {
            e.kind = Entry::Kind::pause;
            e.value = p->paused ? 1 : 0;
        }
        append(std::move(e));
        if (parked()) apply_due();
        return not_yet();
    }
    if (!player_verb(id, payload)) return refuse(refusal_text(Refusal::Why::not_a_player_order));
    Command c;
    c.ticket = next_ticket_++;
    c.week = w_.week();
    c.planning = w_.planning();
    c.body = encode_command(id, payload);
    asked_[c.ticket] = id;
    if (host_) take_command(seat_, c, now_);
    else send_(0, encode(c));
    for (bool first = true; parked(); first = false) {
        apply_due();
        if (auto r = take_result(c.ticket)) return *r;
        if (host_ || !pump_ || !pump_(first)) break;
    }
    return not_yet();
}

std::optional<CmdResult> Match::take_result(std::uint32_t ticket) {
    const auto it = std::find_if(results_.begin(), results_.end(),
                                 [&](const Result& r) { return r.ticket == ticket; });
    if (it == results_.end()) return std::nullopt;
    CmdResult r = std::move(it->result);
    results_.erase(it);
    return r;
}

void Match::set_week_ready(bool ready) {
    if (!w_.planning() || !stopped_.empty() || frozen_) return;
    if (!host_) {
        send_(0, encode(WeekReady{w_.week(), ready}));
        return;
    }
    const auto bit = static_cast<std::uint8_t>(1u << seat_);
    status_.ready = static_cast<std::uint8_t>(ready ? status_.ready | bit : status_.ready & ~bit);
    send_status();
    try_begin();
}

// ---- the host's side ----------------------------------------------------------------------------

void Match::take_command(int seat, const Command& c, std::uint64_t now_ms) {
    Player& p = players_[static_cast<std::size_t>(seat)];
    const auto say_no = [&](Refusal::Why why) {
        if (seat != seat_) {
            send_(seat, encode(Refusal{c.ticket, why}));
            return;
        }
        const auto it = asked_.find(c.ticket);
        if (it == asked_.end()) return;
        results_.push_back({c.ticket, it->second, refuse(refusal_text(why))});
        asked_.erase(it);
    };
    p.next_ticket = c.ticket + 1;
    p.tokens = std::min(kBurst, p.tokens + kPerSecond * static_cast<double>(now_ms - p.tokens_at) / 1000.0);
    p.tokens_at = now_ms;
    if (p.tokens < 1.0) return say_no(Refusal::Why::too_fast);
    p.tokens -= 1.0;
    CmdId id{};
    CmdPayload payload;
    if (!decode_command(c.body, id, payload) || !player_verb(id, payload))
        return say_no(Refusal::Why::not_a_player_order);
    if (c.planning && c.week == status_.week && ((status_.ready >> seat) & 1))
        return say_no(Refusal::Why::already_ready);
    Entry e;
    e.kind = Entry::Kind::command;
    e.seat = static_cast<std::uint8_t>(seat);
    e.ticket = c.ticket;
    e.week = c.week;
    e.planning = c.planning;
    e.body = c.body;
    append(std::move(e));
}

bool Match::active(int seat) const {
    return players_[static_cast<std::size_t>(seat)].playing && !w_.seat_out(seat);
}

std::uint8_t Match::still_planning() const {
    std::uint8_t m = 0;
    if (!w_.planning()) return m;
    for (int g = 0; g < static_cast<int>(kMaxSeats); ++g)
        if (((status_.playing & ~status_.ready) >> g) & 1 && !w_.seat_out(g)) m = static_cast<std::uint8_t>(m | (1u << g));
    return m;
}

// ---- the planning time -------------------------------------------------------------------

void Match::begin_now() {
    begun_week_ = w_.week();
    Entry e;
    e.kind = Entry::Kind::begin_week;
    append(std::move(e));
}

// It starts when every copy has reached the planning window. At the end the host puts Begin into the
// stream behind the orders it has taken so far; whatever arrives later finds the week begun.
void Match::planning_clock() {
    if (planning_ms_ == 0 || !w_.planning() || begun_week_ == w_.week() || held()) return;
    if (!clock_known_) {
        for (int g = 0; g < static_cast<int>(kMaxSeats); ++g)
            if (g != seat_ && players_[static_cast<std::size_t>(g)].playing &&
                players_[static_cast<std::size_t>(g)].tick < here())
                return;
        clock_known_ = clock_running_ = true;
        clock_week_ = w_.week();
        deadline_ = now_ + planning_ms_ * (double_first_ && clock_week_ == first_week_ ? 2 : 1);
        send_planning_clock();
    } else if (clock_running_ && now_ >= deadline_) {
        std::printf("[mp] week %u: planning time is over\n", w_.week());
        begin_now();
    } else if (now_ - clock_sent_ >= kClockSyncMs) {
        send_planning_clock();
    }
}

void Match::send_planning_clock() {
    clock_sent_ = now_;
    to_all(encode(PlanningClock{clock_week_, planning_left().value_or(0), clock_running_}));
}

std::optional<std::uint32_t> Match::planning_left() const {
    if (!clock_known_ || clock_week_ != w_.week() || !w_.planning()) return std::nullopt;
    if (!clock_running_) return held_left_;
    return deadline_ > now_ ? static_cast<std::uint32_t>(deadline_ - now_) : 0u;
}

// ---- everybody's clock -------------------------------------------------------------------
// The city runs at the slowest speed anybody asks for and stands while anybody wants it to.

CmdResult Match::wish_for(const CmdPayload& payload) {
    const auto me = static_cast<std::size_t>(seat_);
    ClockWish w = wish_out_ ? my_wish_ : ClockWish{wishes_.speed[me], ((wishes_.paused >> seat_) & 1) != 0};
    if (const auto* s = std::get_if<SetSpeedCmd>(&payload)) {
        // The clock's lugs step from the speed the city runs at; a wish may already be ahead of it.
        const int now = w_.scheduler().speed_level(), asked = std::clamp(s->level, 0, 4);
        w.speed = static_cast<std::uint8_t>(asked > now ? std::min(4, std::max<int>(w.speed, now) + asked - now) : asked);
    } else if (const auto* p = std::get_if<SetPausedCmd>(&payload)) {
        w.paused = p->paused && !w_.planning();
    }
    if (w_.seat_out(seat_)) return refuse("Your gang is out of the match.");
    if (host_) {
        wish(seat_, w);
        if (parked()) apply_due();
    } else {
        // Shown at once; the host's answer follows.
        wishes_.speed[me] = w.speed;
        my_wish_ = w;
        wish_out_ = true;
        send_(0, encode(w));
    }
    return not_yet();
}

void Match::wish(int seat, ClockWish w) {
    const auto bit = static_cast<std::uint8_t>(1u << seat);
    wishes_.speed[static_cast<std::size_t>(seat)] = w.speed;
    wishes_.paused = static_cast<std::uint8_t>(w.paused && !w_.planning() ? wishes_.paused | bit : wishes_.paused & ~bit);
    to_all(encode(wishes_));
    follow_wishes();
}

void Match::follow_wishes() {
    if (!host_ || !shared_clock() || !stopped_.empty()) return;
    int speed = 4;
    bool pause = false, anybody = false;
    for (int g = 0; g < static_cast<int>(kMaxSeats); ++g) {
        if (!active(g)) continue;
        anybody = true;
        speed = std::min<int>(speed, wishes_.speed[static_cast<std::size_t>(g)]);
        pause = pause || ((wishes_.paused >> g) & 1);
    }
    if (!anybody) return;                       // the last evaluation ends it
    // What the city will do once the entries on their way have applied.
    int speed_then = w_.scheduler().speed_level();
    bool pause_then = w_.scheduler().paused();
    for (const Entry& e : queue_) {
        if (e.kind == Entry::Kind::speed) speed_then = e.value;
        if (e.kind == Entry::Kind::pause) pause_then = e.value != 0;
    }
    Entry e;
    if (speed != speed_then) {
        e.kind = Entry::Kind::speed;
        e.value = speed;
        append(e);
    }
    if (pause != pause_then) {
        e.kind = Entry::Kind::pause;
        e.value = pause ? 1 : 0;
        append(e);
    }
}

// ---- giving up -----------------------------------------------------------------------------

void Match::surrender() {
    if (!stopped_.empty() || frozen_ || w_.seat_out(seat_)) return;
    if (host_) concede(seat_);
    else send_(0, encode(Surrender{w_.week()}));
}

void Match::concede(int seat) {
    if (!host_ || seat < 0 || seat >= static_cast<int>(kMaxSeats) || w_.seat_out(seat)) return;
    for (const Entry& e : queue_)
        if (e.kind == Entry::Kind::surrender && e.seat == seat) return;
    Entry e;
    e.kind = Entry::Kind::surrender;
    e.seat = static_cast<std::uint8_t>(seat);
    append(std::move(e));
}

void Match::try_begin() {
    if (!host_ || !w_.planning() || begun_week_ == w_.week() || !stopped_.empty() || held()) return;
    std::uint8_t need = 0;
    for (int g = 0; g < static_cast<int>(kMaxSeats); ++g)
        if (active(g))
            need = static_cast<std::uint8_t>(need | (1u << g));
    if (need == 0 || (status_.ready & need) != need) return;
    begin_now();
}

void Match::send_status() {
    if (host_) to_all(encode(status_));
}

void Match::seat_left(int seat) {
    if (seat < 0 || seat >= static_cast<int>(kMaxSeats) || !players_[static_cast<std::size_t>(seat)].playing)
        return;
    Player& p = players_[static_cast<std::size_t>(seat)];
    p.playing = p.away = p.deaf = false;
    differs_ = static_cast<std::uint8_t>(differs_ & ~(1u << seat));
    const auto bit = static_cast<std::uint8_t>(1u << seat);
    status_.playing = static_cast<std::uint8_t>(status_.playing & ~bit);
    status_.ready = static_cast<std::uint8_t>(status_.ready & ~bit);
    send_status();
    concede(seat);
    let_go();
    try_begin();
}

void Match::update(std::uint64_t now_ms) {
    now_ = now_ms;
    if (!stopped_.empty() || frozen_) return;
    const std::uint64_t now_at = here();
    if (host_) {
        waiting_ = 0;
        try_begin();
        planning_clock();
        follow_wishes();
        if (held()) {
            held_since_ = now_ms;
        } else if (!parked()) {
            // A speed change on its way counts already: time cleared for top speed (some 2000 ticks) takes
            // half a minute at the usual one, and no order would come before its end.
            const bool changing = std::any_of(queue_.begin(), queue_.end(),
                                              [](const Entry& e) { return e.kind == Entry::Kind::speed; });
            const bool fast = !changing && w_.scheduler().speed_level() == core::Scheduler::kFastPathLevel;
            const auto scale = static_cast<std::uint64_t>(changing ? 1 : std::max(1, w_.scheduler().tick_scale()));
            std::uint64_t want = now_at + (fast ? kFastLead : kLead) * scale;
            std::uint8_t slow = 0;
            for (std::size_t g = 0; g < kMaxSeats; ++g) {
                if (!players_[g].playing || static_cast<int>(g) == seat_) continue;
                const std::uint64_t reach = players_[g].tick + (fast ? kFastLag : kLag) * scale;
                if (reach < want) {
                    slow = static_cast<std::uint8_t>(slow | (1u << g));
                    want = reach;
                }
            }
            // Nor beyond the week's end: the next one starts at the usual speed.
            const std::uint64_t gone = w_.week_progress_ticks(), whole = w_.ticks_per_week();
            want = std::min(want, now_at + (gone < whole ? whole - gone : 0) + kLead);
            if (want > limit_) limit_ = want;
            if (now_at < limit_) held_since_ = now_ms;
            else if (now_ms - held_since_ > kWaitShownMs) waiting_ = slow;
        } else {
            held_since_ = now_ms;
        }
        flush();
        return;
    }
    if (parked() || now_at < limit_) held_since_ = now_ms;
    waiting_ = now_ms - held_since_ > kWaitShownMs ? static_cast<std::uint8_t>(1u << seat_) : std::uint8_t{0};
    if ((now_at != progress_tick_ || applied_ != progress_seq_) && now_ms - progress_at_ >= kProgressMs) {
        progress_at_ = now_ms;
        progress_tick_ = now_at;
        progress_seq_ = applied_;
        send_(0, encode(Progress{now_at, applied_, 0, 0}));
    }
}

bool Match::on_message(int seat, std::span<const std::uint8_t> m, std::uint64_t now_ms) {
    if (m.empty()) return false;
    now_ = std::max(now_, now_ms);
    const Msg id = static_cast<Msg>(m[0]);
    if (host_) {
        if (seat < 0 || seat >= static_cast<int>(kMaxSeats) || seat == seat_) return false;
        Player& p = players_[static_cast<std::size_t>(seat)];
        if (!p.playing) return false;
        if (!stopped_.empty()) return true;
        if (id == Msg::command) {
            Command c;
            if (!decode(m, c)) return false;
            if (c.ticket < p.next_ticket) return true;    // a repeat: already dealt with
            if (c.ticket > p.next_ticket) return false;   // one is missing: not possible on this link
            take_command(seat, c, now_);
            return true;
        }
        if (id == Msg::progress) {
            Progress g;
            // Nobody can be past what the host has cleared (one tick may step over it).
            if (!decode(m, g) || g.tick < p.tick || g.tick > limit_ + 10 || g.seq >= next_seq_) return false;
            p.tick = g.tick;
            if (g.check != 0) {
                if (p.checks.size() > 64) return false;
                p.checks[g.check] = g.hash;
                compare_checks();
            }
            return true;
        }
        if (id == Msg::week_ready) {
            WeekReady r;
            if (!decode(m, r)) return false;
            if (r.week != w_.week() || !w_.planning() || begun_week_ == w_.week()) {
                // Ahead of the host's own copy: he ended the week first. Keep it for when we get there.
                if (r.week == w_.week() + 1 && !w_.planning()) {
                    const auto bit = static_cast<std::uint8_t>(1u << seat);
                    early_ready_ = static_cast<std::uint8_t>(r.ready ? early_ready_ | bit : early_ready_ & ~bit);
                }
                return true;
            }
            const auto bit = static_cast<std::uint8_t>(1u << seat);
            status_.ready = static_cast<std::uint8_t>(r.ready ? status_.ready | bit : status_.ready & ~bit);
            send_status();
            try_begin();
            return true;
        }
        if (id == Msg::clock_wish) {
            ClockWish w;
            if (!decode(m, w)) return false;
            if (shared_clock()) wish(seat, w);
            return true;
        }
        if (id == Msg::surrender) {
            Surrender s;
            if (!decode(m, s)) return false;
            concede(seat);
            return true;
        }
        return false;
    }
    if (id == Msg::clock_wishes) {
        if (!decode(m, wishes_)) return false;
        const bool paused = ((wishes_.paused >> seat_) & 1) != 0;
        if (wishes_.speed[static_cast<std::size_t>(seat_)] == my_wish_.speed && paused == my_wish_.paused) wish_out_ = false;
        return true;
    }
    if (id == Msg::planning_clock) {
        PlanningClock c;
        if (!decode(m, c)) return false;
        clock_known_ = true;
        clock_week_ = c.week;
        clock_running_ = c.running;
        held_left_ = c.left_ms;
        deadline_ = now_ + c.left_ms;
        return true;
    }
    if (id == Msg::turn) {
        Turn t;
        if (!decode(m, t) || t.limit < limit_) return false;
        for (Entry& e : t.entries) {
            // An entry inside time already cleared might be too late here and in time elsewhere.
            if (e.seq != next_seq_ || e.tick < limit_) return false;
            ++next_seq_;
            queue_.push_back(std::move(e));
        }
        limit_ = t.limit;
        return true;
    }
    if (id == Msg::refusal) {
        Refusal r;
        if (!decode(m, r)) return false;
        const auto it = asked_.find(r.ticket);
        if (it == asked_.end()) return true;
        results_.push_back({r.ticket, it->second, refuse(refusal_text(r.why))});
        asked_.erase(it);
        return true;
    }
    if (id == Msg::week_status) {
        WeekStatus s;
        if (!decode(m, s)) return false;
        if (s.week == seen_week_) status_ = s;
        else if (s.week > seen_week_) ahead_ = s;
        else status_.playing = s.playing;
        return true;
    }
    if (id == Msg::stopped) {
        Stopped s;
        if (!decode(m, s)) return false;
        stop(s.why, false);
        return true;
    }
    return false;
}

}  // namespace goc::game::mp
