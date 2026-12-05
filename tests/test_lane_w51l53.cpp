// L53 (ui_menu_modes): tutorials, identity, Objectives header,
// new City route, menu Economy, LUCKY for AI gangs, street orders.
// Install-backed through game/session (test_lane_r5_session.cpp's rig shape).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/menu_catalog.h"
#include "game/menu_flow.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book_tables.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace {

struct L53Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    std::unique_ptr<goc::game::MenuCatalog> catalog;
    bool ok = false;
};

L53Rig& rig() {
    static L53Rig r;
    static bool built = false;
    if (!built) {
        built = true;
        if (r.assets.load(r.vfs)) {
            r.cfg.game_root = GOC_GAME_ROOT;
            r.cfg.scene = "Scene1";
            const fs::path ini =
                fs::path(goctest::temp_fixture_dir("goc_w51l53_rig").string() + ".ini");
            std::error_code ec;
            fs::remove(ini, ec);
            r.settings = std::make_unique<goc::game::Settings>(ini);
            r.cmd = std::make_unique<goc::game::SimCommands>(r.world);
            r.ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
                r.cfg, r.vfs, r.assets, *r.settings, r.world, r.world, *r.cmd});
            r.session = std::make_unique<goc::game::Session>(*r.ctx);
            r.catalog = std::make_unique<goc::game::MenuCatalog>(r.vfs, "Scene1");
            r.session->set_manifest(&r.catalog->manifest);
            r.ok = true;
        }
    }
    return r;
}

goc::core::CityGenParams::LeaderIdentity blob(const char* f, const char* n, const char* l,
                                              bool female, int eth, std::uint32_t face) {
    goc::core::CityGenParams::LeaderIdentity b;
    b.first = f;
    b.nick = n;
    b.last = l;
    b.female = female;
    b.ethnic = eth;
    b.face = face;
    return b;
}

// Run the sim (no planning halt) until the week counter moves once.
bool roll_one_week(goc::core::World& w) {
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(false);
    const std::uint32_t w0 = w.week();
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    while (w.week() == w0 && budget-- > 0) w.advance(ts);
    return w.week() == w0 + 1;
}

const goc::core::Entity* command_of(const goc::core::World& w, std::size_t g) {
    const std::uint32_t b1 = w.designated_boss_index1(g);
    if (b1 == 0 || b1 > w.entities().all().size()) return nullptr;
    return &w.entities().all()[b1 - 1];
}

}  // namespace

// ---- (0x65FA00, 0x72BA90 L178, 0x7041E0 L36) -------------------------------
GOC_TEST(w51_344_tutorial_ends_at_first_rollover) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    auto a = r.session->start_pick("tutorial:Tutorial1", 1, 0, "L. T");
    EXPECT(a.started);
    if (!a.started) return;
    EXPECT(r.world.tutorial());
    EXPECT(r.world.outcome() == goc::core::Outcome::None);
    EXPECT(roll_one_week(r.world));
    EXPECT_EQ(r.world.week(), 1u);
    EXPECT(r.world.outcome() == goc::core::Outcome::Aborted);   // outcome 1, no victory evaluation
    // Tutorial3 starts at week 1: its first rollover is week 2, which ends it too.
    a = r.session->start_pick("tutorial:Tutorial3", 1, 0, "L. T");
    if (!a.started) return;
    EXPECT(r.world.tutorial());
    EXPECT(roll_one_week(r.world));
    EXPECT_EQ(r.world.week(), 2u);
    EXPECT(r.world.outcome() == goc::core::Outcome::Aborted);
}

GOC_TEST(w51_344_week3_tutorial_runs_victory) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    auto a = r.session->start_pick("tutorial:Tutorial1", 1, 0, "L. T");
    if (!a.started) return;
    EXPECT(r.world.tutorial());
    r.world.debug_set_week(2);   // the next rollover is week 3: the guard is only weeks 1 and 2
    EXPECT(roll_one_week(r.world));
    EXPECT_EQ(r.world.week(), 3u);
    EXPECT(r.world.outcome() != goc::core::Outcome::Aborted);
}

GOC_TEST(w51_344_load_clears_tutorial) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    auto a = r.session->start_pick("tutorial:Tutorial2", 1, 0, "L. T");
    if (!a.started) return;
    EXPECT(r.world.tutorial());
    a = r.session->start_pick("Scene1", 1, 0, "L. T");   // 0x653560 L747: every load clears it
    EXPECT(a.started);
    EXPECT(!r.world.tutorial());
    // A GOCS save written in a tutorial and loaded later is not a tutorial session (0x657D90).
    a = r.session->start_pick("tutorial:Tutorial2", 1, 0, "L. T");
    if (!a.started) return;
    const std::string file =
        goctest::temp_fixture_dir("goc_w51l53_tut").string() + ".gocsave";
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, file));
    goc::core::SaveView sv;
    EXPECT(r.session->reload_from_save(file, sv));
    EXPECT(!r.world.tutorial());
    std::error_code ec;
    fs::remove(file, ec);
}

