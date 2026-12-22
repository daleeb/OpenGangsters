// (after 1.1): retail's top speed runs the sim flat out.
// AIThread_Tick 0x729DD0 (thread body 0x729D90): when the speed byte city+0x16D8 == 10,
// city+0x14E4 (pause) == 0 and city+0x16E8 (the week-complete latch) == 0, the sim thread
// runs tick pairs (0x672EA0 + 0x663EF0) back to back until GetTickCount() - start >= 0x190
// (do-while), then Sleep(5); every other speed keeps the 30 ms deadline. The recode maps
// the window onto the frame loop (Scheduler::kFastPathWindowSeconds per frame, the
// FastPathClock World::advance takes). These pins hold the burst's budget logic, its stop
// conditions (the planning halt + the 0x65FA00 reset to speed 1, the latched outcome,
// pause, other speeds, no clock) and the contract: a fast-path run executes the
// same tick sequence as the paced run and leaves byte-identical state. SP1.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include <algorithm>
#include <cstddef>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/pick_mode.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/fast_forward_lock.h"
#include "game/ui/order_box.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "game/ui/world_strip.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::FastPathClock;
using goc::core::Scheduler;
using goc::core::World;
using goc::data::Bytes;

namespace {

std::optional<Bytes> sp1_read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::optional<std::vector<goc::data::Section>> sp1_scene1_sections() {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return std::nullopt;
    auto raw = sp1_read_file(dir / "Scene1.dat");
    if (!raw) return std::nullopt;
    std::vector<goc::data::Section> secs;
    try {
        Bytes decomp = goc::data::decompress(*raw);
        goc::data::parse_sections(decomp, secs);
    } catch (...) {
        return std::nullopt;
    }
    if (secs.empty()) return std::nullopt;
    return secs;
}

// A fake wall clock: every now() call advances it by `step` units. World::advance reads it
// once at the burst's start and once after each tick, so after k ticks now - start == k*step.
struct Sp1FakeClock {
    double t = 0.0;
    double step = 1.0;
    int calls = 0;
    FastPathClock make(double window) {
        FastPathClock c;
        c.now = [this] {
            ++calls;
            t += step;
            return t;
        };
        c.window_seconds = window;
        return c;
    }
};

std::string sp1_state_bytes_digest(const World& w, const char* tag, std::vector<std::uint8_t>& out) {
    const std::string p = goctest::temp_fixture(tag);
    if (!goc::core::save_world_state(w, "sp1", p, nullptr)) return {};
    auto b = sp1_read_file(p);
    std::error_code ec;
    fs::remove(p, ec);
    if (!b) return {};
    out = *b;
    return p;
}

}  // namespace

// ---------------------------------------------------------------------------
// Scheduler: the fast path's entry test and window test (0x729DD0)
// ---------------------------------------------------------------------------

GOC_TEST(lane_sp1_fast_path_entry_is_speed_10_unpaused_only) {
    Scheduler s;
    EXPECT_EQ(Scheduler::kFastPathLevel, 4);
    EXPECT_EQ(Scheduler::speed_multiplier(Scheduler::kFastPathLevel), 10);
    for (int lvl = 0; lvl <= 4; ++lvl) {
        s.set_speed_level(lvl);
        s.set_paused(false);
        EXPECT_EQ(s.fast_path_ready(), lvl == 4);   // only the byte-10 level bursts
        s.set_paused(true);
        EXPECT(!s.fast_path_ready());               // city+0x14E4 blocks it
    }
    // Retail's window constants (0x729DD0: cmp eax, 190h; push 5; Sleep).
    EXPECT(Scheduler::kRetailFastWindowSeconds == 0.400);
    EXPECT(Scheduler::kRetailFastSleepSeconds == 0.005);
    EXPECT(Scheduler::kFastPathWindowSeconds > 0.0);
    EXPECT(Scheduler::kFastPathWindowSeconds <= Scheduler::kRetailFastWindowSeconds);
}

GOC_TEST(lane_sp1_fast_window_test_is_a_do_while) {
    // `while (now - start < window)` after each tick: spent once now - start >= window.
    EXPECT(!Scheduler::fast_window_spent(0.0, 0.0249, 0.025));
    EXPECT(Scheduler::fast_window_spent(0.0, 0.025, 0.025));
    EXPECT(Scheduler::fast_window_spent(10.0, 10.5, 0.4));
    EXPECT(!Scheduler::fast_window_spent(10.0, 10.399, 0.4));
}

