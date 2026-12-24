// (2026-12-05, the OpenGangsters 1.3 release blocker): a 1.2 (GOCS v108) scenario game
// continued in 1.3 wrote saves 1.3 refused (savecompat runs L13_resave / L13_resave2: Continue
// on the v161 re-save of a 1.2 Scene1 game loaded nothing, `entity count saved 3473 vs live
// 3467`). Two store shapes the reload could not rebuild:
//   (1) the garage rule: a pre-v119 file boots the staged garage (Scene1: 29 cars, g3's
//       floor of 2), the session keeps that store, and its own saves carry the writer's stamp
//       (v161), which boots the exact rule (27 cars). Fixed in Session (retry_garage_stamp).
//   (2) the lieutenant's corpse walker joined the store at run time under source 0xFD,
//       below the runtime records' floor (0xFE), so no save carried it and every save written
//       after a lieutenant's death was refused, a native 1.3 game's too. Fixed in
//       World::drain_corpse_requests (source 0xFE, as every other runtime spawn).
// Each test failed on the unfixed code (ead9ab80) at the reload it names.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "platform/vfs/vfs.h"
#include "core/rng/rng.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

// One install-backed session (test_lane_r5_session.cpp's rig shape), fresh per use.
struct ResaveRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
    explicit ResaveRig(const char* tag) {
        if (!assets.load(vfs)) return;
        cfg.game_root = GOC_GAME_ROOT;
        cfg.scene = "Scene1";
        const fs::path ini = fs::path(goctest::temp_fixture_dir(tag).string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        cmd = std::make_unique<goc::game::SimCommands>(world);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, *cmd});
        session = std::make_unique<goc::game::Session>(*ctx);
        ok = true;
    }
};

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b;
    {
        std::ifstream f(path, std::ios::binary);
        b.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(out);
}

std::uint32_t file_stamp(const std::string& path) {
    goc::core::SaveGenIdentity gi;
    goc::core::peek_generation_identity(path, &gi);
    return gi.version;
}

// A live, on-map lieutenant (class 31: tag 28, type_index 31) of a gang; SIZE_MAX if none.
std::size_t find_lieutenant(const World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == 28 &&
            e.type_index == 31 && e.gang >= 0 && e.gang < 4)
            return i;
    }
    return SIZE_MAX;
}

// Kills a lieutenant the way; returns the corpse walker's index (SIZE_MAX on failure).
std::size_t kill_a_lieutenant(World& w) {
    const std::size_t lt = find_lieutenant(w);
    if (lt == SIZE_MAX) return SIZE_MAX;
    w.orders().clear(lt);
    const std::size_t n0 = w.entities().all().size();
    goc::core::DefaultRng rng(0x13u);
    if (!w.orders().die(lt, w.entities_mutable(), rng)) return SIZE_MAX;
    w.debug_run_ticks(1);   // the corpse joins the store at the world tick's boundary
    const auto& all = w.entities().all();
    for (std::size_t i = n0; i < all.size(); ++i)
        if (all[i].raw_tag == 16 && all[i].gang == -1) return i;
    return SIZE_MAX;
}

}  // namespace

