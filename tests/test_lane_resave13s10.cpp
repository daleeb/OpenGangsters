// (2026-12-06): a Scene10 1.2 game re-saved by 1.3 loaded under the wrong garage
// rule. Scene10's staged and exact garage stores are equal in count (nothing refuses) and differ
// in 13 entities, so the size-refusal retry never fired: the reload booted the exact
// rule under the writer's stamp (161) and ~13 garage entities were mis-identified. Two fixes:
//   (1) GOCS v193: the writer records the garage rule its store was built under (header byte,
//       read by peek_generation_identity before the scene is built);
//   (2) a pre-v193 file of v119+ is probed: the loader counts the saved garage vehicles that
//       disagree with the booted store (World::last_load_garage_mismatch), and the session
//       reloads under the other rule when that fits strictly better (settle_garage_rule).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::World;

namespace {

struct S10Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
    explicit S10Rig(const char* tag) {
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

// The scene-boot store's identity by index: kind, tag, class, section, art row and owner of every
// entity below the runtime records (the garage cohort is in it).
using Sig = std::tuple<int, int, int, int, int, int>;
std::vector<Sig> boot_signature(const World& w) {
    std::vector<Sig> out;
    for (const Entity& e : w.entities().all())
        if (e.source_section < 0xFE)
            out.emplace_back(static_cast<int>(e.kind), e.raw_tag, static_cast<int>(e.type_index),
                             e.source_section, e.sprite_row, e.gang);
    return out;
}
// Only the garage vehicles' part: where the staged and exact stores differ.
std::vector<Sig> garage_signature(const World& w) {
    std::vector<Sig> out;
    std::size_t i = 0;
    for (const Entity& e : w.entities().all()) {
        if (e.source_section < 0xFE && e.kind == goc::core::EntityKind::Vehicle && e.gang >= 0)
            out.emplace_back(static_cast<int>(i), e.raw_tag, static_cast<int>(e.type_index),
                             e.source_section, e.sprite_row, e.gang);
        ++i;
    }
    return out;
}

// What a scene's two boots look like, and a 1.2-shaped file (staged, restamped v108).
struct Boots {
    std::vector<Sig> exact, staged;
    std::size_t exact_n = 0, staged_n = 0;
};
bool boot_both(const char* scene, const char* tag, Boots* b) {
    S10Rig r(tag);
    if (!r.ok) return false;
    if (!r.session->start_pick(scene, 1, 0, "L. T").started) return false;
    b->exact = garage_signature(r.world);
    b->exact_n = r.world.entities().all().size();
    r.world.set_scenario_boot_stamp(World::kStagedScenarioGarageStamp);
    if (!r.session->start_pick(scene, 1, 0, "L. T").started) return false;
    b->staged = garage_signature(r.world);
    b->staged_n = r.world.entities().all().size();
    return true;
}

}  // namespace

// The reported case. Scene10 booted staged, saved, restamped to v108 (1.2's file); 1.3 loads it
// (first pass: the staged rule by the stamp), re-saves it (stamp 161 in 1.3: no rule byte, built
// here by restamping the 1.4 writer's image); the 1.3 re-save reloads with the staged garage
// entities identical, by the menu load and by the in-session reload. The 1.4 re-save of it
// (unrestamped) carries the rule byte and reloads the same.
GOC_TEST(resave13s10_scene10_staged_resave_reloads_staged) {
    Boots b;
    if (!boot_both("Scene10", "goc_r13s10_a", &b)) { std::printf("  (no install - skip)\n"); return; }
    EXPECT_EQ(b.staged_n, b.exact_n);       // the shape that never refused
    EXPECT(b.staged != b.exact);            // 13 entities differ
    const std::string v108 = goctest::temp_fixture("goc_r13s10_v108");
    const std::string re14 = goctest::temp_fixture("goc_r13s10_re14");
    const std::string re13 = goctest::temp_fixture("goc_r13s10_re13");
    {
        S10Rig r("goc_r13s10_b");
        r.world.set_scenario_boot_stamp(World::kStagedScenarioGarageStamp);
        EXPECT(r.session->start_pick("Scene10", 1, 0, "L. T").started);
        EXPECT(r.world.scenario_garage_staged());
        r.world.debug_set_week(3);
        EXPECT(goc::core::save_world_state(r.world, "Scene10", v108));
    }
    EXPECT(restamp(v108, 108));
    {
        S10Rig r("goc_r13s10_c");
        EXPECT(r.session->start_save(v108, 1, 0, "L. T").started);   // 1.2's file in 1.4
        EXPECT(garage_signature(r.world) == b.staged);
        EXPECT(r.world.scenario_garage_staged());
        r.world.debug_run_ticks(30);
        EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, re14));
    }
    {   // the 1.4 re-save names the rule
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(re14, &gi));
        EXPECT(gi.has_garage_rule);
        EXPECT(gi.garage_staged);
        EXPECT_EQ(gi.version, goc::core::current_save_version());
    }
    {
        S10Rig r("goc_r13s10_d");
        EXPECT(r.session->start_save(re14, 1, 0, "L. T").started);
        EXPECT(garage_signature(r.world) == b.staged);
        EXPECT(r.world.scenario_garage_staged());
    }
    // the 1.3 shape: the same re-save without the rule byte, stamped 161
    {
        std::error_code ec;
        fs::copy_file(re14, re13, fs::copy_options::overwrite_existing, ec);
    }
    EXPECT(restamp(re13, 161));
    EXPECT_EQ(file_stamp(re13), 161u);
    {
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(re13, &gi));
        EXPECT(!gi.has_garage_rule);
    }
    {
        S10Rig r("goc_r13s10_e");
        EXPECT(r.session->start_save(re13, 1, 0, "L. T").started);   // wrong cars before the probe
        EXPECT(garage_signature(r.world) == b.staged);
        EXPECT(r.world.scenario_garage_staged());
        EXPECT_EQ(r.world.entities().all().size(), b.staged_n);
        // the in-session reload (the vault's Load) settles the same way
        goc::core::SaveView sv;
        EXPECT(r.session->reload_from_save(re13, sv));
        EXPECT(garage_signature(r.world) == b.staged);
        EXPECT(r.world.scenario_garage_staged());
    }
    std::error_code ec;
    fs::remove(v108, ec);
    fs::remove(re14, ec);
    fs::remove(re13, ec);
}