GOC_TEST(lane_sp1_fast_burst_drops_the_paced_backlog) {
    // The paced accumulator's banked wall time does not survive a burst: leaving the fast
    // path (speed down) starts the paced pump from zero, never a catch-up burst.
    Scheduler s;
    s.set_speed_level(4);
    const double ts = s.tick_seconds();
    EXPECT_EQ(s.begin_pump(0.75 * ts), 0);           // 0.75 tick banked
    EXPECT_EQ(s.begin_fast_burst(), Scheduler::kFastPathMaxTicks);
    for (int i = 0; i < 3; ++i) s.consume_tick();
    EXPECT_EQ(s.tick_count(), 30u);                  // 3 ticks x scale 10
    s.set_speed_level(3);
    EXPECT_EQ(s.begin_pump(0.5 * ts), 0);            // the 0.75 was dropped
    EXPECT_EQ(s.begin_pump(0.5 * ts), 1);
}

// ---------------------------------------------------------------------------
// World::advance: the burst's tick count and its stop conditions
// ---------------------------------------------------------------------------

GOC_TEST(lane_sp1_world_burst_runs_ticks_until_the_window_is_spent) {
    World w;
    w.set_ticks_per_week(0);   // no rollover in this pin
    w.scheduler().set_speed_level(4);
    Sp1FakeClock clk;
    // Window 10.5 units, 1 unit per now(): ticks until k*1 >= 10.5 -> 11 ticks.
    FastPathClock c = clk.make(10.5);
    EXPECT_EQ(w.advance(0.0, &c), 11);
    EXPECT_EQ(w.sim_ticks(), 110u);                  // scale 10 per tick
    EXPECT_EQ(clk.calls, 12);                        // start + one per tick
    // Window already spent at entry: the do-while still runs exactly one tick.
    FastPathClock c0 = clk.make(0.0);
    EXPECT_EQ(w.advance(0.0, &c0), 1);
    EXPECT_EQ(w.sim_ticks(), 120u);
    // A clock that never moves is cut at the safety cap.
    Sp1FakeClock stuck;
    stuck.step = 0.0;
    FastPathClock cs = stuck.make(1.0);
    EXPECT_EQ(w.advance(0.0, &cs), Scheduler::kFastPathMaxTicks);
}

GOC_TEST(lane_sp1_world_no_burst_off_speed_10_paused_or_without_a_clock) {
    World w;
    w.set_ticks_per_week(0);
    const double ts = w.scheduler().tick_seconds();
    Sp1FakeClock clk;
    FastPathClock c = clk.make(1000.0);
    // Speeds 1..8 keep the 30 ms pacing even with a clock. Re-pin (0x729DD0):
    // the paced pass now reads the wall clock (GetTickCount at entry) instead of banking `dt`,
    // so the frame is placed half a tick past the pass's entry and runs exactly one pass
    // (was: advance(ts) = one tick, clock never read).
    clk.step = 0.0;
    for (int lvl = 0; lvl <= 3; ++lvl) {
        w.scheduler().set_speed_level(lvl);
        clk.t = w.scheduler().paced_entry() + 0.5 * ts;
        EXPECT_EQ(w.advance(ts, &c), 1);
    }
    EXPECT(clk.calls > 0);                           // the paced pass reads the clock (was == 0)
    clk.step = 1.0;
    clk.calls = 0;
    // The window itself is the fast path only: at 10X the burst reads the clock as before.
    // Paused: nothing runs.
    w.scheduler().set_speed_level(4);
    w.scheduler().set_paused(true);
    EXPECT_EQ(w.advance(ts, &c), 0);
    w.scheduler().set_paused(false);
    // No clock (headless, replays, --fixed-dt QA): speed 10 stays paced.
    EXPECT_EQ(w.advance(ts), 1);
    FastPathClock empty;
    EXPECT_EQ(w.advance(ts, &empty), 1);
}

