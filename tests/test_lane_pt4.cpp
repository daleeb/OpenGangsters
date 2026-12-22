// (2026-11-29): a dead lieutenant's men are not lost
// (PT4). Tester: "if capos die the entire team dissolves and does not go back on
// file / in the office."
// Retail: the class-31 Die 0x496FF0 hands the fallen lieutenant's +0x114 crew to his first
// live man, re-made a class-28 head (0x4D9C20) and put on the fallen man's own +0x1C0
// (0x45C970 @0x49771E); it writes no gang list, so he stays on +0xFC with his +0x1A0 team.
// At the next rollover the gang weekly 0x6CFB30 (every gang slot, the human's too) runs his
// own weekly 0x48E140, whose dead arm calls his vt+0x158 0x48D8F0, and
// Gang_PurgeDeadMembers 0x6DF710 (L1338): his arms go to the gang (0x48D830), his cars to
// the garage +0x19C, his +0x114 / +0x1A0 men to the pool +0x13C with +0xBC / +0xC0 := 0,
// each +0x1C0 head (the heir among them) is re-made a 0xCC hood on the pool. The recode left
// every man's crew link on the dead man (the hoods pool takes crew link 0 only, the page tabs
// the live men only), so the team was in no view, for ever.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/command_tabs.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/frame_context.h"
#include "game/ui/book/hire_page.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"
#include "util/png.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool pt4_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> pt4_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

bool pt4_posted(const World& w, std::size_t i) {
    if (!w.grid()) return false;
    for (const auto& c : w.grid()->cells())
        if (c.runner_entity == i + 1) return true;
    return false;
}

// A page tab of gang g (a live class-31 lieutenant, not posted) and three hoods of the gang
// with no team, no squad and no order book entry that matters.
struct Pt4Team {
    std::size_t lt = SIZE_MAX;
    std::vector<std::size_t> men;
};

Pt4Team pt4_pick(World& w, int g, bool link_all) {
    Pt4Team t;
    auto& all = w.entities_mutable().all_mutable();
    for (const std::size_t i : goc::core::command_tabs(w, g))
        if (t.lt == SIZE_MAX && !pt4_posted(w, i) && !all[i].custody && !all[i].arrested)
            t.lt = i;
    if (t.lt == SIZE_MAX) return t;
    for (std::size_t i = 0; i < all.size() && t.men.size() < 3; ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.gang != g ||
            p.raw_tag != 29)
            continue;
        if (p.custody || p.arrested || p.parked || !p.squad.empty() || p.squad_leader1 != 0)
            continue;
        if (pt4_posted(w, i)) continue;
        t.men.push_back(i);
    }
    // The team join 0x48DE90: +0xC0 := the lieutenant, +0xBC := 0. `link_all` false leaves
    // the first man off the team (a hood drafted from the pool), the heir of the job test.
    for (std::size_t k = 0; k < t.men.size(); ++k) {
        all[t.men[k]].crew_leader_index1 =
            (k == 0 && !link_all) ? 0u : static_cast<std::uint32_t>(t.lt) + 1;
        all[t.men[k]].head_index1 = 0;
    }
    return t;
}

bool pt4_in_pool(const World& w, std::size_t i) {
    const auto pool = goc::game::ui::book::pool_hoods(w);
    return std::find(pool.begin(), pool.end(), i) != pool.end();
}

}  // namespace

