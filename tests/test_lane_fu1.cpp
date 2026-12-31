// (for 1.3, the user's ruling 2026-12-01): three follow-ups.
// 1. The Graphs series as retail computes and stores them: 0x43B370 (the stats collector,
//    rollover step 40) writes six fields per gang a week; 0x440390 copies all six into
//    the series (Assets, Territory, Manpower, Loyalty as `(100 * v) >> 8`, Crimes,
//    Suspicion) and shares Overall Power from fields 0-2. Field 3 is 0x43B990
//    (the lists' mean +0x9C), field 4 gang +0x834 (0x4DB700's kind 21 / 23..28 filings,
//    zeroed by the gang weekly), field 5 gang +0x7C. A dead gang's fields are zeroed in
//    every frame of the ring. GOCS v115 saves +0x834.
// 2. The lawyer's and the accountant's Pay ('j') open the money clip (0x4182C0 / 0x418290)
//    whose shut commits the wage (0x417300 -> 0x6803C0, 0x4172C0 -> 0x680250); spinners
//    158 / 159 (0x5E9640 / 0x5E8BA0). The recode's +$5 step is gone.
// 3. 0x4DE430's police arms land on the police chief's own hostility +0x18+g through
//    vt+0x6C 0x5A2B10 (PoliceChief::a), not on the justice dept-favor word.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/fire/fire_system.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/accountant_page.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::WeekStat;
using goc::core::World;

namespace {

bool fu1_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<std::vector<goc::data::Section>> fu1_sections(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::unique_ptr<World> fu1_scene1() {
    auto secs = fu1_sections(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
    if (!secs) return nullptr;
    auto w = std::make_unique<World>();
    if (!w->load(*secs)) return nullptr;
    return w;
}

int fu1_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

// A live, employed, free hood of gang g.
std::size_t fu1_hood(const World& w, int g, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (i == skip || e.kind != EntityKind::Person || !e.alive || e.gang != g ||
            e.raw_tag != 29 || e.no_employer || e.arrested || e.custody)
            continue;
        return i;
    }
    return SIZE_MAX;
}

void fu1_step_week(World& w) {
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.002);
}

WeekStat fu1_frame(std::vector<long long> assets, std::vector<int> blocks,
                   std::vector<int> men) {
    WeekStat s;
    s.gang_assets = std::move(assets);
    s.gang_territory = std::move(blocks);
    s.gang_manpower = std::move(men);
    return s;
}

}  // namespace

// 0x440390: own = min(f0 / 1000, 20000) + f1 / 3 + f2, 100 * own / sum, then the
// remainder walk from gang 0 (at most four a pass) until the four make 100.
GOC_TEST(fu1_power_shares_retail_formula) {
    WeekStat a = fu1_frame({5000000, 3000000, 2000000, 0}, {30, 15, 9, 0}, {20, 10, 10, 0});
    goc::core::stats_power_shares(a, goc::GangSlots{});
    EXPECT_EQ(a.gang_power.size(), std::size_t{4});
    // own 5030 / 3015 / 2013 / 0 of 10058 -> 50 / 29 / 20 / 0, one short: gang 0 +1.
    EXPECT_EQ(a.gang_power[0], 51);
    EXPECT_EQ(a.gang_power[1], 29);
    EXPECT_EQ(a.gang_power[2], 20);
    EXPECT_EQ(a.gang_power[3], 0);
    // An empty frame (every gang 0): the walk hands each gang a point until 100.
    WeekStat z = fu1_frame({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0});
    goc::core::stats_power_shares(z, goc::GangSlots{});
    for (int g = 0; g < 4; ++g) EXPECT_EQ(z.gang_power[static_cast<std::size_t>(g)], 25);
    // The wealth term caps at 20000 (f0 >= 20,000,000); three short: gangs 0-2 +1.
    WeekStat c = fu1_frame({90000000, 20000000, 0, 0}, {0, 0, 3, 0}, {0, 0, 0, 1});
    goc::core::stats_power_shares(c, goc::GangSlots{});
    // own 20000 / 20000 / 1 / 1 of 40002 -> 49 / 49 / 0 / 0 (98), then +1 to gangs 0, 1.
    EXPECT_EQ(c.gang_power[0], 50);
    EXPECT_EQ(c.gang_power[1], 50);
    EXPECT_EQ(c.gang_power[2], 0);
    EXPECT_EQ(c.gang_power[3], 0);
}