// ---- (0x669210 / 0x669190 via 0x72BA90 case 4 / 6) ------------------------------------
GOC_TEST(w51_345_scenario_start_applies_identity) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    // Control: the authored names (empty blob = nothing applied, L29).
    r.session->set_leader_blob({});
    EXPECT(r.session->start_pick("Scene2", 1, 0, "L. T").started);
    std::string ctl[4];
    for (std::size_t g = 0; g < 4 && g < r.world.gangs().size(); ++g) ctl[g] = r.world.gangs()[g].name;
    const auto* c0 = command_of(r.world, 0);
    EXPECT(c0 != nullptr);
    if (!c0) return;
    const std::uint32_t hi = c0->face_bits & ~0x7FFFu;
    r.session->set_leader_blob(blob("Frank", "Ace", "Nitti", true, 3, 0x1234));
    EXPECT(r.session->start_pick("Scene2", 1, 0, "L. T").started);
    c0 = command_of(r.world, 0);
    EXPECT(c0 != nullptr);
    if (!c0) return;
    EXPECT(c0->name_first == "Frank" && c0->name_nick == "Ace" && c0->name_last == "Nitti");
    EXPECT_EQ(static_cast<int>(c0->gender), 2);
    EXPECT_EQ(static_cast<int>(c0->ethnic), 3);
    EXPECT_EQ(c0->face_bits & 0x7FFFu, 0x1234u);
    EXPECT_EQ(c0->face_bits & ~0x7FFFu, hi);
    EXPECT_EQ(static_cast<int>(c0->first_name), 0);
    EXPECT_EQ(static_cast<int>(c0->second_name), 0);
    EXPECT_EQ(static_cast<int>(c0->nick_name), 0);
    EXPECT(r.world.gangs()[0].name == "F. Nitti");
    for (std::size_t g = 1; g < 4 && g < r.world.gangs().size(); ++g)
        EXPECT(r.world.gangs()[g].name == ctl[g]);   // identity[1..3] are zero: untouched
}

GOC_TEST(w51_345_empty_forename_is_noop) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    r.session->set_leader_blob({});
    EXPECT(r.session->start_pick("Scene2", 1, 0, "L. T").started);
    const std::string before = r.world.gangs()[0].name;
    EXPECT(!r.world.apply_start_identity(0, "", "x", "Nitti", true, 3, 0x1234));
    EXPECT(r.world.gangs()[0].name == before);
}

GOC_TEST(w51_345_tutorial_start_and_restart_use_session_blob) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    r.session->set_leader_blob({});
    EXPECT(r.session->start_pick("tutorial:Tutorial2", 1, 0, "L. T").started);
    std::string ctl[4];
    for (std::size_t g = 0; g < 4 && g < r.world.gangs().size(); ++g) ctl[g] = r.world.gangs()[g].name;
    r.session->set_leader_blob(blob("Frank", "Ace", "Nitti", false, 2, 0x0101));
    EXPECT(r.session->start_pick("tutorial:Tutorial2", 1, 0, "L. T").started);
    EXPECT(r.world.gangs()[0].name == "F. Nitti");
    for (std::size_t g = 1; g < 4 && g < r.world.gangs().size(); ++g) {
        EXPECT(r.world.gangs()[g].name == ctl[g]);   // their own identity round-trips
        const auto* c = command_of(r.world, g);
        if (c) EXPECT_EQ(static_cast<int>(c->first_name), 0);
    }
    // A restart (no set_leader_blob) applies the block as it stands.
    EXPECT(r.session->start_pick("tutorial:Tutorial2", 1, 0, "L. T").started);
    EXPECT(r.world.gangs()[0].name == "F. Nitti");
}

