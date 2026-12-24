// Fixed-step simulation scheduler. The original sim thread targets a ~30 ms tick
// (sub_729D90/sub_729DD0) decoupled from render framerate; the master entity update
// (sub_663EF0) runs the heavy phase every other tick. We reproduce the fixed step
// with an accumulator so the sim is deterministic and framerate-independent.
//
// SPEED MODEL (matches the original): fast-forward
// does NOT run more ticks — the tick RATE is constant and the discrete speed
// multiplier {1,2,4,8,10} becomes the tickScale (city+0x16D8) passed into the
// per-tick movement/anim update, which multiplies step distances and frame
// advances. The game clock advances `city time += 30 * tickScale` per tick, so
// tick_count() here counts SCALED TIME UNITS (+= multiplier per executed tick):
// weekly cadence (ticks_per_week units) arrives multiplier-times faster in
// wall-clock at fast-forward, exactly like the original.
//
// DETERMINISM CONTRACT: the sim must be a pure function of
// (state, tick_count). Wall-clock and frame pacing decide only HOW MANY ticks
// run per frame — never WHICH sim work happens at a given tick. Two rules
// enforce it here:
//   1. Game-time credit lands per EXECUTED tick (consume_tick), so a consumer
//      stepping the batch one tick at a time sees the exact per-tick clock and
//      can fire tick-indexed work (weekly commits) at the precise crossing
//      tick instead of at the frame-batch boundary.
//   2. The kMaxCatchUp burst cap DROPS WALL-CLOCK BACKLOG, never sim ticks:
//      the executed tick sequence stays gapless (…N, N+1, N+2…) and game time
//      simply slews (runs slower than real time) on slow frames — a speed
//      governor, not a tick skip.
//
// FAST PATH (AIThread_Tick 0x729DD0, thread body 0x729D90):
// retail paces every speed at the 30 ms deadline EXCEPT the top one. When the
// speed byte city+0x16D8 == 10, city+0x14E4 (pause) == 0 and city+0x16E8 (the
// week-complete latch) == 0 at the window's entry, the sim thread runs tick
// pairs (0x672EA0 + 0x663EF0) back to back under the CriticalSection until
// GetTickCount() - start >= 400 ms (0x190; do-while, so at least one tick),
// then Sleep(5). Top speed is CPU-bound, not 10x the 30 ms rate. The recode is
// single-threaded. SessionTick splits that same wall-clock window into
// presentation slices at tick boundaries. Same
// rule: the clock decides only HOW MANY ticks run; each executed tick is
// the same consume_tick + run_sim_tick, so the tick sequence (and so the sim)
// is identical to the paced path's.
#pragma once

#include <cstdint>
#include <functional>

namespace goc::core {

// The frame driver's wall clock for the speed-10 fast path (World::advance).
// `now` returns monotonic seconds; the burst ends after the first tick at which
// now() - start >= window_seconds (0x729DD0's do-while on GetTickCount).
// No clock (nullptr / empty now) = the paced path at every speed: headless
// runs, replays and --fixed-dt QA keep their tick counts.
struct FrameClock {
    std::function<double()> now;
    double window_seconds = 0.0;
    // 0x729DD0's Sleep(): wait until `until` (the clock's seconds). Real
    // clocks sleep; fake clocks advance their counter; empty = no wait.
    std::function<void(double until)> sleep_until;
    // Run on the sim side of each tick, before its clock credit (the
    // speed keys 0x663EF0 poll) and after it (the sound / telegram
    // inserts retail makes inside the entity updates). Either may be empty.
    std::function<void()> before_tick;
    std::function<void()> after_tick;
    // Multiplayer only. `may_tick` false = no tick may start now (an order is due first,
    // or the host has not cleared this far). `catch_up` = ticks to run at once although their
    // deadline has not come, for a PC that fell behind the host.
    std::function<bool()> may_tick;
    int catch_up = 0;
    // 0x729DD0 checks the speed byte on entry only. A presentation slice can
    // resume the same window even when a speed key changed the tick scale.
    bool resume_burst = false;
};
using FastPathClock = FrameClock;  // SP1's name


class Scheduler {
public:
    // tick_hz: simulation ticks per real second (default ~33.33 = 30 ms),
    // independent of the speed level.
    explicit Scheduler(double tick_hz = 1000.0 / 30.0);

    // Feed real elapsed seconds; returns the number of BASE-RATE ticks to run
    // now and credits game time for all of them up front. Caps the catch-up
    // burst at kMaxCatchUp ticks per pump (~a frame's worth of sim budget)
    // and DROPS the wall-clock backlog beyond it (slewing) so a stall or an
    // expensive tick can never snowball into a catch-up spiral.
    // Equivalent to begin_pump() + consume_tick() x budget.
    int pump(double real_dt_seconds);