// Off a job: the lieutenant's +0x114 is empty, so his Die hands nothing on (0x496FF0's
// no-heir arm); his three men stay on his +0x1A0 until the rollover, which puts them in the
// hoods pool. His arms and his car go back to the gang; the pistol he carried is taken out of
// his own armory first (the Die's tail), not out of the gang's stock.
GOC_TEST(pt4_dead_capo_off_a_job_team_back_in_the_pool_at_the_rollover) {
    if (!pt4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt4_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = goc::game::human_gang_idx(*w);
    EXPECT(hg >= 0);
    if (hg < 0) return;
    const Pt4Team t = pt4_pick(*w, hg, true);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3);
    if (t.lt == SIZE_MAX || t.men.size() != 3) return;
    auto& all = w->entities_mutable().all_mutable();
    const auto g = static_cast<std::size_t>(hg);
    w->mint_gang_car(g, 0, static_cast<std::uint32_t>(t.lt) + 1);   // KIT1: a held sedan (before the
    // reference below: the store grows)
    Entity& lt = all[t.lt];
    lt.squad.clear();
    lt.lt_armory = {0, 2, 1, 0, 0, 0};   // two pistols, a shotgun
    lt.weapon = 9;                       // he carries a pistol
    const std::int32_t pistols = w->armory(g)[World::kArmoryPistol];
    const std::int32_t shotguns = w->armory(g)[World::kArmoryShotgun];
    const int sedans = w->res_vehicle_pool(g, 0);
    const std::int32_t garage = w->gangs()[g].garage_vehicles;
    for (const std::size_t m : t.men) EXPECT(!pt4_in_pool(*w, m));
    w->debug_kill_person(static_cast<std::uint32_t>(t.lt) + 1, 2);
    w->debug_die_weapon(static_cast<std::uint32_t>(t.lt) + 1);   // The gun goes inside the Die
    // 0x496FF0: his own pistol dword drops, the gang's word does not.
    EXPECT_EQ(lt.lt_armory[1], 1);
    EXPECT_EQ(lt.weapon, 0);
    EXPECT_EQ(w->armory(g)[World::kArmoryPistol], pistols);
    // Until the rollover the men are still his (+0x1A0), and he is still a tab (the user's
    // ruling 2026-11-29: 0x5FF5E0 has no life test).
    for (const std::size_t m : t.men)
        EXPECT_EQ(all[m].crew_leader_index1, static_cast<std::uint32_t>(t.lt) + 1);
    EXPECT(goc::core::is_command_tab(*w, hg, t.lt));
    w->debug_run_weekly_crew_morale();
    int pooled = 0;
    for (const std::size_t m : t.men) {
        std::printf("  man #%zu: alive %d tag %u crew %u pool %d\n", m, all[m].alive ? 1 : 0,
                    static_cast<unsigned>(all[m].raw_tag), all[m].crew_leader_index1,
                    pt4_in_pool(*w, m) ? 1 : 0);
        EXPECT(all[m].alive);
        EXPECT_EQ(all[m].crew_leader_index1, 0u);
        EXPECT_EQ(all[m].head_index1, 0u);
        if (pt4_in_pool(*w, m)) ++pooled;
    }
    EXPECT_EQ(pooled, 3);
    // 0x48D830 and the +0x220 loop: arms and car back with the gang.
    EXPECT_EQ(w->armory(g)[World::kArmoryPistol], pistols + 1);
    EXPECT_EQ(w->armory(g)[World::kArmoryShotgun], shotguns + 1);
    EXPECT_EQ(w->res_vehicle_pool(g, 0), sedans + 1);
    EXPECT_EQ(w->gangs()[g].garage_vehicles, garage + 1);
    for (const std::int32_t a : lt.lt_armory) EXPECT_EQ(a, 0);
    EXPECT_EQ(goc::core::held_car_count(all, static_cast<std::uint32_t>(t.lt) + 1), 0);
    EXPECT(!goc::core::is_command_tab(*w, hg, t.lt));
    // A second rollover finds nothing more to do.
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(w->armory(g)[World::kArmoryPistol], pistols + 1);
    for (const std::size_t m : t.men) EXPECT(pt4_in_pool(*w, m));
}