// ---- (0x704E30, 0x650EE0 / 0x653560 city[8630]) ---------------------------------------
GOC_TEST(w51_346_description_per_start_kind) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    // A stock scenario: the manifest entry's text (0x450F80).
    EXPECT(r.session->start_pick("Scene2", 1, 0, "L. T").started);
    const auto* me = r.catalog->manifest ? r.catalog->manifest->by_stem("Scene2") : nullptr;
    if (me) {
        EXPECT(r.world.description().has_value());
        if (r.world.description()) EXPECT(*r.world.description() == me->description);
    }
    // A tutorial: its section-25 string.
    EXPECT(r.session->start_pick("tutorial:Tutorial1", 1, 0, "L. T").started);
    EXPECT(r.world.description().has_value());
    // A New City: none (0x654C50 L280), and no invented briefing.
    EXPECT(r.session->start_pick("new:31", 1, 0, "L. T").started);
    EXPECT(!r.world.description().has_value());
    EXPECT(r.world.victory().briefing.empty());
}

// ---- (0x7045F0) ----------------------------------------------------------------
GOC_TEST(w51_347_route_and_plate) {
    using goc::game::NewCityRoute;
    using goc::game::new_city_route;
    EXPECT(new_city_route(false, false) == NewCityRoute::Regenerate);
    EXPECT(new_city_route(false, true) == NewCityRoute::Regenerate);
    EXPECT(new_city_route(true, false) == NewCityRoute::EndToScenarios);
    EXPECT(new_city_route(true, true) == NewCityRoute::EndToTutorials);
    EXPECT_EQ(goc::game::ui::book::kConfirmNoButtons, 9003);   // 0x4A5800 style 9003
}

// ---- (0x450F80 0x657D90 @0x658071 / 0x654C50) --------------------
GOC_TEST(w51_348_scenario_and_tutorial_keep_their_own_economy) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    for (int band = 0; band <= 2; band += 2) {
        EXPECT(r.session->start_pick("Scene1", band, 0, "L. T").started);
        EXPECT_EQ(r.world.economy_strength(), 100);
        EXPECT(r.world.econ_state() != nullptr);
        if (r.world.econ_state()) EXPECT_EQ(r.world.econ_state()->strength_pct, 100);
        EXPECT(r.session->start_pick("tutorial:Tutorial1", band, 0, "L. T").started);
        EXPECT_EQ(r.world.economy_strength(), 100);
    }
    // The New City generator keeps the menu's 0 / 1 / 2 -> 80 / 100 / 120.
    EXPECT(r.session->start_pick("new:31", 0, 0, "L. T").started);
    EXPECT_EQ(r.world.economy_strength(), 80);
    EXPECT(r.session->start_pick("new:31", 2, 0, "L. T").started);
    EXPECT_EQ(r.world.economy_strength(), 120);
}

// ---- (0x59BAF0: every slot's +0x27C list, in slot order) ----------------------
namespace {
std::size_t gang_person(const goc::core::World& w, int g, std::size_t skip = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag != 30 && all[i].raw_tag != 31 && skip-- == 0)
            return i;
    return SIZE_MAX;
}
void make_lucky(goc::core::World& w, std::size_t i) {
    auto& e = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[i];
    e.ethnic = 14;
    e.first_name = 0;
    e.second_name = 0;
}
void open_news(goc::core::World& w) {
    for (std::size_t g = 0; g < 4; ++g) w.debug_set_news_latch(g, 0xFFFFFFFFu);
}
}  // namespace

GOC_TEST(w51_349_lucky_for_an_ai_gang_comes_from_its_list) {
    L53Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    EXPECT(r.session->start_pick("Scene1", 1, 0, "L. T").started);
    goc::core::World& w = r.world;
    const std::size_t a = gang_person(w, 1), b = gang_person(w, 2), c = gang_person(w, 1, 1);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX && c != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX || c == SIZE_MAX) return;
    // (b) joined this week but on no list: no LUCKY (the stand-in is gone).
    make_lucky(w, c);
    const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[c].joined_week = w.week() + 1;
    open_news(w);
    w.debug_news_at_rollover();
    EXPECT(w.news_lead().headline != "LUCKY'S IN TOWN!");
    // (a) listed on gang 1's +0x27C: LUCKY, gang 1's command in the sub-line, the man the subject.
    make_lucky(w, a);
    w.debug_list_recruit(1, static_cast<std::uint32_t>(a) + 1);
    open_news(w);
    w.debug_news_at_rollover();
    EXPECT(w.news_lead().headline == "LUCKY'S IN TOWN!");
    EXPECT_EQ(w.news_lead().subject_index1, static_cast<std::uint32_t>(a) + 1);
    // (c) a match on gang 2 as well: slot order, gang 1 wins.
    make_lucky(w, b);
    w.debug_list_recruit(2, static_cast<std::uint32_t>(b) + 1);
    open_news(w);
    w.debug_news_at_rollover();
    EXPECT_EQ(w.news_lead().subject_index1, static_cast<std::uint32_t>(a) + 1);
}