// (1) A pre-v119 scenario file whose store holds the staged garage (the 1.2 shape: booted under
// the staged rule, restamped to v108) loads; the session's re-save is stamped with the current
// version and holds that same store; the re-save loads again, by the menu's file load
// (Continue / Load Game: Session::start_save) and by the in-session reload (the vault's Load).
GOC_TEST(resave13_migrated_scenario_resave_loads_again) {
    std::size_t exact_n = 0, staged_n = 0;
    const std::string v108 = goctest::temp_fixture("goc_resave13_v108");
    const std::string resave = goctest::temp_fixture("goc_resave13_resave");
    {
        ResaveRig r("goc_resave13_a");
        if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        exact_n = r.world.entities().all().size();
        r.world.set_scenario_boot_stamp(World::kStagedScenarioGarageStamp);
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        staged_n = r.world.entities().all().size();
        EXPECT(staged_n != exact_n);   // Scene1: g3 has no authored car, the floor seeds 2
        r.world.debug_set_week(3);
        EXPECT(goc::core::save_world_state(r.world, "Scene1", v108));
    }
    EXPECT(restamp(v108, 108));
    EXPECT_EQ(file_stamp(v108), 108u);
    {
        ResaveRig r("goc_resave13_b");
        const auto res = r.session->start_save(v108, 1, 0, "L. T");   // 1.2's file in 1.3
        EXPECT(res.started);
        if (!res.started) return;
        EXPECT_EQ(r.world.entities().all().size(), staged_n);
        r.world.debug_run_ticks(50);
        EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, resave));
    }
    EXPECT_EQ(file_stamp(resave), goc::core::current_save_version());
    {
        ResaveRig r("goc_resave13_c");
        const auto res = r.session->start_save(resave, 1, 0, "L. T");   // failed on ead9ab80
        EXPECT(res.started);
        if (!res.started) return;
        EXPECT(r.session->scene_name == "Scene1");
        EXPECT_EQ(r.world.week(), 3u);
        EXPECT_EQ(r.world.entities().all().size(), staged_n);
        // The in-session reload (Session::reload_from_save) takes the same retry.
        goc::core::SaveView sv;
        EXPECT(r.session->reload_from_save(resave, sv));
        EXPECT_EQ(r.world.entities().all().size(), staged_n);
    }
    {
        // A native file (an exact-garage store under the current stamp) still loads first time.
        ResaveRig r("goc_resave13_d");
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        EXPECT(goc::core::save_world_state(r.world, "Scene1", resave));
        ResaveRig r2("goc_resave13_e");
        EXPECT(r2.session->start_save(resave, 1, 0, "L. T").started);
        EXPECT_EQ(r2.world.entities().all().size(), exact_n);
    }
    std::error_code ec;
    fs::remove(v108, ec);
    fs::remove(resave, ec);
}

// (2) A save written after a lieutenant's death carries his corpse walker and loads, in a native
// session and in a migrated one (a staged-garage store, booted as a 1.2 file boots).
GOC_TEST(resave13_corpse_walker_rides_the_save) {
    const std::string file = goctest::temp_fixture("goc_resave13_walker");
    for (const bool migrated : {false, true}) {
        std::size_t n = 0, c = SIZE_MAX;
        std::string first, last;
        {
            ResaveRig r("goc_resave13_f");
            if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
            if (migrated) r.world.set_scenario_boot_stamp(World::kStagedScenarioGarageStamp);
            EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
            c = kill_a_lieutenant(r.world);
            EXPECT(c != SIZE_MAX);
            if (c == SIZE_MAX) return;
            const Entity& walker = r.world.entities().all()[c];
            EXPECT(walker.source_section >= 0xFE);   // a runtime record
            first = walker.name_first;
            last = walker.name_last;
            r.world.debug_run_ticks(40);   // the fall ends
            n = r.world.entities().all().size();
            EXPECT(goc::core::save_world_state(r.world, "Scene1", file));
        }
        // (migrated: a staged store under the current stamp, the re-save shape of (1))
        ResaveRig r("goc_resave13_h");
        const auto res = r.session->start_save(file, 1, 0, "L. T");   // failed on ead9ab80
        EXPECT(res.started);
        if (!res.started) return;
        const auto& all = r.world.entities().all();
        EXPECT_EQ(all.size(), n);
        if (all.size() != n) return;
        EXPECT_EQ(static_cast<int>(all[c].raw_tag), 16);
        EXPECT_EQ(all[c].gang, -1);
        EXPECT(!all[c].alive);
        EXPECT(all[c].name_first == first);
        EXPECT(all[c].name_last == last);
    }
    std::error_code ec;
    fs::remove(file, ec);
}