// On a job: the lieutenant leads a crew-3 order with his squad (+0x114). His Die (here the
// fire tick's, OrderSystem::head_fell) makes the first live man a class-28 head running a
// copy of the order, joins the other two to him, and puts him on the fallen man's +0x1C0
// (0x45C970 @0x49771E): the recode's crew link. The heir here is a hood drafted from the pool
// (crew link 0), so before the port he was a class-28 head of no team, off the tabs and off
// the pool for good. At the rollover the heir and both men are in the pool.
GOC_TEST(pt4_dead_capo_on_a_job_heir_and_men_back_in_the_pool_at_the_rollover) {
    if (!pt4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt4_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = goc::game::human_gang_idx(*w);
    EXPECT(hg >= 0);
    if (hg < 0) return;
    const Pt4Team t = pt4_pick(*w, hg, false);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3);
    if (t.lt == SIZE_MAX || t.men.size() != 3) return;
    auto& store = w->entities_mutable();
    auto& all = store.all_mutable();
    std::vector<std::uint32_t> party;
    for (const std::size_t m : t.men) {
        w->orders().clear(m);
        party.push_back(static_cast<std::uint32_t>(m) + 1);
    }
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 3;
    o.dest_col = all[t.lt].fine_col;
    o.dest_row = all[t.lt].fine_row;
    w->orders().clear(t.lt);
    w->orders().assign(t.lt, o);
    w->orders().form_squad(t.lt, party, store);
    EXPECT_EQ(all[t.lt].squad.size(), 3u);
    all[t.lt].alive = false;
    all[t.lt].action = 13;
    w->orders().head_fell(t.lt, store);
    const std::size_t heir = t.men[0];
    std::printf("  heir #%zu: tag %u class %u crew %u team %zu; men +0xBC %u %u\n", heir,
                static_cast<unsigned>(all[heir].raw_tag),
                static_cast<unsigned>(all[heir].type_index), all[heir].crew_leader_index1,
                all[heir].squad.size(), all[t.men[1]].head_index1, all[t.men[2]].head_index1);
    EXPECT_EQ(static_cast<int>(all[heir].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[heir].type_index), 28);
    // 0x45C970 on the fallen lieutenant's +0x1C0.
    EXPECT(all[heir].team_head_seq > 0);
    EXPECT_EQ(all[heir].crew_leader_index1, static_cast<std::uint32_t>(t.lt) + 1);
    EXPECT_EQ(all[heir].squad.size(), 2u);
    for (std::size_t k = 1; k < 3; ++k) {
        EXPECT_EQ(all[t.men[k]].head_index1, static_cast<std::uint32_t>(heir) + 1);
        EXPECT_EQ(all[t.men[k]].crew_leader_index1, static_cast<std::uint32_t>(t.lt) + 1);
    }
    w->debug_run_weekly_crew_morale();
    int pooled = 0;
    for (const std::size_t m : t.men) {
        std::printf("  man #%zu: alive %d tag %u class %u crew %u +0xBC %u pool %d\n", m,
                    all[m].alive ? 1 : 0, static_cast<unsigned>(all[m].raw_tag),
                    static_cast<unsigned>(all[m].type_index), all[m].crew_leader_index1,
                    all[m].head_index1, pt4_in_pool(*w, m) ? 1 : 0);
        EXPECT_EQ(static_cast<int>(all[m].raw_tag), 29);
        EXPECT_EQ(all[m].crew_leader_index1, 0u);
        if (pt4_in_pool(*w, m)) ++pooled;
    }
    EXPECT_EQ(pooled, 3);
    EXPECT(all[heir].squad.empty());
}

// The same rollover arm runs for a rival gang (0x6CFB30 walks every slot): a dead AI
// lieutenant's men are back in that gang's pool (crew link 0), where its weekly hire and
// team build count them.
GOC_TEST(pt4_dead_ai_lieutenant_men_back_in_the_pool_at_the_rollover) {
    if (!pt4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt4_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = goc::game::human_gang_idx(*w);
    int ag = -1;
    for (int g = 0; g < 4 && ag < 0; ++g)
        if (g != hg && g < static_cast<int>(w->gangs().size()) &&
            w->gangs()[static_cast<std::size_t>(g)].active &&
            !goc::core::command_tabs(*w, g).empty())
            ag = g;
    EXPECT(ag >= 0);
    if (ag < 0) return;
    const Pt4Team t = pt4_pick(*w, ag, true);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3);
    if (t.lt == SIZE_MAX || t.men.size() != 3) return;
    auto& all = w->entities_mutable().all_mutable();
    all[t.lt].squad.clear();
    w->debug_kill_person(static_cast<std::uint32_t>(t.lt) + 1, 2);
    w->debug_run_weekly_crew_morale();
    for (const std::size_t m : t.men) {
        EXPECT(all[m].alive);
        EXPECT_EQ(all[m].crew_leader_index1, 0u);
    }
}

