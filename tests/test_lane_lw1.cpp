// (2026-12-01, 1.2.1): last week's event log survives the planning
// screen, as in retail. 0x437D70 (the order results t1 / the rival sightings
// t3) and the cell event bytes (Crime Hot Spots, the Rooftop's event icons)
// clear at the management screen's Begin teardown 0x5FDDB0 L24 -> 0x602E80,
// after "Begin the Working Week?" (0x5EE370) and the autosave (0x704420) -
// not at the rollover that opens the planning screen
// (probe_selected_events.txt, sweep7_eventlog_lifecycle.txt).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/drag_payload.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using goc::game::ui::UiCue;
using goc::game::ui::WidgetList;

namespace {

struct CueLog final : goc::game::ui::UiCues {
    void play(UiCue) override {}
};

// The management book over a world, as test_book_pages.cpp's BookRig builds it.
struct LwRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    CueLog cues;
    book::BookState st;
    book::BookConfirm confirm;
    std::optional<goc::data::ScenarioManifest> manifest;
    std::string scene_name = "Scene1";
    std::unique_ptr<goc::game::Session> session;
    bool help_mode = false;
    std::string help_popup;
    goc::game::ui::BizHover spine_hover;
    goc::game::ui::DragPayload drag;
    std::unique_ptr<book::BookScreen> screen;

    LwRig() {
        assets_ok = assets.load(vfs);
        if (auto mp = vfs.resolve("Data/Scenario.xtx"))
            manifest = goc::data::ScenarioManifest::load(mp->string());
        const fs::path ini =
            fs::path(goctest::temp_fixture_dir("goc_lw1_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(
            goc::game::AppContext{cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        session = std::make_unique<goc::game::Session>(*ctx);
        if (assets_ok)
            screen = std::make_unique<book::BookScreen>(
                book::BookContext{*ctx, *wq, cues, st, confirm, book::book_inks(assets),
                                  [](int) {}},
                book::BookShell{manifest, scene_name, *session},
                book::ChromeShell{help_mode, help_popup, spine_hover, drag},
                book::GangShell{drag});
    }
};

bool load_scene1(goc::core::World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// One played week's worth of log: a completed and a failed order of the human
// gang (t1), a sighting of a rival (t3) and a death on a cell (the event byte
// 2 and its block counter), then the ride to the week-1 rollover.
struct Seeded {
    int h = -1;
    std::size_t mine = SIZE_MAX, rival = SIZE_MAX, victim = SIZE_MAX;
    std::uint16_t vcol = 0, vrow = 0;
    int block_count = 0;
    bool ok = false;
};

Seeded seed_week_and_roll(goc::core::World& w, bool planning) {
    Seeded s;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) s.h = static_cast<int>(g);
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 28 && e.gang == s.h && s.mine == SIZE_MAX) s.mine = i;
        if (e.raw_tag >= 26 && e.raw_tag <= 30 && e.gang >= 0 && e.gang != s.h &&
            s.rival == SIZE_MAX)
            s.rival = i;
        if (e.raw_tag == 16 && e.on_map() && s.victim == SIZE_MAX) s.victim = i;
    }
    EXPECT(s.h >= 0 && s.mine != SIZE_MAX && s.rival != SIZE_MAX && s.victim != SIZE_MAX);
    if (s.h < 0 || s.mine == SIZE_MAX || s.rival == SIZE_MAX || s.victim == SIZE_MAX)
        return s;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(planning);
    w.advance(0.0);   // seeds the death marks (nothing dies)
    w.orders().log_order_result(s.mine, all[s.mine], OrderKind::ExtortBusiness, 40, 41,
                                goc::core::kResultCompleted);
    w.orders().log_order_result(s.mine, all[s.mine], OrderKind::BombBusiness, 50, 51,
                                goc::core::kResultFailed);
    w.orders().book_seen_rival(static_cast<std::uint32_t>(s.mine) + 1,
                               static_cast<std::uint32_t>(s.rival) + 1, all[s.rival].fine_col,
                               all[s.rival].fine_row);
    s.vcol = all[s.victim].fine_col;
    s.vrow = all[s.victim].fine_row;
    w.debug_kill_person(static_cast<std::uint32_t>(s.victim) + 1, 2);
    w.advance(0.1);
    const goc::core::Cell* c = w.grid()->at(s.vcol, s.vrow);
    EXPECT(c && (c->event_flags & 2) != 0);
    s.block_count = w.grid()->block_events(s.vcol / 5u, s.vrow / 5u).count;
    EXPECT(s.block_count >= 1);
    const std::uint32_t wk = w.week();
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    while (w.week() == wk && budget-- > 0) w.advance(ts);
    EXPECT_EQ(w.week(), wk + 1);
    EXPECT_EQ(w.planning(), planning);
    s.ok = w.week() == wk + 1 && w.planning() == planning;
    return s;
}

bool has_mine(const goc::core::World& w, const Seeded& s, OrderKind k) {
    for (const auto& r : w.orders().result_log())
        if (r.reporter_index1 == s.mine + 1 && r.kind == k && r.gang == s.h) return true;
    return false;
}

bool has_sighting(const goc::core::World& w, const Seeded& s) {
    for (const auto& r : w.orders().seen_rival_log())
        if (r.looker_index1 == s.mine + 1 && r.seen_index1 == s.rival + 1) return true;
    return false;
}

std::uint8_t event_byte(const goc::core::World& w, const Seeded& s) {
    const goc::core::Cell* c = w.grid()->at(s.vcol, s.vrow);
    return c ? c->event_flags : 0;
}

}  // namespace