// migration: a 1.2 game's shops were installed without the block-centre reveal
// (0x525710 @0x5260EA, landed after 1.2), so their centres stay unknown and can never be
// bought for an illegal Set Up. A pre-v161 file replays the reveal for every hosted master at
// load; a current file keeps its saved bits as they are.
GOC_TEST(buy_centre_pre_v161_load_reveals_hosted_block_centres) {
    const std::string file = goctest::temp_fixture("goc_buyctr_mig");
    std::uint32_t ci = UINT32_MAX;
    int g = -1;
    {
        ResaveRig r("goc_buyctr_a");
        if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        auto& grid = const_cast<goc::core::CityGrid&>(*r.world.grid());
        const auto& cells = grid.cells();
        for (const goc::core::Cell& c : cells) {
            if (c.type < 1 || c.type > 10 || c.master_col != 0xFFFF || c.master_row != 0xFFFF ||
                c.runner_gang < 0 || c.runner_gang > 3)
                continue;
            const std::uint32_t cc = c.fine_col - c.fine_col % 5u + 2u;
            const std::uint32_t cr = c.fine_row - c.fine_row % 5u + 2u;
            const goc::core::Cell* ctr = grid.at(cc, cr);
            if (!ctr || ctr->type < 1 || ctr->type > 10 || ctr->master_col != 0xFFFF ||
                ctr->master_row != 0xFFFF || (cc == c.fine_col && cr == c.fine_row))
                continue;
            ci = static_cast<std::uint32_t>(ctr - cells.data());
            g = c.runner_gang;
            break;
        }
        EXPECT(ci != UINT32_MAX);
        if (ci == UINT32_MAX) return;
        // The 1.2 shape: the host's bit is missing on its block's centre.
        grid.cells_mutable()[ci].known_mask &=
            static_cast<std::uint8_t>(~(1u << static_cast<unsigned>(g)));
        EXPECT(goc::core::save_world_state(r.world, "Scene1", file));
    }
    const auto centre_known = [&](const World& w) {
        return w.grid() && w.grid()->cells()[ci].known_to(g);
    };
    {
        ResaveRig r("goc_buyctr_b");   // a current file: the saved bits stand
        EXPECT(r.session->start_save(file, 1, 0, "L. T").started);
        EXPECT(!centre_known(r.world));
    }
    EXPECT(restamp(file, 108));
    {
        ResaveRig r("goc_buyctr_c");   // 1.2's file: the reveal is replayed
        const auto res = r.session->start_save(file, 1, 0, "L. T");
        EXPECT(res.started);
        if (!res.started) return;
        EXPECT(centre_known(r.world));
    }
}

// Removed the heads of both traffic lists after 1.3. Scene1
// lost 39 vehicles, then gained 40 police cars at v267. These two
// cohorts must be reconstructed independently, even on the second load.
GOC_TEST(resave14_full_scenario_traffic_is_independent_of_the_garage_rule) {
    ResaveRig r("resave14_scenario");
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const auto old = goctest::temp_fixture("resave14_old");
    const auto current = goctest::temp_fixture("resave14_current");
    for (const std::uint32_t version : {108u, 161u}) {
        r.world.set_scenario_boot_stamp(version);
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        const auto trimmed = r.world.entities().size();
        r.world.set_scenario_boot_stamp(version, true);
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        const auto count = r.world.entities().size();
        EXPECT_EQ(count, trimmed + 39u);
        EXPECT(goc::core::save_world_state(r.world, "Scene1", old));
        EXPECT(restamp(old, version));
        const auto a = r.session->start_save(old, 1, 0, "L. T");
        EXPECT(a.started);
        if (!a.started) return;
        EXPECT_EQ(r.world.entities().size(), count);
        EXPECT(goc::core::save_world_state(r.world, "Scene1", current));
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(current, &gi));
        EXPECT(gi.full_traffic);
        EXPECT_EQ(gi.garage_staged, version == 108u);
        goc::core::SaveView sv{};
        EXPECT(r.session->reload_from_save(current, sv));
        EXPECT_EQ(r.world.entities().size(), count);
        EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
        EXPECT(goc::core::save_world_state(r.world, "Scene1", current));
        EXPECT(goc::core::peek_generation_identity(current, &gi));
        EXPECT(!gi.full_traffic && !gi.garage_staged && !gi.generator_stamp);
    }
    std::error_code ec;
    fs::remove(old, ec);
    fs::remove(current, ec);
}

