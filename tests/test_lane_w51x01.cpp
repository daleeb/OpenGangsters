// X01 pins: (the paced 0x729DD0 deadline), (the 400 ms window of the
// top speed with its hooks), (the sim-table start gate).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "game/session_tick.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::FrameClock;
using goc::core::Scheduler;
using goc::core::World;
using goc::data::Bytes;

namespace {

std::optional<std::vector<goc::data::Section>> x01_scene1() {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<goc::data::Section> secs;
    try {
        Bytes d = goc::data::decompress(raw);
        goc::data::parse_sections(d, secs);
    } catch (...) { return std::nullopt; }
    if (secs.empty()) return std::nullopt;
    return secs;
}

// A hand-driven wall clock: `t` moves only when a test (or a hook) moves it.
struct X01Clock {
    double t = 0.0;
    double tick_cost = 0.0;          // wall time each tick takes (after_tick adds it)
    int before = 0, after = 0, sleeps = 0;
    double last_sleep_until = -1.0;
    FrameClock make(double window = 0.0) {
        FrameClock c;
        c.now = [this] { return t; };
        c.window_seconds = window;
        c.sleep_until = [this](double u) { ++sleeps; last_sleep_until = u; if (u > t) t = u; };
        c.before_tick = [this] { ++before; };
        c.after_tick = [this] { ++after; t += tick_cost; };
        return c;
    }
};

}  // namespace

// 0x729DD0: deadline = entry + 30 ms; a tick that overran starts the next pass at once
// from its end, and the time it took is never made up (the accumulator ran 3 ticks here).
GOC_TEST(w51x01_paced_overrun_is_not_made_up) {
    World w;
    w.set_ticks_per_week(0);
    X01Clock clk;
    clk.t = 10.0;
    clk.tick_cost = 0.100;
    FrameClock c = clk.make();
    EXPECT_EQ(w.advance(0.0, &c), 1);     // primes at 10.0; the tick ends at 10.1
    EXPECT_EQ(w.advance(0.0, &c), 1);     // the frame at 10.1: one pass, not 3
    EXPECT_EQ(w.advance(0.0, &c), 1);
    EXPECT_EQ(clk.before, 3);
    EXPECT_EQ(clk.after, 3);
}

// No 8-tick cap: the sim thread keeps its 30 ms cadence through a UI stall (0x729DD0 has no cap).
// The recode's 1 s lag guard bounds a longer one.
GOC_TEST(w51x01_paced_stall_catches_up_uncapped) {
    World w;
    w.set_ticks_per_week(0);
    X01Clock clk;
    FrameClock c = clk.make();
    EXPECT_EQ(w.advance(0.0, &c), 1);
    clk.t = 1.0;
    const int n = w.advance(0.0, &c);
    EXPECT_EQ(n, 33);                      // not kMaxCatchUp (8)
    clk.t = 6.0;                           // a 5 s stall: the guard keeps 1.0 s
    const int m = w.advance(0.0, &c);
    EXPECT(m >= 33 && m <= 35);
}

GOC_TEST(w51x01_paced_pause_and_halt_leave_no_backlog) {
    World w;
    w.set_ticks_per_week(0);
    X01Clock clk;
    FrameClock c = clk.make();
    EXPECT_EQ(w.advance(0.0, &c), 1);
    w.scheduler().set_paused(true);
    clk.t = 2.0;
    EXPECT_EQ(w.advance(0.0, &c), 0);
    w.scheduler().set_paused(false);
    EXPECT(w.advance(0.0, &c) <= 1);       // no 2 s of ticks owed
    // The planning halt: parked frames keep the deadline current.
    World p;
    p.set_ticks_per_week(240);
    p.set_planning_enabled(true);
    p.scheduler().set_speed_level(4);
    X01Clock pc;
    FrameClock c2 = pc.make(1e9);
    EXPECT_EQ(p.advance(0.0, &c2), 24);
    EXPECT(p.planning());
    pc.t = 3.0;
    EXPECT_EQ(p.advance(0.0, &c2), 0);
    p.begin_working_week();
    EXPECT(p.advance(0.0, &c2) <= 1);
}

GOC_TEST(w51x01_no_clock_keeps_the_accumulator) {
    World w;
    w.set_ticks_per_week(0);
    EXPECT_EQ(w.advance(1.0), Scheduler::kMaxCatchUp);
}

GOC_TEST(w51x01_fast_window_is_retails_400ms) {
    EXPECT(Scheduler::kFastPathWindowSeconds == 0.400);
    EXPECT(Scheduler::kFastPathWindowSeconds == Scheduler::kRetailFastWindowSeconds);
    EXPECT(Scheduler::kFastPathMaxTicks >= (1 << 20));
}

// 0x729DD0 0x663EF0 L124: after the week's last tick the window keeps spinning (no
// work) to 400 ms, then the lock is released: sleep_until(start + window) once, one rollover.
GOC_TEST(w51x01_burst_idles_out_the_window_after_the_rollover) {
    World w;
    w.set_ticks_per_week(240);
    w.scheduler().set_speed_level(4);
    X01Clock clk;
    clk.t = 5.0;
    clk.tick_cost = 0.001;
    FrameClock c = clk.make(0.400);
    EXPECT_EQ(w.advance(0.0, &c), 24);
    EXPECT_EQ(w.week(), 1u);
    EXPECT_EQ(clk.sleeps, 1);
    EXPECT(clk.last_sleep_until == 5.400);
    EXPECT_EQ(clk.before, 24);
    EXPECT_EQ(clk.after, 24);
    // The window spent without a rollover: no idle-out call.
    World w2;
    w2.set_ticks_per_week(0);
    w2.scheduler().set_speed_level(4);
    X01Clock c2;
    c2.tick_cost = 0.1;
    FrameClock f2 = c2.make(0.400);
    EXPECT_EQ(w2.advance(0.0, &f2), 4);
    EXPECT_EQ(c2.sleeps, 0);
}