GOC_TEST(lane_sp1_burst_stops_at_the_planning_halt_and_speed_resets) {
    // The rollover's halt (city+0x16E8 latch) ends the burst at the crossing tick and
    // 0x65FA00 resets the speed byte to 1: the next frame runs nothing (planning), and after
    // Begin the Working Week the sim is paced at 1X - no burst resumes on its own.
    World w;
    w.set_ticks_per_week(240);                       // scaled units: 24 ticks at 10X
    w.set_planning_enabled(true);
    w.scheduler().set_speed_level(4);
    Sp1FakeClock clk;
    FastPathClock c = clk.make(1e9);
    EXPECT_EQ(w.advance(0.0, &c), 24);
    EXPECT(w.planning());
    EXPECT_EQ(w.week(), 1u);
    EXPECT_EQ(w.sim_ticks(), 240u);
    EXPECT_EQ(w.scheduler().speed_level(), 0);
    EXPECT_EQ(w.advance(0.0, &c), 0);                // parked
    w.begin_working_week();
    EXPECT(!w.planning());
    EXPECT(!w.scheduler().fast_path_ready());
    // Re-pin: the paced pass is clock-placed (0x729DD0); half a tick past the
    // deadline the planning release left runs one pass (was: advance(tick_seconds) = one tick).
    clk.step = 0.0;
    clk.t = w.scheduler().paced_entry() + 0.5 * w.scheduler().tick_seconds();
    EXPECT_EQ(w.advance(w.scheduler().tick_seconds(), &c), 1);
}

GOC_TEST(lane_sp1_burst_stops_at_a_rollover_without_planning) {
    // Planning off (autoplay / QA): no halt, but the week's last tick still ends the burst
    // (retail's city+0x16E8 latch: 0x663EF0 does no work for the rest of the window), so
    // one frame never carries two rollovers. The next burst runs on from the next tick.
    World w;
    w.set_ticks_per_week(240);
    w.scheduler().set_speed_level(4);
    Sp1FakeClock clk;
    FastPathClock c = clk.make(1e9);
    EXPECT_EQ(w.advance(0.0, &c), 24);
    EXPECT(!w.planning());
    EXPECT_EQ(w.week(), 1u);
    EXPECT_EQ(w.scheduler().speed_level(), 4);       // no planning halt, no reset here
    EXPECT_EQ(w.advance(0.0, &c), 24);
    EXPECT_EQ(w.week(), 2u);
    EXPECT_EQ(w.sim_ticks(), 480u);
}

GOC_TEST(lane_sp1_burst_stops_when_the_outcome_latches) {
    // A game-ending rollover skips the planning halt (the reel owns the screen) but no tick
    // follows the outcome in a burst (retail ends the session there, 0x72C570).
    auto secs = sp1_scene1_sections();
    if (!secs) { std::printf("  [skip] no install/Scene1.dat\n"); return; }
    World w;
    EXPECT(w.load(*secs));
    std::size_t human = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { human = g; break; }
    goc::core::VictoryInfo v = w.victory();
    v.type = 2;
    v.target_assets = 100000;
    w.set_victory(v);
    w.debug_set_gang_cash(human, 150000);            // WinMoney at the first rollover
    w.set_ticks_per_week(240);
    w.scheduler().set_speed_level(4);
    Sp1FakeClock clk;
    FastPathClock c = clk.make(1e9);
    const int ran = w.advance(0.0, &c);
    EXPECT(w.outcome() != goc::core::Outcome::None);
    EXPECT_EQ(w.week(), 1u);
    EXPECT_EQ(ran, 24);                              // stopped at the crossing tick
    EXPECT_EQ(w.sim_ticks(), 240u);
}

// ---------------------------------------------------------------------------
// The fast path runs the same tick sequence as the paced path
// ---------------------------------------------------------------------------

GOC_TEST(lane_sp1_fast_path_state_matches_paced_scene1) {
    auto secs = sp1_scene1_sections();
    if (!secs) { std::printf("  [skip] no install/Scene1.dat\n"); return; }
    const std::uint32_t kTpw = 2400;                 // scaled: 240 ticks a week at 10X
    const std::uint64_t kUnits = 10000;              // 1000 ticks, ~4 rollovers

    World a;
    EXPECT(a.load(*secs));
    a.set_ticks_per_week(kTpw);
    a.scheduler().set_speed_level(4);
    const double ts = a.scheduler().tick_seconds();
    while (a.sim_ticks() < kUnits) a.advance(ts);    // paced: 1 tick per pump

    World b;
    EXPECT(b.load(*secs));
    b.set_ticks_per_week(kTpw);
    b.scheduler().set_speed_level(4);
    // Irregular burst windows (the frame's wall clock), some crossing a rollover mid-burst.
    const double windows[] = {37.0, 0.0, 113.5, 5.0, 251.0, 64.25, 2.0, 190.0};
    Sp1FakeClock clk;
    std::size_t wi = 0;
    int bursts = 0;
    while (b.sim_ticks() + 10 * 252 <= kUnits) {
        FastPathClock c = clk.make(windows[wi++ % (sizeof(windows) / sizeof(windows[0]))]);
        EXPECT(b.advance(0.0, &c) > 0);
        ++bursts;
    }
    while (b.sim_ticks() < kUnits) b.advance(ts);
    EXPECT(bursts >= 4);

    EXPECT_EQ(a.sim_ticks(), kUnits);
    EXPECT_EQ(b.sim_ticks(), kUnits);
    EXPECT_EQ(a.week(), b.week());
    EXPECT_EQ(a.week(), static_cast<std::uint32_t>(kUnits / kTpw));

    std::vector<std::uint8_t> ba, bb;
    EXPECT(!sp1_state_bytes_digest(a, "goc_sp1_paced", ba).empty());
    EXPECT(!sp1_state_bytes_digest(b, "goc_sp1_fast", bb).empty());
    EXPECT_EQ(ba.size(), bb.size());
    std::size_t first_diff = SIZE_MAX;
    if (ba.size() == bb.size()) {
        for (std::size_t i = 0; i < ba.size(); ++i)
            if (ba[i] != bb[i]) { first_diff = i; break; }
    } else {
        first_diff = 0;
    }
    if (first_diff != SIZE_MAX)
        std::printf("  FAST-PATH LEAK: state diverges at byte 0x%zX\n", first_diff);
    EXPECT_EQ(first_diff, SIZE_MAX);
}