// 0x43B370: the week's sample holds the ring fields. Power sums to 100 over the four
// slots, Manpower is +0x528 less the filled specialist slots, Suspicion the command's
// +0x7C, Loyalty the lists' mean as a percent, and the +0x834 counter starts over.
GOC_TEST(fu1_week_stat_fields_are_the_ring_fields) {
    if (!fu1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fu1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    w->set_ticks_per_week(150);
    w->scheduler().set_speed_level(0);
    fu1_step_week(*w);
    EXPECT(!w->history().empty());
    if (w->history().empty()) return;
    const WeekStat& s = w->history().back();
    const std::size_t n = w->gangs().size();
    EXPECT_EQ(s.gang_power.size(), n);
    long long sum = 0;
    for (std::size_t g = 0; g < n && g < 4; ++g) sum += s.gang_power[g];
    if (n == 4) EXPECT_EQ(sum, 100);
    const auto& all = w->entities().all();
    for (std::size_t g = 0; g < n; ++g) {
        const goc::core::GangDef& gd = w->gangs()[g];
        if (!gd.active) continue;
        EXPECT_EQ(s.gang_suspicion[g], static_cast<int>(gd.fbi_suspicion));
        int f2 = w->gang_list_strength(g);
        for (std::uint32_t i1 : {gd.accountant_index1, gd.attorney_index1})
            if (i1 > 0 && i1 <= all.size() && all[i1 - 1].alive &&
                all[i1 - 1].gang == static_cast<int>(g))
                --f2;
        EXPECT_EQ(s.gang_manpower[g], f2);
        EXPECT(s.gang_loyalty[g] >= 0 && s.gang_loyalty[g] <= 99);
        std::printf("  g%zu power %lld loyalty %d%% crimes %d suspicion %d manpower %d\n", g,
                    s.gang_power[g], s.gang_loyalty[g], s.gang_crimes[g],
                    s.gang_suspicion[g], s.gang_manpower[g]);
    }
}

// 0x4DB700 @0x4DB86E-@0x4DB884: kinds 21 and 23..28 add 1 to the criminal's employer's
// +0x834; other kinds, a man with no employer and the command person add nothing.
// (GOCS v118): the counter is not saved - a load leaves it 0, as retail's load builds
// every gang fresh (0x6CAB20's ctor zeroes +0x834 @0x6CB1A8).
GOC_TEST(fu1_violent_filings_count_on_the_gang_and_save) {
    if (!fu1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fu1_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int h = fu1_human(*w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const std::size_t man = fu1_hood(*w, h);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& js = w->justice();
    goc::core::DefaultRng rng(7);
    const auto& me = w->entities().all()[man];
    const auto file = [&](int kind, std::size_t perp) {
        (void)js.file_crime(kind, w->entities_mutable(), perp, 0, me.fine_col, me.fine_row,
                            w->grid(), rng);
    };
    const std::int32_t c0 = js.gang_crimes_week(h);
    for (int k : {21, 23, 24, 25, 26, 27, 28}) file(k, man);
    EXPECT_EQ(js.gang_crimes_week(h), c0 + 7);
    for (int k : {18, 20, 22, 29, 30}) file(k, man);
    EXPECT_EQ(js.gang_crimes_week(h), c0 + 7);
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].no_employer) {
            file(26, i);
            break;
        }
    const std::uint32_t boss1 = w->designated_boss_index1(static_cast<std::size_t>(h));
    if (boss1 > 0) file(26, boss1 - 1);
    EXPECT_EQ(js.gang_crimes_week(h), c0 + 7);
    js.set_gang_crimes_week((h + 1) % 4, 3);
    const std::string tmp = goctest::temp_fixture("goc_fu1_v115");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = fu1_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->justice().gang_crimes_week(h), 0);
    EXPECT_EQ(w2->justice().gang_crimes_week((h + 1) % 4), 0);
    EXPECT_EQ(goc::core::current_save_version(), 309u);   // ACB1: v116; merge 51: W51L61 v118, W51L58 v119, W51L09 v120 Merge 52: W51L01 v121, W51L05 v123, W51L11 v125 (v122 / v124 unused).; merge 53: W51L03 v127, W51L15 v130, W51L25 v133, W51L36 v134; merge 54: W51L22 v139, W51L42 v151, W51L54 v156, W51L33 v160, W51L24 v161; merge 55: W51L41 v163, W51L29 v165, W51L46 v166, W51L30 v167, W51L47 v169, W51L51 v175, W51POLICE v181, W51L21B v184, W51L504 v186, W51SNITCH v187, W51L368 v189 (header), W51L28B v190, PR5CHIEF v191, PR4LASTWEEK v192, v193, GENCITYFBI v196, W51L500+GAPTRAFFIC v202; gapcity v204; people2 v215; civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
}