    // Split pump (World::advance): bank real elapsed seconds and return this
    // frame's tick budget WITHOUT crediting game time yet. The caller runs
    // each tick and calls consume_tick() as it executes (accumulator -= one
    // tick, ticks_ += live multiplier), so tick_count() is exact at every
    // step and tick-indexed work (the weekly commit) can fire at the precise
    // crossing tick. When the burst cap is hit the surplus backlog is
    // dropped HERE (accumulator clipped to the budget) — wall-time slew,
    // never a tick skip. Unconsumed budget stays banked (an early stop —
    // the planning halt — may discard it explicitly via drop_backlog()).
    int begin_pump(double real_dt_seconds);
    void consume_tick();
    // Discard any banked fraction/backlog (the planning halt parks the sim;
    // wall-clock accrued behind the parked window must not burst on release).
    void drop_backlog() { accumulator_ = 0.0; }

    // Discrete speed levels 1,2,4,8,10 (index 0..4); level 0 is 1X. Pause is the
    // separate set_paused() flag, as in retail (0x663EF0 gates on city+0x14E4,
    // the speed byte is city+0x16D8).
    void set_speed_level(int level);
    int speed_level() const { return speed_level_; }
    // The tickScale to pass into the per-tick subsystem updates.
    int tick_scale() const { return speed_multiplier(speed_level_); }
    void set_paused(bool p) { paused_ = p; }
    bool paused() const { return paused_; }

    // Scaled time units: advances by speed_multiplier() per executed tick
    // (the original's city-time counter; weeks accrue against this).
    std::uint64_t tick_count() const { return ticks_; }
    double tick_seconds() const { return tick_dt_; }
    static int speed_multiplier(int level);  // level 0..4 -> {1,2,4,8,10}; else 1

    // Max base ticks per pump: 8 x ~3.5 ms movement tick ≈ 28 ms of sim, so a
    // slow frame recovers instead of spiralling (the wall-clock remainder is
    // dropped; the sim tick sequence itself never gaps).
    static constexpr int kMaxCatchUp = 8;

    // ---- speed-10 fast path (0x729DD0) ----------------------------------
    // The speed level whose byte is 10 (the only level 0x729DD0 bursts at).
    static constexpr int kFastPathLevel = 4;
    // Retail's busy window: 0x190 ms of back-to-back ticks, then Sleep(5).
    static constexpr double kRetailFastWindowSeconds = 0.400;
    static constexpr double kRetailFastSleepSeconds = 0.005;
    // The window the frame driver runs IS retail's 400 ms (the 25 ms
    // recode window, ruled 2026-11-30, is superseded by the 2026-12-04 ruling).
    static constexpr double kFastPathWindowSeconds = kRetailFastWindowSeconds;
    // Guard on ticks per burst (retail has none; a stuck clock must not hang the frame).
    static constexpr int kFastPathMaxTicks = 1 << 20;
    // 0x729DD0's entry test, scheduler side: speed 10 and not paused. The
    // week-complete latch (+0x16E8) is World's planning phase, which runs no
    // tick at all (World::advance returns before the pump).
    bool fast_path_ready() const {
        return !paused_ && speed_level_ == kFastPathLevel;
    }
    // Start a fast-path burst: the paced accumulator's banked wall time is
    // dropped (the burst is wall-clock bounded by its window, not by the
    // backlog, and nothing may burst on the next paced frame either) and the
    // burst's tick cap is returned. The caller consumes ticks one at a time
    // with consume_tick() until fast_window_spent() says stop.
    int begin_fast_burst() {
        accumulator_ = 0.0;
        return kFastPathMaxTicks;
    }
    // 0x729DD0 loop test: `while (GetTickCount() - start < 0x190)`, checked
    // AFTER each tick (do-while: the first tick always runs).
    static bool fast_window_spent(double start, double now, double window) {
        return now - start >= window;
    }

    // ---- retail's 0x729DD0 paced deadline --------------------------
    // The paced branch's next pass starts at max(entry + 30 ms, end of the tick):
    // an overlong tick is never made up (no credit for the time it took) and
    // there is no 8-tick cap (a stall's ticks all run). Wall-clock state only,
    // never saved. kPacedMaxLagSeconds is a recode guard (retail has none): a
    // debugger break / window drag must not replay for seconds.
    static constexpr double kPacedMaxLagSeconds = 1.0;
    void paced_reset(double now) { next_entry_ = now; paced_primed_ = true; }
    void paced_invalidate() { paced_primed_ = false; }
    // Frame start: prime on the first clocked frame, apply the lag guard.
    void paced_begin(double frame_now) {
        if (!paced_primed_) { paced_reset(frame_now); return; }
        if (frame_now - next_entry_ > kPacedMaxLagSeconds)
            next_entry_ = frame_now - kPacedMaxLagSeconds;
    }
    bool paced_due(double frame_now) const { return next_entry_ <= frame_now; }
    double paced_entry() const { return next_entry_; }
    // 0x729DD0: deadline = entry + 30 ms, then Sleep to it; a tick that
    // ran longer starts the next pass at once from its end.
    void paced_done(double entry, double cost) {
        next_entry_ = entry + (cost > tick_dt_ ? cost : tick_dt_);
    }

private:
    double tick_dt_;        // seconds per tick (speed-independent)
    double accumulator_ = 0.0;
    double next_entry_ = 0.0;      // Paced clock (wall seconds)
    bool paced_primed_ = false;
    std::uint64_t ticks_ = 0;   // scaled time units (see tick_count())
    int speed_level_ = 0;   // index into {1,2,4,8,10}
    bool paused_ = false;
};

}  // namespace goc::core