// The screenshots the lane hands back (GOC_PT4_SHOT_DIR set; skipped otherwise): the book on
// the gang page and the HOODS pool (right page 5, the pool +0x13C) after a human lieutenant
// with three men dies off a job, before and after the rollover. The three men are the pool's
// three cleverest hoods, so the Intelligence sort (key 0) shows them first once they are back.
GOC_TEST(pt4_shot_hoods_pool_after_capo_death) {
    std::string dir;
#ifdef _MSC_VER
    {
        char buf[512];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_PT4_SHOT_DIR") == 0 && len != 0) dir = buf;
    }
#else
    if (const char* v = std::getenv("GOC_PT4_SHOT_DIR")) dir = v;
#endif
    if (dir.empty()) { std::printf("  (skipped: GOC_PT4_SHOT_DIR unset)\n"); return; }
    rev3::BookRig r("pt4_shot");
    if (!r.load()) { std::printf("  (skipped: install absent)\n"); return; }
    namespace book = goc::game::ui::book;
    goc::core::World& w = r.world;
    const int hg = r.human();
    auto& all = w.entities_mutable().all_mutable();
    std::size_t lt = SIZE_MAX;
    for (const std::size_t i : goc::core::command_tabs(w, hg))
        if (lt == SIZE_MAX && !pt4_posted(w, i)) lt = i;
    std::vector<std::size_t> men = book::hoods_sorted(w, 0);
    EXPECT(lt != SIZE_MAX && men.size() >= 3);
    if (lt == SIZE_MAX || men.size() < 3) return;
    men.resize(3);
    for (const std::size_t m : men) {
        all[m].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
        all[m].head_index1 = 0;
    }
    r.st.roster_sel = 0;
    const auto shot = [&](const char* name) {
        book::rebuild_roster(r.st, w);
        book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::Gang,
                        goc::game::ui::BookRight::Hoods);
        r.st.hood_key = 0;
        r.st.hood_sel = -1;
        goc::present::Framebuffer fb;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        goc::present::Camera cam;
        goc::game::Selection sel;
        goc::game::FrameContext fc{fb, cam, 1, sel};
        r.screen->draw(fc);
        std::vector<std::uint8_t> rgba;
        rgba.reserve(fb.px.size() * 4);
        for (const auto& p : fb.px) {
            rgba.push_back(p.r);
            rgba.push_back(p.g);
            rgba.push_back(p.b);
            rgba.push_back(p.a);
        }
        const std::string path = (fs::path(dir) / name).string();
        EXPECT(goc::util::write_png_rgba(path, fb.w, fb.h, rgba));
        const auto pool = book::hoods_sorted(w, 0);
        std::printf("  wrote %s: %zu tab(s), pool %zu, first rows", path.c_str(),
                    goc::core::command_tabs(w, hg).size(), pool.size());
        for (std::size_t k = 0; k < pool.size() && k < 4; ++k) std::printf(" #%zu", pool[k]);
        std::printf(" (the men #%zu #%zu #%zu, the lieutenant #%zu)\n", men[0], men[1], men[2],
                    lt);
    };
    shot("pt4_0_alive.png");
    all[lt].squad.clear();
    w.debug_kill_person(static_cast<std::uint32_t>(lt) + 1, 2);
    shot("pt4_1_dead_before_rollover.png");
    // The dead tab selected: his card and his team (the user's ruling 2026-11-29).
    {
        book::rebuild_roster(r.st, w);
        const auto it = std::find(r.st.roster.begin(), r.st.roster.end(), lt);
        EXPECT(it != r.st.roster.end());
        if (it != r.st.roster.end()) r.st.roster_sel = static_cast<int>(it - r.st.roster.begin());
    }
    shot("pt4_1b_dead_tab_selected.png");
    w.debug_run_weekly_crew_morale();
    r.st.roster_sel = 0;
    shot("pt4_2_after_rollover.png");
    for (const std::size_t m : men) EXPECT(pt4_in_pool(w, m));
}

