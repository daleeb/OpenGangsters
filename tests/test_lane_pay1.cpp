// Lane PAY1 (2026-12-01): wages and the pay / demand cards (review_2026-12
//  ..).
// Retail's weekly reset 0x460300 gates its demand ratchet, loyalty step and walk-out
// on the employer +0x74 (L104), not on the wage; the bill 0x6D3B20 and the short-pay hits
// 0x6D3E70 / 0x6D40A0 walk the gang's lists. The recode stood in a wage over 0 for both, so
// a man paid $0 was free for ever. Entity::no_employer now carries +0x74 == 0 (the city's
// mobile-list units); a man paid $0 is employed, loses 64 loyalty a week (ratio 0 <= 1,)
// and walks out under 16. GOCS v110 saves the flag.
// The stats ring's field 0 is 0x6DD2A0 (0x43B370), the Graphs Assets series
// and the Objectives wealth column (0x440390, 0x704E30 case 2).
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
#include "data/codec/dat_codec.h"
#include "game/ui/drag_payload.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool pay1_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> pay1_scene(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

std::unique_ptr<World> pay1_scene1() {
    return pay1_scene(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
}

int pay1_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

// A live hood of gang g on its lists (employed, not posted at a cell, not held).
std::size_t pay1_hood(const World& w, int g) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != g || e.raw_tag != 29) continue;
        if (e.no_employer || e.arrested || e.custody) continue;
        return i;
    }
    return SIZE_MAX;
}

void pay1_step_week(World& w) {
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.002);
}

}  // namespace

// Scene1's 44 section-15 units carry a gang code and no employer (0x42FC50); the
// rosters (sections 6-9) are employed. The predicate the bill / hits / reset read.
GOC_TEST(pay1_scene1_mobile_units_have_no_employer) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    int mobile = 0, listed = 0, listed_wage0 = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person || e.gang < 0) continue;
        if (e.no_employer) {
            ++mobile;
            EXPECT_EQ(static_cast<int>(e.wage), 0);
            EXPECT_EQ(static_cast<int>(e.source_section), 15);
            EXPECT(!goc::core::on_gang_lists(e, e.gang));
            // The book shows the authored word (no employer: the fallback).
            EXPECT_EQ(e.paid_wage(), static_cast<int>(e.baked_wage));
        } else if (goc::core::on_gang_lists(e, e.gang)) {
            ++listed;
            if (e.wage == 0) ++listed_wage0;
        }
    }
    EXPECT_EQ(mobile, 44);
    EXPECT_EQ(listed, 93);
    EXPECT_EQ(listed_wage0, 0);
}

// The roster count (ui::lieutenant_count, the stand-in for book +312 that the hood
// sheet's Promote, the drag promote and the Hoods page's 157 read) leaves the mobile-list
// tag-28 units out: Scene1's human gang counts 4 (it read 14, so every promote was refused).
GOC_TEST(pay1_roster_count_skips_mobile_units) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = pay1_human(*w);
    EXPECT(human >= 0);
    if (human < 0) return;
    // B: the authored class-28 manager (a section 6-9 owner on +0x1BC, type 28) holds no
    // lieutenant slot: 4 -> 3 (the three class-31 records on +0xFC / +0x11C).
    EXPECT_EQ(goc::game::ui::lieutenant_count(w->entities().all(), human), 3);
}

// A man paid $0 is still employed: the reset's block runs (L104), ratio 100 * 0 /
// demand = 0 -> -64 plus hostility +4 (L196), and he walks out once loyalty is
// under 16.
GOC_TEST(pay1_wage_zero_member_loses_loyalty_and_walks_out) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = pay1_human(*w);
    EXPECT(human >= 0);
    if (human < 0) return;
    const std::size_t man = pay1_hood(*w, human);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    all[man].wage = 0;
    all[man].loyalty = 100;
    const int host0 = all[man].attitude_hostility[static_cast<std::size_t>(human)];
    EXPECT(all[man].wage_demand > 0);
    EXPECT_EQ(all[man].paid_wage(), 0);   // the card shows $0, not the authored word
    EXPECT(all[man].underpaid());
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[man].gang, human);
    EXPECT_EQ(static_cast<int>(all[man].loyalty), 36);
    EXPECT_EQ(static_cast<int>(all[man].attitude_hostility[static_cast<std::size_t>(human)]),
              host0 + 4 > 255 ? 255 : host0 + 4);
    EXPECT(all[man].settled);
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[man].gang, -1);
    EXPECT_EQ(static_cast<int>(all[man].deserted_gang), human);
}

// A unit of the mobile list (no employer) takes no step, whatever his wage.
GOC_TEST(pay1_mobile_unit_takes_no_reset_step) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t unit = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && unit == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].no_employer)
            unit = i;
    EXPECT(unit != SIZE_MAX);
    if (unit == SIZE_MAX) return;
    all[unit].loyalty = 10;
    const int g = all[unit].gang;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[unit].gang, g);
    EXPECT_EQ(static_cast<int>(all[unit].loyalty), 10);
}

// 0x6D40A0 reaches a man paid $0 (he is on the lists); not a mobile unit, not the
// command person.
GOC_TEST(pay1_list_loyalty_add_reaches_wage_zero_member) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = pay1_human(*w);
    if (human < 0) return;
    const std::size_t man = pay1_hood(*w, human);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    all[man].wage = 0;
    all[man].loyalty = 100;
    const std::uint32_t boss1 = w->designated_boss_index1(static_cast<std::size_t>(human));
    const int boss_loy = boss1 ? all[boss1 - 1].loyalty : 0;
    std::vector<int> mobile_loy;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == human && e.no_employer)
            mobile_loy.push_back(e.loyalty);
    goc::core::gang_lists_loyalty_add(all, human, -10);
    EXPECT_EQ(static_cast<int>(all[man].loyalty), 90);
    if (boss1) EXPECT_EQ(static_cast<int>(all[boss1 - 1].loyalty), boss_loy);
    std::size_t k = 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == human && e.no_employer)
            EXPECT_EQ(static_cast<int>(e.loyalty), mobile_loy[k++]);
}