// 0x4DE430's police arms (@0x4DE983 class 17/18 +16, @0x4DF3EA class 32 +64, x a2/100)
// call the chief's vt+0x6C 0x5A2B10: his own hostility +0x18+g, clamped at 255. The
// justice dept-favor word is not touched.
GOC_TEST(fu1_police_arm_lands_on_the_chief) {
    if (!fu1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fu1_scene1();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    auto* b00 = grid.block_claims_mutable(0, 0);
    EXPECT(b00 != nullptr);
    if (!b00) return;
    *b00 = {0, 0, 0, 0};
    goc::core::PoliceChief& chief = w->police_chief();
    chief.a = {10, 20, 30, 250};
    goc::core::FireContext fc;
    fc.grid = &grid;
    fc.police_chief = &chief;
    fc.justice = &w->justice();
    goc::core::FireSystem::CascadeVictim v;
    v.fine_col = 2;
    v.fine_row = 2;
    v.cls = 17;
    goc::core::FireSystem::violence_cascade(fc, /*perp*/ 1, 100, v, true);
    EXPECT_EQ(static_cast<int>(chief.a[1]), 36);
    EXPECT_EQ(static_cast<int>(chief.a[0]), 10);
    v.cls = 32;
    goc::core::FireSystem::violence_cascade(fc, /*perp*/ 3, 100, v, true);
    EXPECT_EQ(static_cast<int>(chief.a[3]), 255);
    EXPECT_EQ(static_cast<int>(chief.a[2]), 30);
    // A perp code above 3 moves nothing (0x5A2B10's `a2 <= 3`).
    goc::core::FireSystem::violence_cascade(fc, /*perp*/ 15, 100, v, true);
    EXPECT_EQ(static_cast<int>(chief.a[0]), 10);
}

// A retail save's ring (section 18) carries all six fields: the overlay plots them, with
// Power shared from fields 0-2 and Loyalty as a percent.
GOC_TEST(fu1_retail_save_ring_feeds_the_graphs) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Tutorials" / "Tutorial3.dat";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = fu1_sections(p);
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs, /*save_dialect=*/true));
    if (!w.grid()) return;
    w.apply_retail_overlay();
    const auto& rep = w.scenario_extras().report;
    EXPECT_EQ(w.history().size(), 2u);
    for (std::size_t r = 0; r < w.history().size(); ++r) {
        const WeekStat& s = w.history()[r];
        EXPECT(!s.gang_power.empty());
        long long sum = 0;
        for (std::size_t g = 0; g < s.gang_power.size(); ++g) {
            const auto& row = rep.stats_rows[r];
            EXPECT_EQ(s.gang_assets[g], static_cast<long long>(row[g * 6 + 0]));
            EXPECT_EQ(s.gang_territory[g], row[g * 6 + 1]);
            EXPECT_EQ(s.gang_manpower[g], row[g * 6 + 2]);
            EXPECT_EQ(s.gang_loyalty[g], (100 * row[g * 6 + 3]) >> 8);
            EXPECT_EQ(s.gang_crimes[g], row[g * 6 + 4]);
            EXPECT_EQ(s.gang_suspicion[g], row[g * 6 + 5]);
            sum += s.gang_power[g];
        }
        if (s.gang_power.size() == 4) EXPECT_EQ(sum, 100);
    }
    if (w.history().size() == 2) EXPECT_EQ(w.history()[1].gang_assets[0], 21310);
}