// The dead tab (the user's ruling 2026-11-29). Retail's tab builder 0x5FF5E0 takes every
// non-null +0xFC entry with no life test and the Die unlists nobody, so a dead lieutenant keeps
// his tab, his team under it, until the rollover's release (0x48E140 L1247 / 0x6DF710). The
// pool drag 0x67ED30 and the team join 0x48DE90 test no life either: a hood dropped on his tab
// joins his team, and goes back to the pool with it at the rollover. A man the verdict removed
// (no body) and the prisoner kill's victim (0x6D80A0 unlists him) show no tab.
GOC_TEST(pt4_dead_lieutenant_keeps_his_tab_until_the_rollover) {
    if (!pt4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt4_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = goc::game::human_gang_idx(*w);
    EXPECT(hg >= 0);
    if (hg < 0) return;
    const Pt4Team t = pt4_pick(*w, hg, true);
    EXPECT(t.lt != SIZE_MAX && t.men.size() == 3);
    if (t.lt == SIZE_MAX || t.men.size() != 3) return;
    auto& all = w->entities_mutable().all_mutable();
    // A fourth hood of the pool, for the drop on the dead tab.
    std::size_t extra = SIZE_MAX;
    for (const std::size_t i : goc::game::ui::book::pool_hoods(*w))
        if (extra == SIZE_MAX && i != t.men[0] && i != t.men[1] && i != t.men[2] &&
            all[i].squad.empty() && all[i].squad_leader1 == 0)
            extra = i;
    EXPECT(extra != SIZE_MAX);
    if (extra == SIZE_MAX) return;
    const std::size_t tabs0 = goc::core::command_tabs(*w, hg).size();
    const int team0 = w->team_size(t.lt);   // the three and any authored men of his
    EXPECT(team0 >= 3);
    all[t.lt].squad.clear();
    w->debug_kill_person(static_cast<std::uint32_t>(t.lt) + 1, 2);
    EXPECT(goc::core::is_command_tab(*w, hg, t.lt));
    EXPECT_EQ(goc::core::command_tabs(*w, hg).size(), tabs0);
    EXPECT_EQ(w->team_size(t.lt), team0);
    // 0x67ED30 -> 0x48DE90 on the dead tab.
    EXPECT_EQ(w->assign_to_team(extra, t.lt), 0);
    EXPECT_EQ(all[extra].crew_leader_index1, static_cast<std::uint32_t>(t.lt) + 1);
    EXPECT_EQ(w->team_size(t.lt), team0 + 1);
    // The card's verbs that need a live man stay refused (CHOICES, retail not read).
    EXPECT_EQ(w->demote_lieutenant(t.lt), -1);
    // Re-pin (0x67C7B0: no life test on the card's Kill): the dead tab's Kill
    // is accepted and delists him now (was: refused until the rollover).
    EXPECT(w->card_kill(t.lt));
    EXPECT(all[t.lt].delisted);
    w->debug_run_weekly_crew_morale();
    EXPECT(!goc::core::is_command_tab(*w, hg, t.lt));
    EXPECT(all[t.lt].delisted);
    EXPECT_EQ(goc::core::command_tabs(*w, hg).size(), tabs0 - 1);
    EXPECT(pt4_in_pool(*w, extra));
    for (const std::size_t m : t.men) EXPECT(pt4_in_pool(*w, m));
    // A lieutenant removed by a verdict (alive cleared, no body) shows no tab.
    const auto tabs = goc::core::command_tabs(*w, hg);
    EXPECT(!tabs.empty());
    if (!tabs.empty()) {
        Entity& c = all[tabs[0]];
        c.alive = false;   // case_delete's removal (justice.cpp): no action 13
        EXPECT(!goc::core::is_command_tab(*w, hg, tabs[0]));
    }
}

// GOCS v106: the delisted mark round-trips, so a released dead lieutenant's tab stays gone
// after a load and a dead one not yet released keeps his.
GOC_TEST(pt4_v106_delisted_round_trip) {
    if (!pt4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt4_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = goc::game::human_gang_idx(*w);
    const auto tabs = goc::core::command_tabs(*w, hg);
    EXPECT(tabs.size() >= 2);
    if (tabs.size() < 2) return;
    auto& all = w->entities_mutable().all_mutable();
    w->debug_kill_person(static_cast<std::uint32_t>(tabs[0]) + 1, 2);
    w->debug_kill_person(static_cast<std::uint32_t>(tabs[1]) + 1, 2);
    all[tabs[0]].delisted = true;   // released at a rollover
    const std::string path = goctest::temp_fixture("pt4_v106");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = pt4_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    const auto& a2 = w2->entities().all();
    std::size_t n = 0;
    for (const Entity& e : a2) n += e.delisted ? 1u : 0u;
    EXPECT_EQ(n, std::size_t{1});
    EXPECT(a2[tabs[0]].delisted);
    EXPECT(!goc::core::is_command_tab(*w2, hg, tabs[0]));
    EXPECT(goc::core::is_command_tab(*w2, hg, tabs[1]));
    fs::remove(path);
}