// The hire register 0x6D8D10 gives the man an employer (L26): a hired mobile unit
// is on the lists.
GOC_TEST(pay1_hire_register_sets_the_employer) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = pay1_human(*w);
    if (human < 0) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t unit = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && unit == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].gang != human && all[i].no_employer &&
            !all[i].arrested && !all[i].custody)
            unit = i;
    if (unit == SIZE_MAX) {
        std::printf("  (skipped: no rival mobile hood in Scene1)\n");
        return;
    }
    w->debug_list_recruit(static_cast<std::size_t>(human), static_cast<std::uint32_t>(unit) + 1);
    EXPECT(w->hire_listed(unit, World::ListedHire::Pool, 0));
    EXPECT_EQ(all[unit].gang, human);
    EXPECT(!all[unit].no_employer);
    EXPECT(goc::core::on_gang_lists(all[unit], human));
    EXPECT(all[unit].wage > 0);
}

// / GOCS v110: the flag survives a save; a man paid $0 stays employed after a load.
GOC_TEST(pay1_no_employer_save_round_trip) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = pay1_human(*w);
    if (human < 0) return;
    const std::size_t man = pay1_hood(*w, human);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    w->entities_mutable().all_mutable()[man].wage = 0;
    std::vector<char> flags;
    for (const Entity& e : w->entities().all()) flags.push_back(e.no_employer ? 1 : 0);
    const std::string tmp = goctest::temp_fixture("goc_pay1_v110");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = pay1_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& a2 = w2->entities().all();
    EXPECT_EQ(a2.size(), flags.size());
    for (std::size_t i = 0; i < a2.size() && i < flags.size(); ++i)
        if ((a2[i].no_employer ? 1 : 0) != flags[i]) {
            EXPECT(false);
            break;
        }
    EXPECT(!a2[man].no_employer);
    EXPECT_EQ(static_cast<int>(a2[man].wage), 0);
    EXPECT_EQ(goc::core::current_save_version(), 301u);   // FU1: v115 (+0x834); ACB1: v116; merge 51: v118-v120 Merge 52: W51L01 v121, W51L05 v123, W51L11 v125 (v122 / v124 unused).; merge 53: W51L03 v127, W51L15 v130, W51L25 v133, W51L36 v134; merge 54: W51L22 v139, W51L42 v151, W51L54 v156, W51L33 v160, W51L24 v161; merge 55: W51L41 v163, W51L29 v165, W51L46 v166, W51L30 v167, W51L47 v169, W51L51 v175, W51POLICE v181, W51L21B v184, W51L504 v186, W51SNITCH v187, W51L368 v189 (header), W51L28B v190, PR5CHIEF v191, PR4LASTWEEK v192, v193, GENCITYFBI v196, W51L500+GAPTRAFFIC v202; gapcity v204; people2 v215; civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
}

// The week's Assets sample is the 0x6DD2A0 rating (the stats ring's field 0).
GOC_TEST(pay1_week_stat_assets_is_the_wealth_rating) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pay1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    w->set_ticks_per_week(150);
    w->scheduler().set_speed_level(0);
    // FU1 (triage, int/50): 0x43B370 samples at rollover step 40 and the planning-end driver
    // 0x7669D0 (WK1's run_week_planners: the human's takings, the AI think's buys) runs after
    // it, so the live rating is the sample's only until the planners run. The planning halt
    // parks the rollover before them; unparked, the rollover runs them at its tail.
    w->set_planning_enabled(true);
    pay1_step_week(*w);
    EXPECT(w->planning());
    EXPECT(!w->history().empty());
    if (w->history().empty()) return;
    const goc::core::WeekStat& s = w->history().back();
    EXPECT_EQ(s.gang_assets.size(), w->gangs().size());
    for (std::size_t g = 0; g < s.gang_assets.size(); ++g)
        if (w->gangs()[g].active) EXPECT_EQ(s.gang_assets[g], w->gang_wealth_rating(g));
}

// Load audit: in every stock scenario a gang person with wage 0 is either a unit with
// no employer or the command person, so no shipped roster starts the game paid $0 (the
// rule change moves no stock run).
GOC_TEST(pay1_stock_scenarios_start_no_member_at_wage_zero) {
    if (!pay1_install()) { std::printf("  (skipped: no install)\n"); return; }
    std::error_code ec;
    int scenes = 0;
    for (const auto& de : fs::directory_iterator(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        const fs::path p = de.path();
        std::string ext = p.extension().string();
        for (char& c : ext) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        if (ext != ".dat") continue;
        auto w = pay1_scene(p);
        if (!w) continue;
        ++scenes;
        int bad = 0;
        for (const Entity& e : w->entities().all())
            if (e.kind == EntityKind::Person && e.gang >= 0 && e.wage == 0 &&
                goc::core::on_gang_lists(e, e.gang))
                ++bad;
        if (bad != 0)
            std::printf("  %s: %d listed people at wage 0\n", p.filename().string().c_str(), bad);
        EXPECT_EQ(bad, 0);
    }
    EXPECT(scenes > 0);
}