// The planning screen after a played week: t1 (Last Week's Orders) and t3
// (Other Gangs) are filled and enabled, Retry Order is up on the failed order,
// the death's cell keeps its event byte and its block counter (Crime Hot
// Spots / the Rooftop icons). Begin empties all of them (0x5FDDB0 -> 0x602E80).
GOC_TEST(lw1_planning_keeps_last_weeks_log_until_begin) {
    LwRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const Seeded s = seed_week_and_roll(r.world, /*planning=*/true);
    if (!s.ok) return;
    EXPECT(has_mine(r.world, s, OrderKind::ExtortBusiness));
    EXPECT(has_mine(r.world, s, OrderKind::BombBusiness));
    EXPECT(has_sighting(r.world, s));
    EXPECT((event_byte(r.world, s) & 2) != 0);
    EXPECT(r.world.grid()->block_events(s.vcol / 5u, s.vrow / 5u).count >= s.block_count);
    const auto& bx = r.screen->context();
    EXPECT(book::gang_report_enabled(bx, nullptr, 1));
    EXPECT(book::gang_report_enabled(bx, nullptr, 3));
    // Retry Order (228, 0x4AF560) on the failed Bomb in the planning book.
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const auto has = [&](int id) {
        WidgetList wl;
        r.screen->gang.layout(ps, wl);
        for (const auto& w : wl.widgets())
            if (w.id == id) return true;
        return false;
    };
    r.st.roster.push_back(s.mine);
    r.st.roster_sel = 0;
    r.st.report_tab = 1;
    int failed = -1, k = 0;
    for (const auto& lr : r.world.orders().result_log()) {
        if (lr.gang != s.h) continue;
        if (lr.reporter_index1 == s.mine + 1 && lr.kind == OrderKind::BombBusiness) failed = k;
        ++k;
    }
    EXPECT(failed >= 0);
    r.st.report_idx = failed;
    EXPECT(has(book::kRepRetryId));
    // Begin the Working Week: the teardown clear, then the street.
    r.world.begin_working_week();
    EXPECT(!r.world.planning());
    EXPECT(r.world.orders().result_log().empty());
    EXPECT(r.world.orders().seen_rival_log().empty());
    EXPECT_EQ(static_cast<int>(event_byte(r.world, s)), 0);
    EXPECT_EQ(static_cast<int>(r.world.grid()->block_events(s.vcol / 5u, s.vrow / 5u).count),
              0);
    EXPECT(!book::gang_report_enabled(bx, nullptr, 1));
    EXPECT(!book::gang_report_enabled(bx, nullptr, 3));
    EXPECT(!has(book::kRepRetryId));
}