// ---------------------------------------------------------------------------
// The fast-forward input lock (user ruling 2026-11-30): 0x62D850 @0x62E0F3 (no pointer),
// 0x709380 L591 / 0x4EC770 L151 / 0x754E30 L406 (the views skip their mouse block), all
// gated on `speed byte >= 5 && !paused`.
// ---------------------------------------------------------------------------

GOC_TEST(lane_sp1_lock_is_speed_8_and_10_unpaused) {
    Scheduler s;
    for (int lvl = 0; lvl <= 4; ++lvl) {
        s.set_speed_level(lvl);
        s.set_paused(false);
        const bool want = Scheduler::speed_multiplier(lvl) >= 5;   // 8X, 10X
        EXPECT_EQ(goc::game::ui::fast_forward_input_lock(s), want);
        EXPECT_EQ(goc::game::ui::fast_forward_pointer_hidden(s, false), want);
        // dword_80C9E0 (the book up): the pointer shows, the views stay locked.
        EXPECT(!goc::game::ui::fast_forward_pointer_hidden(s, true));
        s.set_paused(true);   // city+0x14E4 lifts both
        EXPECT(!goc::game::ui::fast_forward_input_lock(s));
        EXPECT(!goc::game::ui::fast_forward_pointer_hidden(s, false));
    }
    EXPECT_EQ(Scheduler::speed_multiplier(3), 8);
}

GOC_TEST(lane_sp1_locked_strip_swallows_its_presses) {
    // The strip's slots are the views' press cases (0x709380 / 0x754E30 / 0x4EC770), past
    // the lock: a press on the strip is still the window's (consumed) but nothing acts; the
    // client below stays the city's.
    using goc::game::ui::StripStyle;
    using goc::game::ui::WorldStripWindow;
    goc::game::AppAssets assets;
    int pauses = 0, centres = 0, flips = 0, removes = 0, layers = 0;
    bool help = false;
    WorldStripWindow w(assets, StripStyle::Street,
                       {[&] { ++pauses; }, [&] { ++centres; },
                        [&](unsigned) { ++layers; }, [&] { ++flips; },
                        [&] { ++removes; }, nullptr},
                       &help);
    goc::present::Framebuffer fb;
    fb.w = 800;
    fb.h = 600;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    w.state.visible = true;
    w.locked = true;
    EXPECT(w.click(fc, 5.0f, 30.0f));                // 100 Pause: consumed
    EXPECT(w.click(fc, 24.0f + 6, 30.0f));           // 101 '?': consumed
    EXPECT(w.click(fc, 24.0f * 5 + 6, 30.0f));       // 105
    EXPECT(w.click(fc, 24.0f * 8 + 6, 30.0f));       // 108
    EXPECT(w.click(fc, 24.0f * 9 + 6, 30.0f));       // 109
    EXPECT_EQ(pauses + centres + flips + removes + layers, 0);
    EXPECT(!help);                                   // '?' did not arm
    EXPECT(!w.click(fc, 300.0f, 300.0f));            // the city client
    // Unlocked (1X / 2X / 4X or paused): the same press acts.
    w.locked = false;
    EXPECT(w.click(fc, 5.0f, 30.0f));
    EXPECT_EQ(pauses, 1);
}