// A native file is never mis-detected: for each of Scene1..10, a native game (the exact rule) saved
// after some play loads under the exact rule, as a 1.4 file (rule byte) and as a 1.3 file (stamp
// 161, probed). And a staged game's 1.3 re-save loads staged in every scene (those whose counts
// differ refuse first and take the retry; Scene3 / Scene4 hold identical stores).
GOC_TEST(resave13s10_native_files_never_mis_detected_scene1_to_10) {
    for (int n = 1; n <= 10; ++n) {
        const std::string scene = "Scene" + std::to_string(n);
        Boots b;
        if (!boot_both(scene.c_str(), "goc_r13s10_f", &b)) { std::printf("  (no install - skip)\n"); return; }
        const std::string nat = goctest::temp_fixture("goc_r13s10_nat");
        const std::string nat13 = goctest::temp_fixture("goc_r13s10_nat13");
        const std::string stg = goctest::temp_fixture("goc_r13s10_stg");
        {
            S10Rig r("goc_r13s10_g");
            EXPECT(r.session->start_pick(scene, 1, 0, "L. T").started);
            EXPECT(!r.world.scenario_garage_staged());
            r.world.debug_set_week(2);
            r.world.debug_run_ticks(120);
            EXPECT(goc::core::save_world_state(r.world, scene, nat));
        }
        {
            std::error_code ec;
            fs::copy_file(nat, nat13, fs::copy_options::overwrite_existing, ec);
        }
        EXPECT(restamp(nat13, 161));
        for (const std::string* f : {&nat, &nat13}) {
            S10Rig r("goc_r13s10_h");
            EXPECT(r.session->start_save(*f, 1, 0, "L. T").started);
            EXPECT(!r.world.scenario_garage_staged());
            EXPECT_EQ(r.world.entities().all().size(), b.exact_n);
            EXPECT(garage_signature(r.world) == b.exact);
            EXPECT_EQ(r.world.last_load_garage_mismatch(), 0);
        }
        {   // a staged game, saved by the 1.3 writer's shape (no rule byte, stamp 161)
            S10Rig r("goc_r13s10_i");
            r.world.set_scenario_boot_stamp(World::kStagedScenarioGarageStamp);
            EXPECT(r.session->start_pick(scene, 1, 0, "L. T").started);
            r.world.debug_set_week(2);
            r.world.debug_run_ticks(120);
            EXPECT(goc::core::save_world_state(r.world, scene, stg));
        }
        EXPECT(restamp(stg, 161));
        {
            S10Rig r("goc_r13s10_j");
            EXPECT(r.session->start_save(stg, 1, 0, "L. T").started);
            EXPECT(garage_signature(r.world) == b.staged);
            EXPECT_EQ(r.world.entities().all().size(), b.staged_n);
        }
        std::error_code ec;
        fs::remove(nat, ec);
        fs::remove(nat13, ec);
        fs::remove(stg, ec);
    }
}

// The 1.4 writer's byte round-trips: an exact session writes 0, a staged one writes 1, and a
// staged game loaded from its own save writes 1 again; Scene10's re-save of a v108 file reloads
// staged with no probe (the byte decides).
GOC_TEST(resave13s10_rule_byte_round_trips) {
    const std::string a = goctest::temp_fixture("goc_r13s10_rb_a");
    const std::string b2 = goctest::temp_fixture("goc_r13s10_rb_b");
    {
        S10Rig r("goc_r13s10_k");
        if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
        EXPECT(r.session->start_pick("Scene10", 1, 0, "L. T").started);
        EXPECT(goc::core::save_world_state(r.world, "Scene10", a));
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(a, &gi));
        EXPECT(gi.has_garage_rule && !gi.garage_staged);
    }
    {
        S10Rig r("goc_r13s10_l");
        r.world.set_scenario_boot_stamp(World::kStagedScenarioGarageStamp);
        EXPECT(r.session->start_pick("Scene10", 1, 0, "L. T").started);
        EXPECT(goc::core::save_world_state(r.world, "Scene10", a));
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(a, &gi));
        EXPECT(gi.has_garage_rule && gi.garage_staged);
    }
    {
        S10Rig r("goc_r13s10_m");
        EXPECT(r.session->start_save(a, 1, 0, "L. T").started);   // stamp 193 but the byte says staged
        EXPECT(r.world.scenario_garage_staged());
        EXPECT_EQ(r.world.last_load_garage_mismatch(), 0);
        EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, b2));
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(b2, &gi));
        EXPECT(gi.has_garage_rule && gi.garage_staged);
    }
    std::error_code ec;
    fs::remove(a, ec);
    fs::remove(b2, ec);
}