// No planning halt (autoplay / headless / the continuous test flow): Begin is
// the rollover instant, so the same clear runs there, before any new tick.
GOC_TEST(lw1_no_planning_rollover_still_clears) {
    goc::core::World w;
    if (!load_scene1(w)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const Seeded s = seed_week_and_roll(w, /*planning=*/false);
    if (!s.ok) return;
    EXPECT(!has_mine(w, s, OrderKind::BombBusiness));
    EXPECT(!has_sighting(w, s));
    EXPECT_EQ(static_cast<int>(event_byte(w, s)), 0);
}

// A save made on the planning screen (the recode's weekly autosave is written
// there too) carries last week's log and event bytes and reloads into the
// planning window with them; Begin on the loaded world clears them.
GOC_TEST(lw1_planning_save_round_trips_week_log) {
    goc::core::World w;
    if (!load_scene1(w)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const Seeded s = seed_week_and_roll(w, /*planning=*/true);
    if (!s.ok) return;
    const std::string tmp = goctest::temp_fixture("goc_lw1_planning_save");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    goc::core::World w2;
    EXPECT(load_scene1(w2));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT(w2.planning());
    const auto& a = w.orders().result_log();
    const auto& b = w2.orders().result_log();
    EXPECT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        EXPECT_EQ(a[i].reporter_index1, b[i].reporter_index1);
        EXPECT(a[i].kind == b[i].kind);
        EXPECT_EQ(static_cast<int>(a[i].code), static_cast<int>(b[i].code));
    }
    EXPECT(has_mine(w2, s, OrderKind::BombBusiness));
    EXPECT_EQ(w.orders().seen_rival_log().size(), w2.orders().seen_rival_log().size());
    EXPECT(has_sighting(w2, s));
    EXPECT_EQ(static_cast<int>(event_byte(w2, s)), static_cast<int>(event_byte(w, s)));
    EXPECT((event_byte(w2, s) & 2) != 0);
    EXPECT_EQ(static_cast<int>(w2.grid()->block_events(s.vcol / 5u, s.vrow / 5u).count),
              static_cast<int>(w.grid()->block_events(s.vcol / 5u, s.vrow / 5u).count));
    w2.begin_working_week();
    EXPECT(w2.orders().result_log().empty());
    EXPECT(w2.orders().seen_rival_log().empty());
    EXPECT_EQ(static_cast<int>(event_byte(w2, s)), 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// GH-BATCH3 #2 (player report): a dead man stays drawn on his cell until he is deleted; the iso
// view draws a Person with !alive && !corpse_swept. B (lane civilians r3)
// re-pin: the weekly sweep 0x660B70 (step 22) only unlinks him (0x407DCE -> 0x523E30, a list
// remove); World_cleanup_week 0x663A00 (step 34) ages him 0 -> 1 -> 2 and deletes him at the third
// rollover. A GOCS v234 save keeps the body (was: no bodies after a load).
GOC_TEST(gh3_corpse_stays_until_weekly_sweep) {
    goc::core::World w;
    if (!load_scene1(w)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    std::uint32_t victim = 0;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && !victim; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && !all[i].custody &&
            !all[i].aboard)
            victim = static_cast<std::uint32_t>(i) + 1;
    EXPECT(victim != 0);
    if (!victim) return;
    w.debug_kill_person(victim, 2);
    EXPECT(!w.entities().all()[victim - 1].alive);
    EXPECT(!w.entities().all()[victim - 1].corpse_swept);   // still drawn
    w.debug_run_weekly_entity_sweep();
    EXPECT(!w.entities().all()[victim - 1].corpse_swept);   // 0x660B70 only unlinks
    w.debug_week_cleanup_bodies();
    w.debug_week_cleanup_bodies();
    EXPECT(!w.entities().all()[victim - 1].corpse_swept);   // age 2
    w.debug_week_cleanup_bodies();
    EXPECT(w.entities().all()[victim - 1].corpse_swept);    // gone at the third 0x663A00
    const std::string tmp = goctest::temp_fixture("goc_gh3_corpse");
    goc::core::World w1;
    EXPECT(load_scene1(w1));
    w1.debug_kill_person(victim, 2);
    EXPECT(goc::core::save_world_state(w1, "Scene1", tmp));
    goc::core::World w2;
    EXPECT(load_scene1(w2));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT(!w2.entities().all()[victim - 1].alive);
    EXPECT(!w2.entities().all()[victim - 1].corpse_swept);   // v234: the body is saved
}