namespace {
// Give the human gang a specialist (spec 1 accountant / 2 lawyer) on a live hood.
std::size_t fu1_retain(rev3::BookRig& r, int spec) {
    const int h = r.human();
    if (h < 0) return SIZE_MAX;
    auto& gd = const_cast<goc::core::GangDef&>(r.world.gangs()[static_cast<std::size_t>(h)]);
    std::uint32_t& slot = spec == 1 ? gd.accountant_index1 : gd.attorney_index1;
    const auto& all = r.world.entities().all();
    if (slot > 0 && slot <= all.size() && all[slot - 1].alive) return slot - 1;
    const std::size_t i = fu1_hood(r.world, h);
    if (i == SIZE_MAX) return i;
    r.ent(i).raw_tag = static_cast<std::uint8_t>(spec == 1 ? 26 : 27);
    slot = static_cast<std::uint32_t>(i) + 1;
    return i;
}

template <typename Page>
void fu1_clip_cycle(rev3::BookRig& r, const Page& page, int spec, int pay_id,
                    ui::BookLeft left) {
    const std::size_t man = fu1_retain(r, spec);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    r.st.open = true;
    r.st.left_mode = left;
    r.ent(man).wage = 50;
    const ui::PageSpace ps = ui::page_space(640, 480);
    EXPECT(rev3::press(page, ps, pay_id));   // 'j': open on him, +16696 := his wage
    EXPECT(r.st.pay_clip_ent == man && r.st.pay_clip_spec == spec && !r.st.pay_clip_hood);
    EXPECT_EQ(r.st.pay_clip_value, 50);
    EXPECT(rev3::press(page, ps, 158));
    EXPECT(rev3::press(page, ps, 158));
    EXPECT(rev3::press(page, ps, 159));
    EXPECT_EQ(r.st.pay_clip_value, 51);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[man].wage), 50);   // staged only
    EXPECT(rev3::press(page, ps, pay_id));   // 'j' again: the shut commits
    EXPECT(r.st.pay_clip_ent == SIZE_MAX && r.st.pay_clip_spec == 0);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[man].wage), 51);
    EXPECT(!rev3::press(page, ps, 158));     // shut: no spinners
    // Leaving the page commits too (0x414BA0 case 8 for the lawyer).
    EXPECT(rev3::press(page, ps, pay_id));
    r.st.pay_clip_value = 60;
    r.st.left_mode = ui::BookLeft::Gang;
    book::pay_clip_sync(r.bx());
    EXPECT(r.st.pay_clip_ent == SIZE_MAX);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[man].wage), 60);
}
}  // namespace

// The lawyer card's 'j' (0x5E8D70): 0x4182C0 opens the clip on the lawyer, 158 / 159 step
// it (0x5E9640), 0x417300 shuts it and 0x6803C0 commits the wage.
GOC_TEST(fu1_lawyer_pay_opens_the_money_clip) {
    rev3::BookRig r("fu1law");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    fu1_clip_cycle(r, r.screen->lawyer, 2, book::kLawPayId, ui::BookLeft::Lawyer);
}

// The accountant card's 'j' (0x5E84B0): 0x418290 / 0x4172C0 -> 0x680250, 0x5E8BA0.
GOC_TEST(fu1_accountant_pay_opens_the_money_clip) {
    rev3::BookRig r("fu1acc");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    fu1_clip_cycle(r, r.screen->accountant, 1, book::kAcctPayId, ui::BookLeft::Accountant);
}