GOC_TEST(resave14_new_city_keeps_the_original_generator_across_two_reloads) {
    ResaveRig r("resave14_generator");
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const auto current = goctest::temp_fixture("resave14_city");
    goc::core::SaveGenIdentity recipe;
    for (const auto version : {161u, 299u, 300u}) {
        recipe.version = version;
        EXPECT(r.session->generate_scene(7, 1, 1, "A. Vaccaro", &recipe));
        const auto count = r.world.entities().size();
        const auto name = r.world.gangs().at(0).name;
        const auto cash = r.world.gangs().at(0).cash;
        for (int i = 0; i < 2; ++i) {
            EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, current));
            goc::core::SaveGenIdentity gi;
            EXPECT(goc::core::peek_generation_identity(current, &gi));
            EXPECT_EQ(gi.version, goc::core::current_save_version());
            EXPECT_EQ(gi.generator_stamp, version);
            EXPECT(!gi.full_traffic);
            const auto a = r.session->start_save(current, 2, 2, "Other");
            EXPECT(a.started);
            if (!a.started) return;
            EXPECT_EQ(r.world.entities().size(), count);
            EXPECT(r.world.gangs().at(0).name == name);
            EXPECT_EQ(r.world.gangs().at(0).cash, cash);
        }
    }
    EXPECT(r.session->generate_scene(7, 1, 1, "Other"));
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, current));
    EXPECT(goc::core::peek_generation_identity(current, &recipe));
    EXPECT(!recipe.generator_stamp);
    std::error_code ec;
    fs::remove(current, ec);
}

GOC_TEST(fixes_session_rebuild_preserves_rules_and_stream) {
    ResaveRig r("fixes_rebuild");
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const auto file = goctest::temp_fixture("fixes_roundtrip");
    auto& w = r.world;
    for (const char* scene : {"Scene1", "new:20260712"}) {
        for (bool enabled : {true, false}) {
            r.settings->set_int("SP_FIX_ORIGINAL_BUGS", enabled ? 1 : 0);
            const auto started = r.session->start_pick(scene, 1, 1, "A. Vaccaro");
            EXPECT(started.started);
            if (!started.started) return;
            EXPECT_EQ(w.fix_original_bugs(), enabled);
            if (w.planning()) w.begin_working_week();
            w.scheduler().set_speed_level(4);
            w.advance(0.25);
            const auto count = w.entities().size();
            EXPECT(goc::core::save_world_state(w, r.session->scene_name, file));
            const auto state = w.debug_rng_state();
            w.debug_burn_rng(8);
            const auto next = w.debug_rng_state();
            r.settings->set_int("SP_FIX_ORIGINAL_BUGS", enabled ? 0 : 1);
            const auto loaded = r.session->start_save(file, 2, 2, "Other");
            EXPECT(loaded.started);
            if (!loaded.started) return;
            EXPECT_EQ(w.fix_original_bugs(), enabled);
            EXPECT_EQ(w.orders().fix_original_bugs(), enabled);
            EXPECT_EQ(w.grid()->fix_original_bugs(), enabled);
            EXPECT_EQ(w.entities().size(), count);
            EXPECT_EQ(w.debug_rng_state(), state);
            w.debug_burn_rng(8);
            EXPECT_EQ(w.debug_rng_state(), next);
            goc::core::SaveView sv{};
            EXPECT(r.session->reload_from_save(file, sv));
            EXPECT_EQ(w.debug_rng_state(), state);
            EXPECT_EQ(w.fix_original_bugs(), enabled);
        }
    }
    std::error_code ec;
    fs::remove(file, ec);
}