// 0x663EF0 runs before L836 (`time += 30 * speed`): a key step scales that tick, and
// the window keeps going (the do-while never re-tests the entry conditions).
GOC_TEST(w51x01_speed_key_mid_burst_scales_that_tick) {
    World w;
    w.set_ticks_per_week(0);
    w.scheduler().set_speed_level(4);
    X01Clock clk;
    clk.tick_cost = 0.125;                 // exact in binary: 8 ticks fill the 1.0 window
    FrameClock c = clk.make(1.0);
    int calls = 0;
    c.before_tick = [&] {
        if (++calls == 3) w.scheduler().set_speed_level(3);   // ']' / '[': one step down
    };
    EXPECT_EQ(w.advance(0.0, &c), 8);
    EXPECT_EQ(w.sim_ticks(), 20u + 6u * 8u);    // two ticks at 10X, then six at 8X
    EXPECT_EQ(w.scheduler().speed_level(), 3);
}

// The paced deadline decides only how many ticks a frame runs.
GOC_TEST(w51x01_paced_clock_state_matches_accumulator_scene1) {
    auto secs = x01_scene1();
    if (!secs) { std::printf("  [skip] no install/Scene1.dat\n"); return; }
    World b;
    EXPECT(b.load(*secs));
    b.set_ticks_per_week(2400);
    X01Clock clk;
    clk.t = 1.0;
    FrameClock c = clk.make();
    const double steps[] = {0.03, 0.2, 0.01, 0.07, 0.5, 0.03};
    std::size_t i = 0;
    while (b.sim_ticks() < 600) {
        clk.t += steps[i++ % 6];
        b.advance(0.0, &c);
    }
    World a;
    EXPECT(a.load(*secs));
    a.set_ticks_per_week(2400);
    const double ts = a.scheduler().tick_seconds();
    while (a.sim_ticks() < b.sim_ticks()) a.advance(ts);
    EXPECT_EQ(a.sim_ticks(), b.sim_ticks());
    const std::string pa = goctest::temp_fixture("goc_x01_a");
    const std::string pb = goctest::temp_fixture("goc_x01_b");
    EXPECT(goc::core::save_world_state(a, "x01", pa, nullptr));
    EXPECT(goc::core::save_world_state(b, "x01", pb, nullptr));
    std::ifstream fa(pa, std::ios::binary), fb(pb, std::ios::binary);
    const Bytes ba((std::istreambuf_iterator<char>(fa)), std::istreambuf_iterator<char>());
    const Bytes bb((std::istreambuf_iterator<char>(fb)), std::istreambuf_iterator<char>());
    EXPECT(ba == bb);
    std::error_code ec;
    fs::remove(pa, ec);
    fs::remove(pb, ec);
}

// A sim table that is not loaded is named, in retail's load order (0x650EE0 then
// 0x654C50), and an empty set names the first.
GOC_TEST(w51x01_first_missing_sim_table_names_the_file) {
    goc::game::AppAssets a;
    EXPECT(a.first_missing_sim_table() == "Data\\Business Suspicion.txt");
    a.suspicion_table.emplace();
    EXPECT(a.first_missing_sim_table() == "Data\\crime.txt");
}

// 0x729DD0's window spans multiple presents. The speed key
// scales the current tick (0x663EF0) through the rest of the window.
GOC_TEST(w51x01_fast_presents_keep_the_same_window_and_tick_hooks) {
    World w;
    w.set_ticks_per_week(0);
    w.scheduler().set_speed_level(4);
    X01Clock clk;
    clk.tick_cost = 1.0 / 128;
    auto c = clk.make();
    goc::game::FastWindow window;
    c.before_tick = [&] {
        if (++clk.before == 3) w.scheduler().set_speed_level(3);
    };
    for (int frame = 1; frame <= 13; ++frame) {
        window.step(w, 0.0, c);
        EXPECT_EQ(clk.after, frame * 4);
        EXPECT_EQ(clk.before, clk.after);
        EXPECT_EQ(clk.sleeps, 0);
    }
    EXPECT_EQ(w.scheduler().tick_count(), 2u * 10 + 50u * 8);
}

GOC_TEST(w51x01_fast_presents_idle_to_the_deadline_then_sleep_once) {
    World w;
    w.set_ticks_per_week(240);
    w.scheduler().set_speed_level(4);
    X01Clock clk;
    clk.tick_cost = 0.001;
    auto c = clk.make();
    goc::game::FastWindow window;
    for (int frame = 0; frame < 13; ++frame) {
        window.step(w, 0.0, c);
        EXPECT_EQ(w.week(), 1u);
        EXPECT_EQ(clk.after, 24);
    }
    EXPECT(clk.t == 0.400);
    c.before_tick = [&] {
        if (++clk.before == 25) EXPECT(clk.t == 0.400 + 0.005);
    };
    window.step(w, 0.0, c);
    EXPECT_EQ(w.week(), 2u);
    EXPECT_EQ(clk.after, 48);
}