namespace {

// Scene1, week 1, the street camera on the human HQ (the rig, trimmed).
struct Sp1StreetRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets, rooftop, city_plan};
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup{
        *book.ctx, *book.wq, book.cues,
        [](std::uint32_t) -> const goc::assets::Sprite* { return nullptr; },
        book.st.roster, book.st.roster_sel};
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit Sp1StreetRig(const char* tag) : book(tag) {
        ok = book.load() && book.session->view != nullptr;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        if (!ok) return;
        street.view = book.session->view.get();
        for (const goc::core::GangDef& g : book.world.gangs())
            if (g.human && g.hq_col >= 0) {
                hq_col = g.hq_col;
                hq_row = g.hq_row;
            }
    }
    // 0x5C6010 reads the compose's hit-rect list; the rig composes so it holds what the
    // view drew for the world and camera as they stand now.
    goc::game::FrameContext frame() {
        goc::game::FrameContext fc{fb, cam, 1, sel};
        street.build_pick(fc);
        return fc;
    }
    const std::vector<goc::core::Entity>& all() const { return book.world.entities().all(); }
    std::size_t hood() const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const goc::core::Entity& e = all()[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == h &&
                e.raw_tag == 29)
                return i;
        }
        return SIZE_MAX;
    }
    bool stand_outdoors(std::size_t i) {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1) continue;
                    goc::core::Entity& e = book.ent(i);
                    e.fine_col = static_cast<std::uint16_t>(c);
                    e.fine_row = static_cast<std::uint16_t>(rr);
                    e.sub_x = 48;
                    e.sub_y = 48;
                    return true;
                }
        return false;
    }
    // Centre the camera on man i; his body's screen point.
    void aim(std::size_t i, float& sx, float& sy) {
        const goc::core::Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 49));
        cam.world_to_screen(static_cast<float>(wx + wy),
                            static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h), sx, sy);
        sy -= 20.0f;
    }
    goc::platform::InputFrame press_at(float x, float y) const {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = x;
        in.click_y = in.mouse_y = y;
        return in;
    }
};

}  // namespace

GOC_TEST(lane_sp1_locked_street_ignores_client_and_order_box_presses) {
    // 0x709380 returns at L591 under the lock: the client press (hit 9: select / chip /
    // Order Box at the mouse) and the Order Box's 413-418 do nothing; unlocked they act.
    Sp1StreetRig r("sp1_lock");
    if (!r.ok || !r.book.assets.winicons_bank || r.hq_col < 0) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t hood = r.hood();
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX || !r.stand_outdoors(hood)) return;
    float px = 0.0f, py = 0.0f;
    r.aim(hood, px, py);
    // Locked: the press on the man selects nobody and opens no box.
    r.street.set_input_lock(true);
    {
        auto fc = r.frame();
        const auto in = r.press_at(px, py);
        r.street.world_click(fc, in, r.chip, r.popup, false);
    }
    EXPECT_EQ(r.street.street_selection(), SIZE_MAX);
    EXPECT(!r.street.order_box().open());
    // Unlocked: the same press selects him and opens the box.
    r.street.set_input_lock(false);
    {
        auto fc = r.frame();
        const auto in = r.press_at(px, py);
        r.street.world_click(fc, in, r.chip, r.popup, false);
    }
    EXPECT_EQ(r.street.street_selection(), hood);
    EXPECT(r.street.order_box().open());
    if (!r.street.order_box().open()) return;
    // Locked again: a press on the box's 413 (mode 0) is the box's (consumed) but arms
    // nothing; a press beside the box is not the box's.
    const goc::game::ui::OrderBox& b = r.street.order_box();
    const float bx = static_cast<float>(b.x() + 15);
    const float by = static_cast<float>(b.y() + 4 + 11);
    r.street.set_input_lock(true);
    goc::game::PickMode pick;
    {
        auto fc = r.frame();
        const auto in = r.press_at(bx, by);
        EXPECT(r.street.box_press(fc, in, pick, r.book.cmd, r.book.cues));
    }
    EXPECT_EQ(goc::game::armed_mode_of(pick), -1);
    {
        auto fc = r.frame();
        const auto in = r.press_at(static_cast<float>(b.x() + 27), by);
        EXPECT(!r.street.box_press(fc, in, pick, r.book.cmd, r.book.cues));
    }
    // Unlocked: 413 arms mode 0.
    r.street.set_input_lock(false);
    {
        auto fc = r.frame();
        const auto in = r.press_at(bx, by);
        EXPECT(r.street.box_press(fc, in, pick, r.book.cmd, r.book.cues));
    }
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
}
