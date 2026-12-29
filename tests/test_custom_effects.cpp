// Every setting of a custom game, measured in the running game at its lowest, the original's and its
// highest value: what stands in the city, what happens to a crime, how long an order takes, who wins.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/move/river_course.h"
#include "core/orders/group_time.h"
#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/combat/bout.h"
#include "core/economy/economy.h"
#include "core/fire/fire_system.h"
#include "core/rng/rng.h"
#include "core/rules/custom_rules.h"
#include "core/rules/rule_tables.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "custom_rig.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "game/command_log.h"
#include "game/ui/custom_setup.h"

using goc::core::Cell;
using goc::core::CustomRules;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::core::World;
using goctest::CustomRig;
using goctest::rules_with;

namespace {

constexpr std::uint32_t kSeed = 20260712;

// --- what stands in the city --------------------------------------------------------------------
int people(const World& w, int tag_from, int tag_to, int gang = -2) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        n += e.kind == EntityKind::Person && e.alive && e.raw_tag >= tag_from && e.raw_tag <= tag_to &&
             (gang == -2 || e.gang == gang);
    return n;
}
int citizens(const World& w) { return people(w, 16, 16); }
int businesses(const World& w) {   // shops and factories in the city
    int n = 0;
    for (const Cell& c : w.grid()->cells())
        n += c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.is_business();
    return n;
}
bool has_river(const World& w) {
    const auto rc = goc::core::RiverCourse::from_grid(*w.grid());
    return !rc.row.empty() && rc.row[0] < static_cast<int>(w.grid()->height());
}
int rail_cells(const World& w) {   // the viaduct pieces over streets and lots
    int n = 0;
    for (const Cell& c : w.grid()->cells()) n += c.ground_overlay != 0xFF;
    return n;
}

bool start(CustomRig& rig, const CustomRules& r, std::uint32_t seed = kSeed) { return rig.city(seed, &r); }

}  // namespace

GOC_TEST(cg16_effect_city_shape) {
    CustomRig rig("fx_city");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { int w, h, river, rail, citizens, shops; };
    const auto measure = [&](const char* what, const CustomRules& r) {
        EXPECT(start(rig, r));
        const World& w = rig.world;
        const Seen s{static_cast<int>(w.grid()->width()), static_cast<int>(w.grid()->height()), has_river(w),
                     rail_cells(w), citizens(w), businesses(w)};
        std::printf("  %-11s %dx%d river %d, %d rail cells, %d citizens, %d businesses\n", what, s.w, s.h,
                    s.river, s.rail, s.citizens, s.shops);
        return s;
    };
    const Seen mid = measure("stock", {});
    const Seen low = measure("least", rules_with({{Rule::River, 2}, {Rule::Railway, 2}, {Rule::People, 500}}));
    const Seen high = measure("most", rules_with({{Rule::MapWidth, 51}, {Rule::MapHeight, 51}, {Rule::River, 1},
                                                  {Rule::Railway, 1}, {Rule::People, 4000}}));
    const Seen homes = measure("districts25", rules_with({{Rule::BusinessBlocks, 25}}));
    const Seen trade = measure("districts200", rules_with({{Rule::BusinessBlocks, 200}}));
    EXPECT_EQ(mid.w, 40);
    EXPECT_EQ(mid.h, 32);
    EXPECT_EQ(high.w, 51);
    EXPECT_EQ(high.h, 51);
    EXPECT(!low.river && low.rail == 0);
    EXPECT(high.river && high.rail > 0);
    EXPECT_EQ(low.citizens, 500);
    EXPECT_EQ(mid.citizens, 2000);
    EXPECT_EQ(high.citizens, goc::core::grown_with_city(4000, 51 * 51));   // a larger city gets more
    EXPECT(homes.shops < mid.shops * 2 / 3);
    EXPECT(trade.shops > mid.shops * 5 / 4);
}

// --- what each gang starts with -------------------------------------------------------------------
namespace {
struct Start { int men, cars, territory; long long cash; int dynamite; int stance; };
std::vector<Start> starts_of(const World& w) {
    std::vector<Start> out;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (!w.gangs()[g].active) continue;
        Start s{people(w, 28, 31, static_cast<int>(g)), 0, 0, w.gangs()[g].cash, w.armory(g)[5],
                w.gangs()[g].stance[0]};
        for (const Entity& e : w.entities().all())
            s.cars += e.kind == EntityKind::Vehicle && e.alive && e.gang == static_cast<int>(g);
        // Businesses that pay the gang, its own office front among them.
        for (const Cell& c : w.grid()->cells())
            s.territory += c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.is_business() &&
                           c.racket_gang == static_cast<int>(g);
        out.push_back(s);
    }
    return out;
}
void print_starts(const char* what, const std::vector<Start>& v) {
    std::printf("  %-6s %d gangs:", what, static_cast<int>(v.size()));
    for (const Start& s : v)
        std::printf(" [%d men %d cars %d businesses $%lld %d dynamite stance %d]", s.men, s.cars, s.territory,
                    s.cash, s.dynamite, s.stance);
    std::printf("\n");
}
}  // namespace

// The Businesses page: with None a kind is not in the city, and with 400% there are more of it, also when a third of
// all kinds want more at once.
GOC_TEST(cg16_effect_every_kind_of_business) {
    const std::string data = (std::filesystem::path(GOC_GAME_ROOT) / "Data").string();
    const auto tables = goc::data::EconomyTables::load_from_dir(data);
    if (!tables) { std::puts("  (skipped: no install)"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools(data, ver, hor);
    const auto& kinds = tables->economics.rows();
    std::vector<std::size_t> offered;
    for (std::size_t k = 0; k < kinds.size(); ++k)
        if (kinds[k].group <= 1 && !goc::core::city_plan_sets_number(static_cast<int>(k))) offered.push_back(k);
    // A usual city has about as many customers for a kind as it has businesses of it, and their number is what a
    // business earns by. The amounts are about how many there are: nobody may earn several times more for them.
    double best_market = 0;
    const auto count = [&](const CustomRules& r) {
        std::vector<int> n(kinds.size());
        best_market = 0;
        for (const std::uint32_t seed : {7u, 1234u, kSeed}) {
            goc::core::CityGenParams p;
            p.seed = seed;
            p.rules = &r;
            const auto city = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
            EXPECT(city.has_value());
            if (!city) continue;
            for (const Cell& c : city->grid.cells())
                if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.is_business() && c.biz_kind < n.size()) ++n[c.biz_kind];
            for (const auto& rec : city->econ.records)
                if (rec.group <= 1 && rec.number_present > 0)
                    best_market = std::max(best_market, rec.city_capacity * 1.0 / rec.number_present);
        }
        return n;
    };
    const std::vector<int> usual = count(CustomRules{});
    const double usual_market = best_market;
    const auto same_market = [&](const char* what) {
        std::printf("  %-22s the best market has %.2f customers for a business\n", what, best_market);
        EXPECT(best_market < usual_market * 1.25);
    };
    same_market("usual");
    int still_there = 0, not_more = 0;
    for (std::size_t third = 0; third < 3; ++third) {
        CustomRules none, many;
        for (std::size_t i = third; i < offered.size(); i += 3) {
            none.set_amount(kinds[offered[i]].name, 0);
            many.set_amount(kinds[offered[i]].name, goc::core::kAmountMax);
        }
        const std::vector<int> without = count(none);
        same_market("a third at None");
        const std::vector<int> with = count(many);
        same_market("a third at 400%");
        for (std::size_t i = third; i < offered.size(); i += 3) {
            const std::size_t k = offered[i];
            const bool gone = without[k] == 0, more = with[k] > usual[k];
            still_there += !gone;
            not_more += !more;
            if (!gone || !more)
                std::printf("  %-26s %3d in three cities, with None %d, with 400%% %d\n", kinds[k].name.c_str(), usual[k],
                            without[k], with[k]);
        }
    }
    std::printf("  %zu kinds of business on the page\n", offered.size());
    EXPECT_EQ(still_there, 0);
    EXPECT_EQ(not_more, 0);

    // One kind alone gets close to its amount, and the others stay as many as they were.
    const auto named = [&](const char* name) {
        for (const std::size_t k : offered)
            if (kinds[k].name == name) return k;
        EXPECT(!"a kind of that name");
        return std::size_t{0};
    };
    for (const char* name : {"Pool hall", "Bakery", "Hotel (Large)", "Engineers"}) {
        const std::size_t k = named(name);
        CustomRules one;
        one.set_amount(kinds[k].name, 300);
        const std::vector<int> with = count(one);
        same_market(name);
        int others = 0, others_usual = 0;
        for (const std::size_t o : offered)
            if (o != k) { others += with[o]; others_usual += usual[o]; }
        std::printf("  %-14s alone at 300%%: %d for %d, the others %d for %d\n", name, with[k], usual[k], others, others_usual);
        EXPECT(with[k] >= usual[k] * 2);
        EXPECT(others * 10 >= others_usual * 9);
    }
    // When every kind wants more than there is room for, the common ones stay the common ones.
    CustomRules all;
    for (const std::size_t k : offered) all.set_amount(kinds[k].name, goc::core::kAmountMax);
    const std::vector<int> crowded = count(all);
    same_market("all at 400%");
    int common = 0, common_usual = 0, rare = 0, rare_usual = 0;
    for (const std::size_t k : offered) {
        if (kinds[k].group != 0) continue;
        if (usual[k] >= 90) { common += crowded[k]; common_usual += usual[k]; }
        else if (usual[k] > 0 && usual[k] <= 60) { rare += crowded[k]; rare_usual += usual[k]; }
    }
    std::printf("  all at 400%%: the common ones %d for %d, the rare ones %d for %d\n", common, common_usual, rare, rare_usual);
    EXPECT(common > 0 && rare > 0);
    EXPECT(common * 1.0 / common_usual < 1.6 * rare / rare_usual);
    EXPECT(common * 1.6 / common_usual > 1.0 * rare / rare_usual);
    // The others have the number of the city plan, whatever the amounts say: they are not on the page.
    CustomRules planned;
    for (std::size_t k = 0; k < kinds.size(); ++k)
        if (goc::core::city_plan_sets_number(static_cast<int>(k))) planned.set_amount(kinds[k].name, 0);
    EXPECT_EQ(planned.amounts().size(), 6u);
}

GOC_TEST(cg16_effect_gangs_at_the_start) {
    CustomRig rig("fx_gangs");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto measure = [&](const char* what, const CustomRules& r) {
        EXPECT(start(rig, r));
        const auto v = starts_of(rig.world);
        print_starts(what, v);
        return v;
    };
    const auto small = rules_with({{Rule::People, 500}, {Rule::Gangs, 2}, {Rule::Money, 1000}, {Rule::Hoods, 3},
                                   {Rule::Businesses, 1}, {Rule::Cars, 0}, {Rule::RivalMoney, 1000},
                                   {Rule::RivalHoods, 3}, {Rule::RivalBusinesses, 1}, {Rule::RivalCars, 0},
                                   {Rule::Dynamite, 0}});
    const auto big = rules_with({{Rule::People, 500}, {Rule::Money, 100000}, {Rule::Hoods, 50},
                                 {Rule::Businesses, 50}, {Rule::Cars, 10}, {Rule::RivalMoney, 100000},
                                 {Rule::RivalHoods, 50}, {Rule::RivalBusinesses, 50}, {Rule::RivalCars, 10},
                                 {Rule::Dynamite, 50}});
    const auto low = measure("low", small);
    const auto mid = measure("stock", rules_with({{Rule::People, 500}}));
    const auto high = measure("high", big);
    EXPECT_EQ(low.size(), std::size_t{2});
    EXPECT_EQ(mid.size(), std::size_t{4});
    EXPECT_EQ(high.size(), std::size_t{4});
    for (std::size_t g = 0; g < low.size(); ++g) {
        EXPECT_EQ(low[g].cash, 1000);
        EXPECT_EQ(low[g].dynamite, 0);
        EXPECT_EQ(low[g].cars, 0);
        EXPECT_EQ(low[g].territory, 1);
    }
    for (std::size_t g = 0; g < high.size(); ++g) {
        EXPECT_EQ(high[g].cash, 100000);
        EXPECT_EQ(high[g].dynamite, 50);
        EXPECT_EQ(high[g].cars, 10);
        EXPECT_EQ(high[g].territory, 50);
        EXPECT(high[g].men - mid[g].men >= 40);
    }
    for (std::size_t g = 0; g < low.size(); ++g) EXPECT(mid[g].men > low[g].men);
}

GOC_TEST(cg16_effect_opponents_attitude) {
    CustomRig rig("fx_attitude");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    int sum[4] = {};
    for (int v = 0; v < 4; ++v)
        for (const std::uint32_t seed : {kSeed, kSeed + 1}) {
            EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Attitude, v}}), seed));
            std::printf("  attitude %d seed %u: stance toward you", v, seed);
            for (int g = 1; g < 4; ++g) {
                const auto& def = rig.world.gangs()[static_cast<std::size_t>(g)];
                sum[v] += def.stance[0];
                std::printf(" %d(drift %d)", def.stance[0], def.profile[4]);
            }
            rig.weeks(3, 400);
            std::printf("; after 3 weeks");
            for (int g = 1; g < 4; ++g)
                std::printf(" %d(%d)", rig.world.gangs()[static_cast<std::size_t>(g)].stance[0],
                            rig.world.gangs()[static_cast<std::size_t>(g)].hostility[0]);
            std::printf("\n");
        }
    EXPECT(sum[0] < sum[1]);
    EXPECT(sum[1] < sum[2]);
}

GOC_TEST(cg16_effect_police_and_fbi) {
    CustomRig rig("fx_police");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { int police, patrols, agents; };
    const auto measure = [&](const char* what, int police, int patrols, int fbi) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Police, police}, {Rule::Patrols, patrols},
                                      {Rule::Fbi, fbi}})));
        rig.weeks(2, 400);   // into the second week
        const Seen s{people(rig.world, 17, 18), rig.world.debug_last_patrol_budget(),
                     static_cast<int>(rig.world.justice().fbi().pool.size())};
        std::printf("  %-5s week 2: %d policemen on the streets, %d beats, %d F.B.I. agents\n", what, s.police,
                    s.patrols, s.agents);
        return s;
    };
    const Seen low = measure("low", 0, 25, 0);
    const Seen mid = measure("stock", 400, 100, 100);
    const Seen high = measure("high", 800, 400, 200);
    EXPECT(low.police < 25);
    EXPECT(mid.police > 300 && mid.police <= 420);
    EXPECT(high.police > 700);
    EXPECT(low.patrols < mid.patrols);
    EXPECT(high.patrols >= mid.patrols * 3);
    EXPECT_EQ(low.agents, 0);
    EXPECT(mid.agents >= 90);
    EXPECT(high.agents >= mid.agents + 90);
}

GOC_TEST(cg16_effect_bribes) {
    CustomRig rig("fx_bribes");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    using T = World::BribeTarget;
    const char* names[] = {"mayor", "chief", "judge", "D.A.", "F.B.I.", "constable"};
    struct Seen { int q[6]; double hostility, agents; };
    const auto measure = [&](const char* what, Rule rule, int v) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {rule, v}})));
        rig.weeks(1, 400);
        Seen s{};
        std::printf("  %-18s", what);
        for (int t = 0; t < 6; ++t) {
            const auto target = static_cast<T>(t);
            std::uint32_t official = 0;
            const int tag = target == T::Judge ? 21 : target == T::DA ? 22 : target == T::Constable ? 17 : 0;
            for (std::size_t i = 0; tag && i < rig.world.entities().all().size() && !official; ++i)
                if (rig.world.entities().all()[i].raw_tag == tag) official = static_cast<std::uint32_t>(i) + 1;
            s.q[t] = rig.world.bribe_official_quote(0, target, official);
            std::printf(" %s $%d", names[t], s.q[t]);
        }
        int n = 0;
        for (const Entity& e : rig.world.entities().all())
            if (e.kind == EntityKind::Person && e.alive && (e.raw_tag == 17 || e.raw_tag == 18)) {
                s.hostility += e.attitude_hostility[0];
                ++n;
            }
        if (n) s.hostility /= n;
        const auto& pool = rig.world.justice().fbi().pool;
        for (const auto& a : pool) s.agents += a.hostility[0];
        if (!pool.empty()) s.agents /= static_cast<double>(pool.size());
        std::printf("; police hostility %.0f, agents %.0f\n", s.hostility, s.agents);
        return s;
    };
    const Seen mid = measure("stock", Rule::BribePrices, 100);
    const Seen cheap = measure("bribe prices 10%", Rule::BribePrices, 10);
    const Seen dear = measure("bribe prices 500%", Rule::BribePrices, 500);
    const Seen friendly = measure("police -200", Rule::PoliceHostility, -200);
    const Seen hostile = measure("police +200", Rule::PoliceHostility, 200);
    for (int t = 0; t < 6; ++t) {
        EXPECT(mid.q[t] > 0);
        EXPECT(cheap.q[t] * 5 < mid.q[t]);
        EXPECT(dear.q[t] > mid.q[t] * 4);
    }
    EXPECT(friendly.hostility + 40 < mid.hostility);
    EXPECT(hostile.hostility > mid.hostility + 40);
    EXPECT(friendly.agents + 40 < mid.agents);
    EXPECT(hostile.agents > mid.agents + 40);
    EXPECT(friendly.q[5] < mid.q[5]);
    EXPECT(hostile.q[5] > mid.q[5]);
}

// Every week the policemen come to think a little more as their chief does, and he knows nothing of the setting.
GOC_TEST(cg16_effect_hostility_of_the_law_lasts) {
    CustomRig rig("fx_lasts");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto after_weeks = [&](const std::string& city, int value) {
        const CustomRules r = rules_with({{Rule::People, 500}, {Rule::PoliceHostility, value}});
        const auto game = std::make_shared<const goc::core::CustomGame>(goc::core::CustomGame{r, {}});
        EXPECT(rig.session->start_pick(city, 1, 1, "", game).started);
        const auto mean = [&] {
            double sum = 0;
            int n = 0;
            for (const Entity& e : rig.world.entities().all())
                if (e.kind == EntityKind::Person && e.alive && (e.raw_tag == 17 || e.raw_tag == 18)) {
                    sum += e.attitude_hostility[0];
                    ++n;
                }
            return n ? sum / n : 0;
        };
        const double first = mean();
        rig.weeks(8, 100);
        const double later = mean();
        std::printf("  %-12s hostility %+4d: the policemen's is %.0f on the first day, %.0f after eight weeks\n",
                    city.c_str(), value, first, later);
        return later;
    };
    for (const std::string& city : {"new:" + std::to_string(kSeed), std::string("Scene1")}) {
        const double usual = after_weeks(city, 0);
        EXPECT(after_weeks(city, -200) < std::min(60.0, usual));
        EXPECT(after_weeks(city, 200) > std::max(230.0, usual));
    }
}

// --- what happens to a crime ----------------------------------------------------------------------------
namespace {
// Your own men (not the boss), as entity indices.
std::vector<std::size_t> your_men(const World& w) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() && all[i].gang == 0 &&
            all[i].raw_tag == 29)
            out.push_back(i);
    return out;
}
std::uint32_t file(World& w, int kind, std::size_t perp, goc::core::IRng& rng) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    const Entity& e = w.entities().all()[perp];
    return w.justice().file_crime(kind, ents, perp, 0, e.fine_col, e.fine_row, w.grid(), rng);
}
goc::core::CrimeEvent* crime_of(World& w, std::uint32_t serial) {
    for (auto& c : w.justice().crimes_mutable())
        if (c.serial == serial) return &c;
    return nullptr;
}
// Your man `man` is caught for the crime and it goes to court: the game's own jury, judge and prosecutor.
struct Trial {
    goc::core::CourtCase court{};
    goc::core::CrimeEvent crime{};
    bool ok = false;
    // Guilty verdicts out of 200, with the case worth `value` (the case's own when not given).
    int guilty(World& w, int value) {
        auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
        int n = 0;
        goc::core::DefaultRng dice(11);
        for (int i = 0; i < 200; ++i) {
            goc::core::CrimeEvent c = crime;
            c.suspicion = value;
            n += w.justice().verdict_roll(court, c, ents, &gangs, dice) == 2;
        }
        return n;
    }
};
Trial try_in_court(World& w, std::size_t man, std::uint32_t serial, goc::core::IRng& rng) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    auto& e = ents.all_mutable()[man];
    e.wanted = e.custody = e.arrested = true;
    e.loyalty = 250;   // he does not talk
    w.justice().mark_suspect_captured(static_cast<std::uint32_t>(man) + 1);
    w.justice().weekly_tick(ents, &gangs, rng);
    Trial t;
    const auto* filed = crime_of(w, serial);
    if (!filed || filed->jurors.empty() || w.justice().court_cases().empty()) return t;
    t.court = w.justice().court_cases()[0];
    t.crime = *filed;
    t.ok = true;
    return t;
}
}  // namespace

GOC_TEST(cg16_effect_suspicion) {
    CustomRig rig("fx_suspicion");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { double value; int heat, wanted, men, guilty, case_value; };
    int even = 10000;   // the case value at which the stock game's court is undecided for an assault
    const auto measure = [&](int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 30}, {Rule::Suspicion, percent}})));
        World& w = rig.world;
        w.justice().set_grid(w.grid());
        goc::core::DefaultRng rng(7);
        const auto men = your_men(w);
        std::vector<std::uint32_t> filed;
        Seen s{};
        for (const std::size_t man : men) {   // murder and assault, turn about
            const std::uint32_t serial = file(w, filed.size() % 2 ? 0x18 : 0x1A, man, rng);
            if (serial) filed.push_back(serial);
        }
        s.men = static_cast<int>(filed.size());
        for (const std::uint32_t serial : filed)
            if (const auto* c = crime_of(w, serial)) s.value += c->suspicion;
        if (s.men) s.value /= s.men;
        for (const std::size_t man : men) s.heat += w.entities().all()[man].suspicion;
        w.debug_run_justice_weekly();
        for (const std::size_t man : men) s.wanted += w.entities().all()[man].wanted;
        // One of the assaults goes to court.
        EXPECT(filed.size() > 1);
        if (filed.size() > 1) {
            Trial t = try_in_court(w, men[1], filed[1], rng);
            EXPECT(t.ok);
            if (t.ok) {
                if (even == 10000 && percent == 25)
                    for (even = -600; even < 600 && t.guilty(w, even) < 100; ++even) {}
                s.case_value = t.crime.suspicion;
                s.guilty = t.guilty(w, even - 40 + t.crime.suspicion);   // the same scale for all three
            }
        }
        std::printf("  suspicion %3d%%: %d crimes, mean case value %.0f, heat on your men %d, %d wanted by the police; "
                    "an assault (value %d) found guilty %d of 200\n",
                    percent, s.men, s.value, s.heat, s.wanted, s.case_value, s.guilty);
        return s;
    };
    const Seen low = measure(25);
    const Seen mid = measure(100);
    const Seen high = measure(400);
    EXPECT(low.men > 20);
    EXPECT(low.value * 2 < mid.value);
    EXPECT(high.value > mid.value * 2);
    EXPECT(low.heat < mid.heat);
    EXPECT(high.heat > mid.heat);
    EXPECT(high.wanted >= mid.wanted + 5);
    EXPECT(low.guilty < mid.guilty);
    EXPECT(high.guilty > mid.guilty);
    EXPECT(mid.heat > 0);
    EXPECT_EQ(measure(50).heat, 0);   // as the page says
}

GOC_TEST(cg16_effect_evidence_weights) {
    CustomRig rig("fx_evidence");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    constexpr int kUnset = 10000;
    int value_used = kUnset;
    const auto measure = [&](Rule rule, int times) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {rule, times}})));
        World& w = rig.world;
        w.justice().set_grid(w.grid());
        goc::core::DefaultRng rng(7);
        const auto men = your_men(w);
        EXPECT(!men.empty());
        if (men.empty()) return -1;
        const std::uint32_t serial = file(w, 0x1A, men[0], rng);
        Trial t = try_in_court(w, men[0], serial, rng);
        EXPECT(t.ok);
        if (!t.ok) return -1;
        const auto share = [&](int value) { return t.guilty(w, value); };
        // The case value at which the original's court is undecided, found in the first game.
        if (value_used == kUnset)
            for (value_used = -600; value_used < 600 && share(value_used) < 100; ++value_used) {}
        return share(value_used);
    };
    const int mid = measure(Rule::CaseAgainst, 1);
    const int against = measure(Rule::CaseAgainst, 5);
    const int twice = measure(Rule::CaseAgainst, 2);
    const int for_you = measure(Rule::CaseFor, 5);
    const int for_twice = measure(Rule::CaseFor, 2);
    std::printf("  a case of value %d: guilty %d of 200; evidence x2 %d, x5 %d; your side x2 %d, x5 %d\n",
                value_used, mid, twice, against, for_twice, for_you);
    EXPECT(mid > 60 && mid < 140);
    EXPECT_EQ(against, 200);
    EXPECT(twice > mid);
    EXPECT_EQ(for_you, 0);
    EXPECT(for_twice < mid);
}

// --- the race for City Hall ----------------------------------------------------------------------------
namespace {
// Gives the player `n` blocks of turf, the way an extortion claims one.
void claim_blocks(World& w, int n) {
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (std::uint32_t by = 0; by < grid.height(); ++by)
        for (std::uint32_t bx = 0; bx < grid.width(); ++bx) {
            if (grid.claimed_blocks(0) >= n) return;
            if (auto* c = grid.block_claims_mutable(bx, by)) (*c)[0] = 1;
        }
}
}  // namespace

GOC_TEST(cg16_effect_election_rules) {
    CustomRig rig("fx_election");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // The turf it takes to stand.
    const auto needed = [&](int blocks) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::ElectionBlocks, blocks}, {Rule::Money, 100000}})));
        World& w = rig.world;
        w.debug_election_begin_race();
        int least = -1;
        for (int n = 5; n <= 600 && least < 0; n += 5) {
            claim_blocks(w, n);
            if (w.run_for_office_blocker(0) == nullptr) least = n;
        }
        std::printf("  blocks needed set to %3d: you may stand from %d claimed blocks\n", blocks, least);
        return least;
    };
    const int few = needed(10);
    const int usual = needed(100);
    const int many = needed(500);
    EXPECT_EQ(few, 10);
    EXPECT_EQ(usual, 100);
    EXPECT_EQ(many, 500);
    // What a week of campaigning costs with 120 blocks.
    long long cost[5] = {};
    for (int v = 0; v < 5; ++v) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::ElectionCost, v}, {Rule::Money, 100000},
                                      {Rule::RivalMoney, 1000}})));
        World& w = rig.world;
        w.debug_election_begin_race();
        claim_blocks(w, 120);
        EXPECT(w.politics_run_for_office(0));
        rig.weeks(1, 400);
        cost[v] = w.last_week().gang_ledgers[0].protection_paid;
        std::printf("  campaign cost choice %d: $%lld for the week\n", v, cost[v]);
    }
    EXPECT(cost[2] > 0);
    EXPECT(cost[0] * 3 < cost[2] && cost[1] < cost[2] && cost[3] > cost[2] && cost[4] > cost[2] * 3);
}

// --- what shopkeepers and passers-by do -------------------------------------------------------------------
namespace {
// Businesses nobody pays anybody for, across town: the near ones fear you already and pay whoever asks.
std::vector<const Cell*> free_shops(const World& w) {
    const int hc = w.gangs()[0].hq_col, hr = w.gangs()[0].hq_row;
    std::vector<const Cell*> out;
    for (const Cell& c : w.grid()->cells())
        if (c.is_business() && c.biz_kind != 0x80 && !c.premises && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.racket_gang < 0 && c.runner_gang < 0)
            out.push_back(&c);
    std::erase_if(out, [&](const Cell* c) { return std::abs(c->fine_col - hc) + std::abs(c->fine_row - hr) < 90; });
    return out;
}
// Each man is put at the door of a shop of his own and told to extort it. Returns the shops that pay after.
struct Visits { int sent = 0, paying = 0, ticks = 0; };
Visits extort_round(World& w, int limit) {
    Visits v;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const auto men = your_men(w);
    std::vector<const Cell*> taken;
    std::vector<std::size_t> sent;
    std::size_t next = 0;
    for (const Cell* shop : free_shops(w)) {
        if (next >= men.size()) break;
        bool placed = false;
        for (int d = 0; d < 9 && !placed; ++d) {
            const int c = shop->fine_col + d % 3 - 1, r = shop->fine_row + d / 3 - 1;
            if (!w.movement().walkable(c, r)) continue;
            all[men[next]].fine_col = static_cast<std::uint16_t>(c);
            all[men[next]].fine_row = static_cast<std::uint16_t>(r);
            placed = true;
        }
        if (!placed) continue;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::ExtortBusiness;
        o.area.resize(static_cast<std::uint16_t>(w.grid()->width() * 5),
                      static_cast<std::uint16_t>(w.grid()->height() * 5));
        o.area.set(shop->fine_col, shop->fine_row);
        o.dest_col = shop->fine_col;
        o.dest_row = shop->fine_row;
        w.orders().clear(men[next]);
        w.orders().assign(men[next], o);
        taken.push_back(shop);
        sent.push_back(men[next]);
        ++next;
    }
    v.sent = static_cast<int>(sent.size());
    const auto busy = [&] {
        for (const std::size_t i : sent)
            if (const auto* q = w.orders().queue(i); q && q->has_current()) return true;
        return false;
    };
    for (v.ticks = 0; v.ticks < limit && busy(); v.ticks += 50) w.debug_run_ticks(50);
    for (const Cell* shop : taken) v.paying += shop->racket_gang == 0;
    return v;
}
}  // namespace

GOC_TEST(cg16_effect_shopkeepers) {
    CustomRig rig("fx_owners");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { double fear, hostility; Visits v; };
    const auto measure = [&](const char* what, Rule rule, int value) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 30}, {rule, value}})));
        World& w = rig.world;
        Seen s{0, 0, {}};
        int n = 0;
        for (const Cell& c : w.grid()->cells())
            if (c.is_business() && c.biz_kind != 0x80 && !c.premises && c.master_col == 0xFFFF && c.occupied) {
                s.fear += c.occ_fear[0];
                s.hostility += c.occ_hostility[0];
                ++n;
            }
        if (n) { s.fear /= n; s.hostility /= n; }
        s.v = extort_round(w, 6000);
        std::printf("  %-20s shopkeepers: fear %.0f, hostility %.0f; %d of %d men came away with a paying shop\n", what,
                    s.fear, s.hostility, s.v.paying, s.v.sent);
        return s;
    };
    const Seen mid = measure("stock", Rule::OwnerFear, 0);
    const Seen bold = measure("fear -80", Rule::OwnerFear, -80);
    const Seen scared = measure("fear +200", Rule::OwnerFear, 200);
    const Seen warm = measure("hostility -140", Rule::OwnerHostility, -140);
    const Seen cold = measure("hostility +200", Rule::OwnerHostility, 200);
    EXPECT(mid.v.sent >= 25);
    EXPECT(bold.fear + 40 < mid.fear);
    EXPECT(scared.fear > mid.fear + 40);
    EXPECT(bold.v.paying < mid.v.paying);
    EXPECT(scared.v.paying > mid.v.paying);
    EXPECT(warm.hostility + 40 < mid.hostility);
    EXPECT(cold.hostility > mid.hostility + 40);
    EXPECT(warm.v.paying > mid.v.paying);
    EXPECT(cold.v.paying < mid.v.paying);
    EXPECT(std::abs(warm.fear - mid.fear) < 15);   // only their hostility was to change
    EXPECT(std::abs(cold.fear - mid.fear) < 15);
    // The juries are drawn from the shopkeepers.
    int even = 10000;
    const auto jury = [&](int hostility) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::OwnerHostility, hostility}})));
        World& w = rig.world;
        w.justice().set_grid(w.grid());
        goc::core::DefaultRng rng(7);
        const auto men = your_men(w);
        if (men.empty()) return -1;
        Trial t = try_in_court(w, men[0], file(w, 0x1A, men[0], rng), rng);
        EXPECT(t.ok);
        if (!t.ok) return -1;
        if (even == 10000)
            for (even = -600; even < 600 && t.guilty(w, even) < 100; ++even) {}
        const int n = t.guilty(w, even);
        std::printf("  shopkeepers' hostility %+d: the same case is found guilty %d of 200\n", hostility, n);
        return n;
    };
    const int stock_jury = jury(0), warm_jury = jury(-140), cold_jury = jury(200);
    EXPECT(stock_jury > 60 && stock_jury < 140);
    EXPECT(warm_jury < stock_jury);
    EXPECT(cold_jury > stock_jury);
}

GOC_TEST(cg16_effect_passers_by) {
    CustomRig rig("fx_citizens");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { double fear, hostility; int witnesses, crimes; };
    const auto measure = [&](const char* what, Rule rule, int value) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 30}, {rule, value}})));
        World& w = rig.world;
        w.justice().set_grid(w.grid());
        w.debug_run_ticks(1);
        auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
        Seen s{};
        std::vector<std::size_t> people_in_town;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() && all[i].raw_tag == 16) {
                people_in_town.push_back(i);
                s.fear += all[i].attitude_fear[0];
                s.hostility += all[i].attitude_hostility[0];
            }
        s.fear /= static_cast<double>(people_in_town.size());
        s.hostility /= static_cast<double>(people_in_town.size());
        // A scene per man: he is in the street, and the next six citizens of the city stand by him.
        std::vector<const Cell*> streets;
        for (const Cell& c : w.grid()->cells())
            if (c.type == 0 && w.movement().walkable(c.fine_col, c.fine_row) && c.fine_col % 9 == 0 && c.fine_row % 9 == 0)
                streets.push_back(&c);
        const auto men = your_men(w);
        goc::core::DefaultRng rng(7);
        std::size_t next = 0;
        for (std::size_t m = 0; m < men.size() && m < streets.size() && next + 6 <= people_in_town.size(); ++m) {
            const auto put = [&](Entity& e) {
                e.fine_col = streets[m]->fine_col;
                e.fine_row = streets[m]->fine_row;
                e.sub_x = e.sub_y = 48;
            };
            put(all[men[m]]);
            for (int k = 0; k < 6; ++k) put(all[people_in_town[next++]]);
            if (const auto* c = crime_of(w, file(w, 0x18, men[m], rng))) {
                ++s.crimes;
                s.witnesses += static_cast<int>(c->witnesses.size());
            }
        }
        std::printf("  %-20s citizens: fear %.0f, hostility %.0f; %d witnesses to %d assaults with 6 passers-by\n",
                    what, s.fear, s.hostility, s.witnesses, s.crimes);
        return s;
    };
    const Seen mid = measure("stock", Rule::CitizenFear, 0);
    const Seen bold = measure("fear -80", Rule::CitizenFear, -80);
    const Seen scared = measure("fear +200", Rule::CitizenFear, 200);
    const Seen warm = measure("hostility -140", Rule::CitizenHostility, -140);
    const Seen cold = measure("hostility +200", Rule::CitizenHostility, 200);
    EXPECT(mid.crimes >= 25);
    EXPECT(bold.fear + 40 < mid.fear);
    EXPECT(scared.fear > mid.fear + 40);
    EXPECT(warm.hostility + 40 < mid.hostility);
    EXPECT(cold.hostility > mid.hostility + 40);
    EXPECT(bold.witnesses > mid.witnesses + 15);
    EXPECT_EQ(scared.witnesses, 0);
    EXPECT_EQ(warm.witnesses, 0);
    EXPECT(cold.witnesses > mid.witnesses + 15);
    EXPECT(std::abs(warm.fear - mid.fear) < 15);
    EXPECT(std::abs(cold.fear - mid.fear) < 15);
}

// --- who joins --------------------------------------------------------------------------------------------
namespace {
// Each of your men is sent to a building with free men in it. Returns how many are up for hire after.
int recruit_round(World& w, int limit) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::vector<const Cell*> spots;
    for (const Entity& p : all) {
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.gang >= 0 ||
            (p.raw_tag != 26 && p.raw_tag != 27 && p.raw_tag != 29))
            continue;
        const Cell* c = w.grid()->at(p.fine_col, p.fine_row);
        if (!c || c->type < 1 || c->type > 10) continue;
        if (c->master_col != 0xFFFF) c = w.grid()->at(c->master_col, c->master_row);
        if (std::find(spots.begin(), spots.end(), c) == spots.end()) spots.push_back(c);
    }
    const auto men = your_men(w);
    std::vector<std::size_t> sent;
    std::size_t next = 0;
    for (const Cell* spot : spots) {
        if (next >= men.size()) break;
        bool placed = false;
        for (int d = 0; d < 25 && !placed; ++d) {
            const int c = spot->fine_col + d % 5 - 2, r = spot->fine_row + d / 5 - 2;
            if (!w.movement().walkable(c, r)) continue;
            all[men[next]].fine_col = static_cast<std::uint16_t>(c);
            all[men[next]].fine_row = static_cast<std::uint16_t>(r);
            placed = true;
        }
        if (!placed) continue;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::Recruit;
        o.area.resize(static_cast<std::uint16_t>(w.grid()->width() * 5),
                      static_cast<std::uint16_t>(w.grid()->height() * 5));
        o.area.set(spot->fine_col, spot->fine_row);
        o.dest_col = spot->fine_col;
        o.dest_row = spot->fine_row;
        w.orders().clear(men[next]);
        w.orders().assign(men[next], o);
        sent.push_back(men[next]);
        ++next;
    }
    for (int t = 0; t < limit; t += 50) w.debug_run_ticks(50);
    std::printf("    %d men sent to %d buildings\n", static_cast<int>(sent.size()), static_cast<int>(spots.size()));
    return static_cast<int>(w.recruit_list(0).size());
}
}  // namespace

GOC_TEST(cg16_effect_recruiting) {
    CustomRig rig("fx_recruit");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto measure = [&](const char* what, Rule rule, int value) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 30}, {rule, value}})));
        const int n = recruit_round(rig.world, 4000);
        std::printf("  %-20s %d men up for hire\n", what, n);
        return n;
    };
    const int mid = measure("stock", Rule::RecruitEase, 0);
    const int hard = measure("willingness -30", Rule::RecruitEase, -30);
    const int easy = measure("willingness +120", Rule::RecruitEase, 120);
    EXPECT(mid > 0);
    EXPECT(hard < mid);
    EXPECT(easy > mid);
}

// --- how loyal men are ------------------------------------------------------------------------------------
GOC_TEST(cg16_effect_loyalty) {
    CustomRig rig("fx_loyalty");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto measure = [&](int offset) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 30}, {Rule::Loyalty, offset}})));
        double sum = 0;
        const auto men = your_men(rig.world);
        for (const std::size_t i : men) sum += rig.world.entities().all()[i].loyalty;
        const double mean = men.empty() ? 0 : sum / static_cast<double>(men.size());
        // The men every gang begins with, the two lieutenants and the man behind its front among them.
        int least = 255, most = 0;
        for (const Entity& e : rig.world.entities().all())
            if (e.kind == EntityKind::Person && e.alive && e.gang >= 0 && (e.raw_tag == 28 || e.raw_tag == 29)) {
                least = std::min<int>(least, e.loyalty);
                most = std::max<int>(most, e.loyalty);
            }
        std::printf("  loyalty %+4d: your hoods join with loyalty %.0f on average; %d to %d in all gangs\n", offset, mean,
                    least, most);
        if (offset < 0) EXPECT(most <= 255 + offset);
        if (offset > 0) EXPECT(least >= 64 + offset);
        return mean;
    };
    const double low = measure(-160), mid = measure(0), high = measure(160);
    EXPECT(low + 60 < mid);
    EXPECT(high > mid + 60);
    // A rival boss dies: how many of his hoods stay in a gang.
    const auto after_death = [&](int split) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Gangs, 2}, {Rule::RivalHoods, 30},
                                      {Rule::Hoods, 30}, {Rule::SplitLoyalty, split}})));
        World& w = rig.world;
        const int before = people(w, 28, 31, 1);
        for (std::size_t i = 0; i < w.entities().all().size(); ++i) {
            const Entity& e = w.entities().all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == 1 && e.raw_tag == 31)
                w.debug_kill_person(static_cast<std::uint32_t>(i) + 1, 2);
        }
        w.debug_run_succession();
        const int stayed = people(w, 28, 31, 1) + people(w, 28, 31, 2) + people(w, 28, 31, 3);
        std::printf("  boss dies, loyalty to a new boss %3d: %d of his %d men are still in a gang\n", split,
                    stayed, before - 1);
        return stayed;
    };
    const int none = after_death(0), some = after_death(192), all_of_them = after_death(255);
    EXPECT(none < some);
    EXPECT(some < all_of_them);
    EXPECT_EQ(none, 0);
}

// --- money ----------------------------------------------------------------------------------------------
GOC_TEST(cg16_effect_prices) {
    CustomRig rig("fx_prices");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { int shop, racket, warehouse, charity, land, there_shop, there_warehouse, there_charity; };
    const auto measure = [&](Rule rule, int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {rule, percent}})));
        const World& w = rig.world;
        const goc::core::Economy& eco = *w.economy();
        const int lv = 100;
        const Seen s{eco.quote_setup(3, 0, lv, eco.quote_empty_land(lv)),
                     eco.quote_setup(2, 2, lv, eco.quote_empty_land(lv)),
                     eco.quote_setup(6, 0, lv, 0), eco.quote_setup(7, 0, lv, 0),
                     eco.quote_empty_land(lv),
                     eco.quote_order_money(3, 0, lv), eco.quote_order_money(6, 0, lv), eco.quote_order_money(7, 0, lv)};
        std::printf("  %-13s %3d%%: open a shop $%d, a press $%d, a warehouse $%d, a charity $%d; a lot $%d; buy a shop $%d, "
                    "a warehouse $%d, a charity $%d\n",
                    rule == Rule::SetupCosts ? "set-up costs" : "land price", percent, s.shop, s.racket, s.warehouse,
                    s.charity, s.land, s.there_shop, s.there_warehouse, s.there_charity);
        return s;
    };
    const Seen mid = measure(Rule::SetupCosts, 100);
    const Seen cheap = measure(Rule::SetupCosts, 25);
    const Seen dear = measure(Rule::SetupCosts, 400);
    const Seen lots = measure(Rule::LandPrice, 25);
    const Seen dear_lots = measure(Rule::LandPrice, 400);
    for (const auto field : {&Seen::shop, &Seen::racket, &Seen::warehouse, &Seen::charity}) {
        EXPECT(cheap.*field > 0 && cheap.*field * 2 < mid.*field);
        EXPECT(dear.*field > mid.*field * 2);
    }
    EXPECT_EQ(cheap.land, mid.land);
    // What stands already is sold at its full price, so it is not bought for less either.
    for (const auto field : {&Seen::there_shop, &Seen::there_warehouse, &Seen::there_charity}) {
        EXPECT(mid.*field > 0);
        EXPECT_EQ(cheap.*field, mid.*field);
        EXPECT_EQ(dear.*field, mid.*field);
    }
    EXPECT(lots.land > 0 && lots.land * 2 < mid.land);
    EXPECT(dear_lots.land > mid.land * 2);
}

GOC_TEST(cg16_effect_weekly_money) {
    CustomRig rig("fx_money");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Seen { long gross, running, demand; };
    const auto measure = [&](Rule rule, int percent) {
        // Scene1 has businesses that earn and cost from the first day.
        const CustomRules r = rules_with({{rule, percent}});
        const auto game = std::make_shared<const goc::core::CustomGame>(goc::core::CustomGame{r, {}});
        EXPECT(rig.session->start_pick("Scene1", 1, 1, "", game).started);
        rig.weeks(1, 400);
        const auto& wk = rig.world.last_week();
        Seen s{wk.gross_income, wk.running_costs, 0};
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Businesses, 30}, {rule, percent}})));
        for (const Cell& c : rig.world.grid()->cells())
            if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.racket_gang == 0) s.demand += c.biz_prot_demand;
        std::printf("  rule %-2d %3d%%: the city's businesses earn $%ld and cost $%ld a week; your 30 shopkeepers "
                    "owe $%ld\n",
                    static_cast<int>(rule), percent, s.gross, s.running, s.demand);
        return s;
    };
    const Seen mid = measure(Rule::Economy, 100);
    const Seen slump = measure(Rule::Economy, 20);
    const Seen boom = measure(Rule::Economy, 300);
    EXPECT(slump.gross * 2 < mid.gross);
    EXPECT(boom.gross > mid.gross * 2);
    const Seen poor = measure(Rule::LegalProfit, 25);
    const Seen rich = measure(Rule::LegalProfit, 400);
    EXPECT(poor.gross * 2 < mid.gross);
    EXPECT(rich.gross > mid.gross * 2);
    const Seen free_keep = measure(Rule::RunningCosts, 0);
    const Seen dear_keep = measure(Rule::RunningCosts, 400);
    EXPECT_EQ(free_keep.running, 0);
    EXPECT(dear_keep.running > mid.running * 3);
    const Seen mean = measure(Rule::Protection, 25);
    const Seen heavy = measure(Rule::Protection, 400);
    EXPECT(mean.demand > 0 && mean.demand * 2 < mid.demand);
    EXPECT(heavy.demand > mid.demand * 3);
}

namespace {
// Your men open rackets (one kind each) behind shops of yours, as a player does: the empty lot in the
// middle of the block, the shop as its front.
int open_rackets(World& w, int wanted) {
    constexpr int kRacket = 7;
    w.debug_set_gang_cash(0, 90000);
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    const auto men = your_men(w);
    int open = 0;
    std::size_t next = 0;
    for (auto& front : grid.cells_mutable()) {
        if (open >= wanted || next >= men.size()) break;
        if (front.type != 3 || front.premises || front.master_col != 0xFFFF || front.racket_gang >= 0 ||
            front.runner_gang >= 0 || front.biz_kind == 0x80)
            continue;
        auto* lot = grid.at_mutable(front.fine_col / 5u * 5u + 2u, front.fine_row / 5u * 5u + 2u);
        if (!lot || lot->type != 1 || lot->premises) continue;
        const auto& kind = w.econ_state()->illegal_records[kRacket];
        if (lot->land_value < kind.lv_min || lot->land_value > kind.lv_max) continue;
        auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
        bool placed = false;
        for (int d = 1; d < 121 && !placed; ++d) {
            const int c = lot->fine_col + d % 11 - 5, r = lot->fine_row + d / 11 - 5;
            if (!w.movement().walkable(c, r)) continue;
            all[men[next]].fine_col = static_cast<std::uint16_t>(c);
            all[men[next]].fine_row = static_cast<std::uint16_t>(r);
            placed = true;
        }
        if (!placed) continue;
        lot->runner_gang = 0;
        front.runner_gang = 0;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::SetUpBusiness;
        o.dest_col = lot->fine_col;
        o.dest_row = lot->fine_row;
        o.front_col = front.fine_col;
        o.front_row = front.fine_row;
        o.setup_mode = 2;
        o.bkind = kRacket;
        o.money = w.economy()->quote_setup(2, kRacket, lot->land_value, w.economy()->quote_empty_land(lot->land_value));
        w.orders().clear(men[next]);
        w.orders().assign(men[next], o);
        for (int t = 0; t < 3000 && w.orders().queue(men[next])->has_current(); ++t) {
            w.debug_run_ticks(1);
            const auto* now = w.orders().queue(men[next])->current();
            if (now && now->phase() == 2 && (now->flags & goc::core::kOrderDone) != 0) break;   // posted
        }
        w.debug_settle_week_buys();
        open += lot->premises.has_value();
        ++next;
    }
    return open;
}
}  // namespace

GOC_TEST(cg16_effect_rackets) {
    CustomRig rig("fx_rackets");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // What your own two rackets earn in a week, in a new city.
    const auto earned = [&](Rule rule, int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 12}, {rule, percent}})));
        const int open = open_rackets(rig.world, 2);
        // The week they are set up in brings nothing: it is paid (0x6EC580) before the works are counted (0x6ED000).
        rig.weeks(2, 400);
        const long income = rig.world.last_week().illegal_income;
        std::printf("  rule %-2d %3d%%: %d rackets open, they earn $%ld a week\n", static_cast<int>(rule), percent,
                    open, income);
        EXPECT_EQ(open, 2);
        return income;
    };
    const long usual = earned(Rule::IllegalProfit, 100);
    const long thin = earned(Rule::IllegalProfit, 25), fat = earned(Rule::IllegalProfit, 400);
    EXPECT(usual > 0);
    EXPECT(thin * 2 < usual);
    EXPECT(fat > usual * 2);
    EXPECT(earned(Rule::Economy, 20) < usual);
    EXPECT(earned(Rule::Economy, 300) > usual);
}

// --- how long an order takes ------------------------------------------------------------------------------
namespace {
// Men go to the doors of their targets and work there, all at once: a few for each kind of order. What is
// measured is the ticks an order took on average.
struct Timed { int sent = 0, done = 0; double ticks = 0; };
struct OrderTicks { Timed extort, collect, recruit, explore; unsigned week = 0; };
struct Sent { std::size_t man; goc::core::OrderKind kind; Timed* of; int at = 0; };
void send(World& w, goc::core::OrderKind kind, const std::vector<const Cell*>& targets, std::size_t& next, int count,
          Timed& of, std::vector<Sent>& sent) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const auto men = your_men(w);
    for (const Cell* target : targets) {
        if (of.sent >= count || next >= men.size()) break;
        bool placed = false;
        for (int d = 0; d < 25 && !placed; ++d) {
            const int c = target->fine_col + d % 5 - 2, r = target->fine_row + d / 5 - 2;
            if (!w.movement().walkable(c, r)) continue;
            all[men[next]].fine_col = static_cast<std::uint16_t>(c);
            all[men[next]].fine_row = static_cast<std::uint16_t>(r);
            placed = true;
        }
        if (!placed) continue;
        // Collecting and exploring take whole blocks, the others single buildings.
        const bool blocks = kind == goc::core::OrderKind::CollectProtection || kind == goc::core::OrderKind::Explore;
        const unsigned side = blocks ? 1 : 5;
        goc::core::Order o;
        o.kind = kind;
        o.area.resize(static_cast<std::uint16_t>(w.grid()->width() * side),
                      static_cast<std::uint16_t>(w.grid()->height() * side));
        o.area.set(blocks ? target->fine_col / 5 : target->fine_col, blocks ? target->fine_row / 5 : target->fine_row);
        o.dest_col = target->fine_col;
        o.dest_row = target->fine_row;
        w.orders().clear(men[next]);
        w.orders().assign(men[next], o);
        sent.push_back({men[next], kind, &of});
        ++of.sent;
        ++next;
    }
}
OrderTicks time_the_orders(CustomRig& rig, const char* what, CustomRules r) {
    r.set(Rule::People, 500);
    r.set(Rule::Hoods, 30);
    r.set(Rule::Businesses, 30);
    EXPECT(start(rig, r));
    World& w = rig.world;
    OrderTicks o;
    o.week = w.ticks_per_week();
    std::vector<const Cell*> mine;
    for (const Cell& c : w.grid()->cells())
        if (c.is_business() && c.biz_kind != 0x80 && c.master_col == 0xFFFF && c.racket_gang == 0 && !c.premises &&
            c.runner_gang != 0 && c.occupied && c.fine_col % 5 >= 1 && c.fine_col % 5 <= 3 && c.fine_row % 5 >= 1 &&
            c.fine_row % 5 <= 3)
            mine.push_back(&c);
    std::vector<const Cell*> spots;
    for (const Entity& p : w.entities().all()) {
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.gang >= 0 || (p.raw_tag != 26 && p.raw_tag != 27))
            continue;
        const Cell* c = w.grid()->at(p.fine_col, p.fine_row);
        if (!c || c->type < 1 || c->type > 10) continue;
        if (c->master_col != 0xFFFF) c = w.grid()->at(c->master_col, c->master_row);
        if (std::find(spots.begin(), spots.end(), c) == spots.end()) spots.push_back(c);
    }
    const auto free = free_shops(w);
    std::vector<const Cell*> others(free.rbegin(), free.rend());
    std::vector<Sent> sent;
    std::size_t next = 0;
    send(w, goc::core::OrderKind::ExtortBusiness, free, next, 4, o.extort, sent);
    send(w, goc::core::OrderKind::CollectProtection, mine, next, 4, o.collect, sent);
    send(w, goc::core::OrderKind::Recruit, spots, next, 4, o.recruit, sent);
    send(w, goc::core::OrderKind::Explore, others, next, 4, o.explore, sent);
    std::size_t done = 0;
    for (int tick = 5; tick <= 16000 && done < sent.size(); tick += 5) {
        w.debug_run_ticks(5);
        for (Sent& s : sent) {
            const auto* q = w.orders().queue(s.man);
            if (s.at == 0 && !(q && q->has_current() && q->current()->kind == s.kind)) {
                s.at = tick;
                ++s.of->done;
                s.of->ticks += tick;
                ++done;
            }
        }
    }
    for (Timed* t : {&o.extort, &o.collect, &o.recruit, &o.explore})
        if (t->done) t->ticks /= t->done;
    std::printf("  %-16s ticks per order: extort %.0f (%d/%d), collect %.0f (%d/%d), recruit %.0f (%d/%d), explore "
                "%.0f (%d/%d); a week is %u ticks, %.0f extortions one after another\n",
                what, o.extort.ticks, o.extort.done, o.extort.sent, o.collect.ticks, o.collect.done, o.collect.sent,
                o.recruit.ticks, o.recruit.done, o.recruit.sent, o.explore.ticks, o.explore.done, o.explore.sent,
                o.week, o.extort.ticks > 0 ? o.week / o.extort.ticks : 0.0);
    return o;
}
}  // namespace

GOC_TEST(cg16_effect_order_times) {
    CustomRig rig("fx_times");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const OrderTicks mid = time_the_orders(rig, "stock", {});
    const OrderTicks quick = time_the_orders(rig, "each time 25%",
        rules_with({{Rule::ExtortTime, 25}, {Rule::CollectTime, 25}, {Rule::RecruitTime, 25}, {Rule::ExploreTime, 25}}));
    const OrderTicks only = time_the_orders(rig, "extort 400% only", rules_with({{Rule::ExtortTime, 400}}));
    // The time includes the walk, which no setting changes: what has to shrink is the work at the door.
    for (const auto kind : {&OrderTicks::extort, &OrderTicks::collect, &OrderTicks::recruit, &OrderTicks::explore}) {
        EXPECT((mid.*kind).done >= 3);
        EXPECT((quick.*kind).ticks + 100 < (mid.*kind).ticks);
    }
    EXPECT(only.extort.ticks > mid.extort.ticks * 2);
    EXPECT(only.collect.ticks < mid.collect.ticks * 3 / 2);
}

GOC_TEST(cg16_effect_all_order_times) {
    CustomRig rig("fx_alltimes");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const OrderTicks quick = time_the_orders(rig, "all orders 25%", rules_with({{Rule::OrderTimes, 25}}));
    const OrderTicks slow = time_the_orders(rig, "all orders 200%", rules_with({{Rule::OrderTimes, 200}}));
    for (const auto kind : {&OrderTicks::extort, &OrderTicks::collect, &OrderTicks::recruit, &OrderTicks::explore})
        EXPECT((slow.*kind).ticks > (quick.*kind).ticks * 3 / 2);
}

// A job that does not fit into the week cannot be ordered, and the way there comes on top. So the longest times and the
// shortest week still leave half of the week for it, as the original's longest job (Export) does.
GOC_TEST(cg16_effect_orders_fit_the_week) {
    using goc::data::CrimeTable;
    const auto stock = CrimeTable::load_from_dir((std::filesystem::path(GOC_GAME_ROOT) / "Data").string(), nullptr);
    if (!stock) { std::puts("  (skipped: no install)"); return; }
    constexpr auto kExport = static_cast<std::size_t>(goc::core::OrderKind::ExportGoods);
    EXPECT_EQ((*stock)[kExport].order_time, CrimeTable::kWeek / 2);
    for (const int week : {50, 100, 250})
        for (const int times : {25, 100, 200, 400}) {
            CrimeTable t = *stock;
            goc::core::apply_rules(rules_with({{Rule::WeekLength, week}, {Rule::OrderTimes, times}, {Rule::ExtortTime, 400},
                                               {Rule::CollectTime, 400}, {Rule::RecruitTime, 400}, {Rule::ExploreTime, 400}}), t);
            EXPECT_EQ(t.week(), CrimeTable::kWeek * week / 100);
            for (std::size_t i = 0; i < t.size(); ++i) {
                const int was = (*stock)[i].order_time, now = t[i].order_time;
                if (was >= CrimeTable::kWeek) EXPECT_EQ(now, t.week());
                else if (was > 0) EXPECT(now > 0 && now <= t.week() / 2);
                else EXPECT_EQ(now, was);
            }
            // On foot, as far as one can carry the goods in the original's week: 48 a square.
            goc::core::OrderTimeEnv env;
            env.crimes = &t;
            goc::core::Order o;
            o.kind = goc::core::OrderKind::ExportGoods;
            o.dest_col = 2 + 125;
            o.dest_row = 2;
            const int cost = goc::core::order_time_cost(o, 2, 2, false, env);
            std::printf("  a week of %3d%%, times of %3d%%: Export takes %d and with the way %d of %d\n", week, times,
                        t[kExport].order_time, cost, t.week());
            if (week >= 100) EXPECT(cost <= t.week());
        }
}

// The settings work on a mod's numbers, not on the original's.
GOC_TEST(cg16_effect_settings_on_top_of_a_mod) {
    using goc::data::CrimeTable;
    using G = goc::data::GameConstants;
    const std::string data = (std::filesystem::path(GOC_GAME_ROOT) / "Data").string();
    const auto crime = CrimeTable::load_from_dir(data, nullptr);
    const auto constants = G::load_from_dir(data, nullptr);
    if (!crime || !constants) { std::puts("  (skipped: no install)"); return; }
    // An order that takes more than half a week there keeps its share.
    constexpr auto kExport = static_cast<std::size_t>(goc::core::OrderKind::ExportGoods);
    CrimeTable mod = *crime;
    mod.row(kExport).order_time = 9000;
    CrimeTable same = mod, shorter = mod;
    goc::core::apply_rules(CustomRules{}, same);
    goc::core::apply_rules(rules_with({{Rule::WeekLength, 50}}), shorter);
    EXPECT_EQ(same[kExport].order_time, 9000);
    EXPECT_EQ(shorter[kExport].order_time, 4500);
    // Double the price of a campaign is double the mod's price. The land's value is divided by this number.
    G c = *constants;
    EXPECT_EQ(c.at(G::kElectionCostDivisor), 4);
    c.set(G::kElectionCostDivisor, 8);
    goc::core::apply_rules(rules_with({{Rule::ElectionCost, 3}}), c);
    EXPECT_EQ(c.at(G::kElectionCostDivisor), 4);
}

// --- shooting -------------------------------------------------------------------------------------------------
namespace {
// `breath` is the average of what the fighters had lost of their 15 points of stamina at their worst.
struct Shooting { int shots = 0, dead = 0, pairs = 0, fighters = 0; double breath = 0; };
// Twelve of your men with tommy guns, each told to kill the man next to him; the same city every time.
Shooting shoot_out(CustomRig& rig, const CustomRules& rules, goc::core::OrderKind kind = goc::core::OrderKind::KillPerson,
                   std::uint8_t weapon = 3) {
    CustomRules r = rules;
    r.set(Rule::People, 500);
    r.set(Rule::Hoods, 12);
    Shooting out;
    EXPECT(start(rig, r));
    World& w = rig.world;
    w.debug_run_ticks(1);
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const auto men = your_men(w);
    std::vector<std::size_t> targets;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 16) targets.push_back(i);
    std::vector<std::size_t> shooters, victims;
    std::size_t next = 0;
    // Each pair stands in an open street, three cells apart, well away from the other pairs.
    const int width = static_cast<int>(w.grid()->width()) * 5, height = static_cast<int>(w.grid()->height()) * 5;
    const auto street = [&](int c, int r) {
        const Cell* cell = w.grid()->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return cell && cell->type == 0 && w.movement().walkable(c, r);
    };
    for (int y = 4; y + 4 < height && shooters.size() < 12; y += 9)
        for (int x = 4; x + 8 < width && shooters.size() < 12 && next < men.size(); x += 17) {
            if (!(street(x, y) && street(x + 1, y) && street(x + 2, y) && street(x + 3, y))) continue;
            const std::size_t v = targets[shooters.size() * 7];
            all[v].fine_col = static_cast<std::uint16_t>(x);
            all[v].fine_row = static_cast<std::uint16_t>(y);
            all[men[next]].fine_col = static_cast<std::uint16_t>(x + 3);
            all[men[next]].fine_row = static_cast<std::uint16_t>(y);
            all[men[next]].weapon = weapon;
            goc::core::Order kill;
            kill.kind = kind;
            kill.target_id = all[v].id;
            kill.target_index1 = static_cast<std::uint32_t>(v) + 1;
            w.orders().clear(men[next]);
            w.orders().assign(men[next], kill);
            shooters.push_back(men[next]);
            victims.push_back(v);
            ++next;
        }
    EXPECT(shooters.size() >= 10);
    std::map<std::uint32_t, int> lowest;
    for (int tick = 2; tick <= 1500; tick += 2) {
        w.debug_run_ticks(2);
        for (const auto& shot : w.orders().take_released_shots())
            out.shots += std::find(shooters.begin(), shooters.end(), shot.shooter_index) != shooters.end();
        for (const goc::core::BoutRecord& b : w.orders().bouts()) {
            const int now = goc::core::bout_word::stamina(b.word);
            const auto at = lowest.try_emplace(b.self, now).first;
            at->second = std::min(at->second, now);
        }
    }
    for (const auto& [man, worst] : lowest) out.breath += 15 - worst;
    out.fighters = static_cast<int>(lowest.size());
    if (out.fighters) out.breath /= out.fighters;
    out.pairs = static_cast<int>(shooters.size());
    for (const std::size_t v : victims) out.dead += !w.entities().all()[v].alive;
    return out;
}
}  // namespace

GOC_TEST(cg16_effect_shooting) {
    CustomRig rig("fx_shots");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto run = [&](const char* what, const CustomRules& r) {
        const Shooting s = shoot_out(rig, r);
        std::printf("  %-22s %3d shots, %2d of %d dead: %.1f shots a kill\n", what, s.shots, s.dead, s.pairs,
                    s.dead ? static_cast<double>(s.shots) / s.dead : 0.0);
        return s;
    };
    const Shooting mid = run("stock", {});
    const Shooting poor = run("hit chance 25%", rules_with({{Rule::HitChance, 25}}));
    const Shooting keen = run("hit chance 300%", rules_with({{Rule::HitChance, 300}}));
    const Shooting few = run("deadly shots: few", rules_with({{Rule::DeadlyShots, 0}}));
    const Shooting most = run("deadly shots: most", rules_with({{Rule::DeadlyShots, 2}}));
    const Shooting every = run("deadly shots: all", rules_with({{Rule::DeadlyShots, 3}}));
    EXPECT(mid.dead > 0);
    EXPECT(poor.shots * std::max(1, mid.dead) > mid.shots * std::max(1, poor.dead));
    EXPECT(keen.shots * std::max(1, mid.dead) < mid.shots * std::max(1, keen.dead));
    EXPECT(few.shots * std::max(1, mid.dead) > mid.shots * std::max(1, few.dead));
    EXPECT(every.shots * std::max(1, mid.dead) < mid.shots * std::max(1, every.dead));
    EXPECT(most.shots * std::max(1, few.dead) < few.shots * std::max(1, most.dead));
}

// --- how the game is won ---------------------------------------------------------------------------------------
namespace {
// A new game with these rules, played one week from the given state; what the end-of-week check said.
template <class Stage>
goc::core::Outcome after_a_week(CustomRig& rig, CustomRules r, Stage&& stage) {
    r.set(Rule::People, 500);
    EXPECT(start(rig, r));
    rig.world.debug_run_ticks(1);
    stage(rig.world);
    rig.weeks(1, 200);
    return rig.world.outcome();
}
void rivals_gone(World& w) {
    for (std::size_t g = 1; g < w.gangs().size(); ++g)
        const_cast<goc::core::GangDef&>(w.gangs()[g]).active = false;
}
}  // namespace

GOC_TEST(cg16_effect_goals) {
    CustomRig rig("fx_goals");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    using goc::core::Outcome;
    const auto report = [](const char* what, Outcome o) {
        std::printf("  %-52s outcome %d\n", what, static_cast<int>(o));
        return o;
    };
    // Normal and every other goal end when no rival is left; "No goal" goes on.
    EXPECT(report("normal, rivals gone", after_a_week(rig, {}, rivals_gone)) == Outcome::WinEliminate);
    EXPECT(report("no goal, rivals gone", after_a_week(rig, rules_with({{Rule::Goal, 4}}), rivals_gone)) == Outcome::None);
    // A game with no goal comes back from its save.
    const std::filesystem::path file = goctest::temp_fixture("cg16_no_goal_save");
    EXPECT(goc::core::save_world_state(rig.world, rig.session->scene_name, file.string()));
    CustomRig back("fx_goals_back");
    EXPECT(back.session->start_save(file.string(), 1, 1, "").started);
    EXPECT_EQ(back.world.victory().type, goc::core::kGoalNone);
    std::error_code ec;
    std::filesystem::remove(file, ec);
    // Territory: the number of blocks asked for.
    const auto territory = [&](int target, int held) {
        const Outcome o = after_a_week(rig, rules_with({{Rule::Goal, 1}, {Rule::GoalBlocks, target}}),
                                       [held](World& w) { claim_blocks(w, held); });
        std::printf("  territory goal %4d, you hold %4d blocks: outcome %d\n", target, held, static_cast<int>(o));
        return o;
    };
    EXPECT(territory(25, 30) == Outcome::WinTerritory);
    EXPECT(territory(100, 30) == Outcome::None);
    EXPECT(territory(100, 110) == Outcome::WinTerritory);
    EXPECT(territory(1000, 900) == Outcome::None);
    EXPECT(territory(1000, 1010) == Outcome::WinTerritory);
    // Wealth: the worth asked for.
    const auto wealth = [&](int target, int cash) {
        const Outcome o = after_a_week(rig, rules_with({{Rule::Goal, 2}, {Rule::GoalWealth, target}}),
                                       [cash](World& w) { w.debug_set_gang_cash(0, cash); });
        std::printf("  wealth goal $%7d, you have $%7d: outcome %d\n", target, cash, static_cast<int>(o));
        return o;
    };
    EXPECT(wealth(25000, 40000) == Outcome::WinMoney);
    EXPECT(wealth(100000, 40000) == Outcome::None);
    EXPECT(wealth(2000000, 900000) == Outcome::None);
    EXPECT(wealth(2000000, 2100000) == Outcome::WinMoney);
    // Power: who is greatest when the last week ends.
    const auto power = [&](int weeks, unsigned now) {
        const Outcome o = after_a_week(rig, rules_with({{Rule::Goal, 3}, {Rule::GoalWeeks, weeks}}), [now](World& w) {
            w.debug_set_week(now);
            w.debug_set_gang_cash(0, 500000);
        });
        std::printf("  power goal after week %3d, the week ending is %3u: outcome %d\n", weeks, now, static_cast<int>(o));
        return o;
    };
    EXPECT(power(5, 3) == Outcome::None);
    EXPECT(power(5, 4) == Outcome::WinPower);
    EXPECT(power(200, 4) == Outcome::None);
    EXPECT(power(200, 199) == Outcome::WinPower);
}

// --- the original's bugs ---------------------------------------------------------------------------------------
GOC_TEST(cg16_effect_fix_original_bugs) {
    CustomRig rig("fx_bugs");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // One of the known bugs: a bomb in the street forgets the people just across the edge of its own spot.
    const auto caught = [&](int fix) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::FixOriginalBugs, fix}})));
        World& w = rig.world;
        auto& entities = const_cast<goc::core::EntityStore&>(w.entities());
        auto& all = entities.all_mutable();
        goc::core::Projectile bomb;
        bomb.col = 100;
        bomb.row = 100;
        bomb.sub_x = 5;   // at the left edge of its spot
        bomb.sub_y = 48;
        // Four people a few steps away: two on the bomb's spot, two just over the edge.
        std::vector<std::size_t> near;
        for (std::size_t i = 0; i < all.size() && near.size() < 4; ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 16) continue;
            const bool over = near.size() >= 2;
            e.fine_col = static_cast<std::uint16_t>(over ? 99 : 100);
            e.fine_row = 100;
            e.sub_x = static_cast<std::int8_t>(over ? 85 : 20);
            e.sub_y = static_cast<std::int8_t>(near.size() % 2 ? 40 : 56);
            near.push_back(i);
        }
        EXPECT_EQ(static_cast<int>(near.size()), 4);
        std::vector<std::size_t> hit;
        goc::core::FireContext ctx;
        ctx.grid = const_cast<goc::core::CityGrid*>(w.grid());
        ctx.entities = &entities;
        ctx.die = [&hit](std::size_t i, int, int) {
            if (std::find(hit.begin(), hit.end(), i) == hit.end()) hit.push_back(i);
            return true;
        };
        goc::core::DefaultRng rng(3);
        w.fire().street_bomb(ctx, bomb, rng);
        std::printf("  fix original bugs %s: a street bomb catches %d of the 4 people a few steps from it\n",
                    fix ? "on " : "off", static_cast<int>(hit.size()));
        EXPECT_EQ(static_cast<int>(w.fix_original_bugs()), fix);
        return static_cast<int>(hit.size());
    };
    EXPECT_EQ(caught(0), 2);
    EXPECT_EQ(caught(1), 4);
}

GOC_TEST(cg16_effect_week_length) {
    CustomRig rig("fx_week");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto fits = [&](int percent) {
        const OrderTicks o = time_the_orders(rig, ("week " + std::to_string(percent) + "%").c_str(),
                                             rules_with({{Rule::WeekLength, percent}}));
        EXPECT(o.extort.done >= 3);
        return o.extort.ticks > 0 ? o.week / o.extort.ticks : 0.0;
    };
    const double half = fits(50), usual = fits(100), longest = fits(250);
    EXPECT(half < usual * 0.6);
    EXPECT(longest > usual * 2);
}

// --- the settings the original did not offer -------------------------------------------------------------------
namespace {
int sitting_judges(const World& w) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        n += e.kind == EntityKind::Person && e.alive && e.raw_tag == 21 && !e.retired_judge;
    return n;
}
}  // namespace

GOC_TEST(cg16_effect_judges) {
    CustomRig rig("fx_judges");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // How many judges there are, and how many of them share ten cases.
    const auto court = [&](int judges) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Judges, judges}, {Rule::Hoods, 12}})));
        World& w = rig.world;
        w.debug_run_ticks(1);
        w.justice().set_grid(w.grid());
        goc::core::DefaultRng rng(7);
        std::vector<int> used;
        const auto men = your_men(w);
        for (std::size_t k = 0; k < 10 && k < men.size(); ++k) {
            const std::uint32_t serial = file(w, 0x1A, men[k], rng);
            (void)try_in_court(w, men[k], serial, rng);
            const auto* c = crime_of(w, serial);
            if (c && c->judge_index1 && std::find(used.begin(), used.end(), static_cast<int>(c->judge_index1)) == used.end())
                used.push_back(static_cast<int>(c->judge_index1));
        }
        const int n = sitting_judges(w);
        std::printf("  judges %2d: %2d in the city, ten cases go to %d different judges\n", judges, n,
                    static_cast<int>(used.size()));
        return std::make_pair(n, static_cast<int>(used.size()));
    };
    const auto one = court(1), usual = court(12), many = court(40);
    EXPECT_EQ(one.first, 1);
    EXPECT_EQ(usual.first, 12);
    EXPECT_EQ(many.first, 40);
    EXPECT_EQ(one.second, 1);
    EXPECT(usual.second > one.second);
    // A ready-made map gets the missing ones at the end of its first week.
    const auto game = std::make_shared<const goc::core::CustomGame>(goc::core::CustomGame{rules_with({{Rule::Judges, 40}}), {}});
    EXPECT(rig.session->start_pick("Scene1", 1, 1, "", game).started);
    rig.weeks(1, 400);
    std::printf("  Scene1 with 40 judges: %d in the city after a week\n", sitting_judges(rig.world));
    EXPECT_EQ(sitting_judges(rig.world), 40);
}

GOC_TEST(cg16_effect_fbi_ignores) {
    CustomRig rig("fx_fbimoney");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto attention = [&](int percent) {
        // Scene1's lieutenants bank what their teams took from crime at the week's end.
        const auto game = std::make_shared<const goc::core::CustomGame>(
            goc::core::CustomGame{rules_with({{Rule::FbiIncome, percent}}), {}});
        EXPECT(rig.session->start_pick("Scene1", 1, 1, "", game).started);
        World& w = rig.world;
        int bankers = 0;
        for (Entity& e : const_cast<goc::core::EntityStore&>(w.entities()).all_mutable())
            if (e.alive && goc::core::box_banker(e, 0) && bankers == 0) {
                e.team_box = 40000;
                ++bankers;
            }
        EXPECT_EQ(bankers, 1);
        rig.weeks(1, 400);
        const auto& led = w.last_week().gang_ledgers;
        const int heat = w.gangs()[0].fbi_suspicion;
        std::printf("  ignored %3d%%: $%lld from crime next to $%lld legal; F.B.I. suspicion of your gang %d\n", percent,
                    static_cast<long long>(led.empty() ? 0 : led[0].illegal_income),
                    static_cast<long long>(led.empty() ? 0 : led[0].legal_income), heat);
        return heat;
    };
    const int low = attention(25), usual = attention(100), high = attention(800);
    EXPECT(low > usual);
    EXPECT(usual > high);
}

GOC_TEST(cg16_effect_wages) {
    CustomRig rig("fx_wages");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    struct Pay { long long roster, hire, paid; };
    const auto measure = [&](int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Hoods, 12}, {Rule::Wages, percent}})));
        World& w = rig.world;
        Pay p{0, 0, 0};
        for (const std::size_t i : your_men(w)) {
            const Entity& e = w.entities().all()[i];
            p.roster += e.wage;
            p.hire += goc::core::wage_quote(e, w.wage_percent());
        }
        rig.weeks(1, 400);
        const auto& led = w.last_week().gang_ledgers;
        p.paid = led.empty() ? 0 : led[0].wages_paid;
        std::printf("  wages %3d%%: your men are paid $%lld a week, ask $%lld; wages paid at the week's end $%lld\n",
                    percent, p.roster, p.hire, p.paid);
        return p;
    };
    const Pay low = measure(25), usual = measure(100), high = measure(400);
    EXPECT(low.paid > 0 && low.paid * 2 < usual.paid);
    EXPECT(high.paid > usual.paid * 2);
    EXPECT(low.roster * 2 < usual.roster && high.roster > usual.roster * 2);
    // A ready-made map: its men were hired long ago, their pay moves with the setting.
    const auto map_pay = [&](int percent) {
        const auto game = std::make_shared<const goc::core::CustomGame>(
            goc::core::CustomGame{rules_with({{Rule::Wages, percent}}), {}});
        EXPECT(rig.session->start_pick("Scene1", 1, 1, "", game).started);
        long long sum = 0;
        for (const Entity& e : rig.world.entities().all())
            if (e.kind == EntityKind::Person && e.alive && e.gang == 0) sum += e.wage;
        std::printf("  Scene1 wages %3d%%: your men are paid $%lld a week\n", percent, sum);
        return sum;
    };
    const long long cheap = map_pay(25), dear = map_pay(400);
    EXPECT(cheap > 0 && dear > cheap * 10);
}

GOC_TEST(cg16_effect_arms_prices) {
    CustomRig rig("fx_arms");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto costs = [&](int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::ArmsPrices, percent}})));
        World& w = rig.world;
        w.debug_set_gang_cash(0, 90000);
        const auto spent = [&](int slot) {
            const long long before = w.gangs()[0].cash;
            EXPECT(w.buy_armory(0, slot));
            return before - w.gangs()[0].cash;
        };
        const long long tommy = spent(World::kArmoryTommy), car = spent(World::kArmorySpeedster);
        std::printf("  weapons and cars %3d%%: a tommy gun costs $%lld, a fast car $%lld; the market sells dynamite at "
                    "$%d\n",
                    percent, tommy, car, World::res_weapon_price(4, w.arms_percent()));
        return std::make_pair(tommy, car);
    };
    const auto low = costs(25), usual = costs(100), high = costs(400);
    EXPECT_EQ(low.first, usual.first / 4);
    EXPECT_EQ(high.first, usual.first * 4);
    EXPECT_EQ(low.second, usual.second / 4);
    EXPECT_EQ(high.second, usual.second * 4);
}

GOC_TEST(cg16_effect_export_prices) {
    CustomRig rig("fx_export");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const auto paid = [&](int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::ExportPay, percent}})));
        World& w = rig.world;
        // Goods that have waited their two weeks and go to the market at this week's end.
        auto& gang = const_cast<goc::core::GangDef&>(w.gangs()[0]);
        gang.depot.aged = {20000, 10000, 5000};
        rig.weeks(1, 400);
        const auto& led = w.last_week().gang_ledgers;
        const long long got = led.empty() ? 0 : led[0].sales_income;
        std::printf("  export prices %3d%%: the week's goods fetch $%lld\n", percent, got);
        return got;
    };
    const long long low = paid(25), usual = paid(100), high = paid(400);
    EXPECT(usual > 0);
    EXPECT_EQ(low, usual / 4);
    EXPECT_EQ(high, usual * 4);
}

GOC_TEST(cg16_effect_first_day) {
    CustomRig rig("fx_firstday");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // The other gangs' stances toward each other and toward you (1 peace, 2 cease-fire, 3 aggression, 4 war).
    const auto look = [&](const char* what, int& sum, int& pairs) {
        std::string row;
        sum = pairs = 0;
        for (std::size_t g = 1; g < rig.world.gangs().size() && g < 4; ++g)
            for (std::size_t o = 0; o < rig.world.gangs().size() && o < 4; ++o) {
                if (o == g) continue;
                const int st = rig.world.gangs()[g].stance[o];
                row += std::to_string(st);
                sum += st;
                ++pairs;
            }
        std::printf("  %-28s %s\n", what, row.c_str());
    };
    int pairs = 0;
    for (const int how : {1, 2}) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::FirstDay, how}})));
        const std::string name = how == 1 ? "at peace" : "at war";
        int start_sum = 0, later = 0;
        look((name + ", the first day").c_str(), start_sum, pairs);
        EXPECT_EQ(start_sum, pairs * (how == 1 ? 1 : 4));
        rig.weeks(3, 400);
        look((name + ", three weeks on").c_str(), later, pairs);
        if (how == 1) EXPECT(later < pairs * 3);
        else EXPECT(later > pairs * 3);
    }
    const auto game = std::make_shared<const goc::core::CustomGame>(goc::core::CustomGame{rules_with({{Rule::FirstDay, 2}}), {}});
    EXPECT(rig.session->start_pick("Scene1", 1, 1, "", game).started);
    int sum = 0;
    look("at war, Scene1's first day", sum, pairs);
    EXPECT_EQ(sum, pairs * 4);
}

GOC_TEST(cg16_effect_hits_on_people) {
    CustomRig rig("fx_hits");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // The other gangs plan attacks on your thirty shops, again and again; how many of the orders are for a man.
    const auto share = [&](int how) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Businesses, 30}, {Rule::FirstDay, 2},
                                      {Rule::RivalHoods, 20}, {Rule::RivalsKill, how}})));
        World& w = rig.world;
        // Your thirty shops are yours and the others know where they are.
        for (auto& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.is_business() || c.racket_gang != 0) continue;
            c.runner_gang = 0;
            c.known_mask = 0xFF;
        }
        int kills = 0, orders = 0;
        for (int round = 0; round < 40; ++round)
            for (std::size_t g = 1; g < w.gangs().size() && g < 4; ++g)
                for (const auto& note : w.debug_plan_attack(g, 0, 57)) {
                    ++orders;
                    kills += note.kind == goc::core::OrderKind::KillPerson;
                }
        const double part = orders ? static_cast<double>(kills) / orders : 0.0;
        std::printf("  hits on people %d: %4d of %4d attack orders are to kill a man (%.0f%%)\n", how, kills, orders,
                    part * 100);
        return part;
    };
    const double never = share(0), usual = share(1), often = share(2), mostly = share(3);
    EXPECT(never == 0.0);
    EXPECT(usual > never);
    EXPECT(often > usual * 2);
    EXPECT(mostly > often);

    // The other plans that send men after a man: at your boss (task 60), your people (28), your lawyer when you run
    // for mayor (59).
    const auto sent = [&](int how, int task) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::Businesses, 30}, {Rule::FirstDay, 2},
                                      {Rule::Hoods, 20}, {Rule::RivalHoods, 20}, {Rule::RivalsKill, how}})));
        World& w = rig.world;
        for (auto& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) c.known_mask = 0xFF;
        std::vector<Entity>& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
        auto& lawyer = const_cast<goc::core::GangDef&>(w.gangs()[0]).attorney_index1;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].kind != EntityKind::Person || !all[i].alive) continue;
            if (all[i].gang == 0) all[i].identity_known_mask = 0xFF;
            if (lawyer == 0 && all[i].raw_tag == 16) lawyer = static_cast<std::uint32_t>(i) + 1;
        }
        w.politics().campaigning[0] = true;
        int men = 0;
        for (int round = 0; round < 10; ++round)
            for (std::size_t g = 1; g < w.gangs().size() && g < 4; ++g)
                for (const auto& note : w.debug_plan_attack(g, 0, task))
                    men += note.kind == goc::core::OrderKind::KillPerson || note.kind == goc::core::OrderKind::AssaultPerson;
        return men;
    };
    for (const int task : {60, 28, 59}) {
        const int none = sent(0, task), some = sent(1, task);
        std::printf("  plan %d in thirty tries: %d orders against a man, with Never %d\n", task, some, none);
        EXPECT_EQ(none, 0);
        EXPECT(some > 0);
    }
}

GOC_TEST(cg16_effect_blow_damage) {
    CustomRig rig("fx_blows");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // Ten pairs of citizens put to fighting, again and again: the stamina (15 when fresh) each blow takes.
    const auto run = [&](int percent) {
        EXPECT(start(rig, rules_with({{Rule::People, 500}, {Rule::BlowDamage, percent}})));
        World& w = rig.world;
        w.debug_run_ticks(1);
        auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
        std::vector<std::size_t> men;
        for (std::size_t i = 0; i < all.size() && men.size() < 200; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 16) men.push_back(i);
        long blows = 0, points = 0;
        std::map<std::uint32_t, int> was;
        const int width = static_cast<int>(w.grid()->width()) * 5;
        std::size_t next = 0;
        for (int y = 4; y < static_cast<int>(w.grid()->height()) * 5 - 4 && next + 1 < men.size(); y += 9)
            for (int x = 4; x + 8 < width && next + 1 < men.size(); x += 17) {
                const Cell* a = w.grid()->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                const Cell* b = w.grid()->at(static_cast<std::uint32_t>(x + 1), static_cast<std::uint32_t>(y));
                if (!a || !b || a->type != 0 || b->type != 0 || !w.movement().walkable(x, y) ||
                    !w.movement().walkable(x + 1, y))
                    continue;
                for (int k = 0; k < 2; ++k) {
                    all[men[next + k]].fine_col = static_cast<std::uint16_t>(x + k);
                    all[men[next + k]].fine_row = static_cast<std::uint16_t>(y);
                }
                w.debug_stage_fight(men[next], men[next + 1], 0x3C00u);
                next += 2;
                if (next >= 80) goto staged;
            }
    staged:
        for (int tick = 2; tick <= 1200; tick += 2) {
            w.debug_run_ticks(2);
            for (const goc::core::BoutRecord& bout : w.orders().bouts()) {
                const int now = goc::core::bout_word::stamina(bout.word);
                const auto at = was.try_emplace(bout.self, 15).first;
                if (now < at->second) {
                    ++blows;
                    points += at->second - now;
                }
                at->second = now;
            }
        }
        const double each = blows ? static_cast<double>(points) / static_cast<double>(blows) : 0.0;
        std::printf("  damage of blows %3d%%: %ld blows that hurt, %.1f of 15 stamina each\n", percent, blows, each);
        EXPECT(blows >= 20);
        return each;
    };
    // Not below the original: a blow from the front takes one point there already, the least there is.
    const double usual = run(100), more = run(200), most = run(400);
    EXPECT(more > usual);
    EXPECT(most > more);
}

// --- everything at once -----------------------------------------------------------------------------------------
namespace {
// Every setting at its lowest (0), at its highest (1) or anywhere in between (2, by the seed). The city keeps the
// original's size, the low end of those two: bigger cities have runs of their own.
CustomRules everything(int end, std::uint32_t seed) {
    goc::core::DefaultRng rng(seed);
    CustomRules r;
    for (const goc::core::RuleDef& d : goc::core::rule_defs()) {
        std::int32_t v = end == 0 ? d.lo : d.hi;
        if (end == 2)
            v = d.lo + d.step * static_cast<std::int32_t>(rng.next_u32() % static_cast<std::uint32_t>((d.hi - d.lo) / d.step + 1));
        if (d.id == Rule::MapWidth || d.id == Rule::MapHeight) v = d.stock;
        if (d.id == Rule::Attitude && end == 1) v = 2;   // the last one is Normal again, for ready-made maps
        r.set(d.id, v);
    }
    return r;
}
// Nobody outside the city, and no sum of money that has turned into its opposite.
void look_over(const World& w) {
    const int width = static_cast<int>(w.grid()->width()) * 5, height = static_cast<int>(w.grid()->height()) * 5;
    int outside = 0;
    for (const Entity& e : w.entities().all()) {
        if (!(e.kind == EntityKind::Person && e.alive && e.on_map() && (e.fine_col >= width || e.fine_row >= height))) continue;
        if (outside++ < 4)
            std::printf("    outside: kind %d tag %d gang %d at (%u,%u) of %d x %d, aboard %d custody %d\r\n",
                        static_cast<int>(e.kind), e.raw_tag, e.gang, e.fine_col, e.fine_row, width, height, e.aboard,
                        e.custody);
    }
    EXPECT_EQ(outside, 0);
    const auto& wk = w.last_week();
    EXPECT(wk.gross_income >= 0 && wk.running_costs >= 0 && wk.illegal_costs >= 0);
    for (const goc::core::GangDef& g : w.gangs()) EXPECT(g.cash > -1000000 && g.cash < 1000000000);
}
// Six weeks of a game with these rules: saved in the middle, the save plays on as the game itself does.
void six_weeks(const char* what, const std::string& pick, const CustomRules& rules) {
    CustomRig a("fx_extreme_a"), b("fx_extreme_b");
    if (!a.ok || !b.ok) { std::puts("  (skipped: no install)"); return; }
    const auto game = std::make_shared<const goc::core::CustomGame>(goc::core::CustomGame{rules, {}});
    EXPECT(a.session->start_pick(pick, 1, 1, "", game).started);
    World& w = a.world;
    const auto say = [&](const World& at, const char* when) {
        int alive = 0;
        for (const Entity& e : at.entities().all()) alive += e.kind == EntityKind::Person && e.alive;
        std::string cash;
        for (const goc::core::GangDef& g : at.gangs()) cash += " $" + std::to_string(g.cash);
        std::printf("  %s, %s: week %u, %d people alive, cash%s, businesses earned $%ld, outcome %d\n", what, when,
                    at.week(), alive, cash.c_str(), at.last_week().gross_income, static_cast<int>(at.outcome()));
    };
    say(w, "start");
    look_over(w);
    w.debug_run_ticks(1);
    extort_round(w, 4);
    for (int week = 0; week < 3; ++week) {
        a.weeks(1, 200);
        look_over(w);
    }
    say(w, "middle");
    const std::filesystem::path file = goctest::temp_fixture("cg16_extreme_save");
    EXPECT(goc::core::save_world_state(w, a.session->scene_name, file.string()));
    const auto back = b.session->start_save(file.string(), 1, 1, "");
    EXPECT(back.started);
    if (!back.started) { std::printf("  %s\n", back.load_fail_detail.c_str()); return; }
    EXPECT(b.world.custom_game() != nullptr && b.world.custom_game()->rules == rules);
    EXPECT_EQ(goc::game::replay_state_hash(b.world), goc::game::replay_state_hash(w));
    for (int week = 0; week < 3; ++week) {
        a.weeks(1, 200);
        b.weeks(1, 200);
        look_over(w);
    }
    const std::string parts = goctest::differing_parts(w, b.world);
    if (!parts.empty()) std::printf("  different in:%s\n", parts.c_str());
    EXPECT(parts.empty());
    EXPECT_EQ(w.week(), 6u);
    say(w, "end");
    std::error_code ec;
    std::filesystem::remove(file, ec);
}
}  // namespace

GOC_TEST(cg16_extremes_all_low) { six_weeks("all low", "new:" + std::to_string(kSeed), everything(0, 0)); }
GOC_TEST(cg16_extremes_all_high) { six_weeks("all high", "new:" + std::to_string(kSeed), everything(1, 0)); }
GOC_TEST(cg16_extremes_mixed) { six_weeks("random mix", "new:" + std::to_string(kSeed), everything(2, 1929)); }
GOC_TEST(cg16_extremes_scene1) { six_weeks("Scene1, random mix", "Scene1", everything(2, 1931)); }

// --- the presets ------------------------------------------------------------------------------------------------
namespace {
struct Played {
    int police, men, rival_men, cars, start_blocks, end_blocks, mayor_price, constable_price, dead, outcome, goal, target;
    long long cash, rival_cash;
    long gross, shop_price;
    int at_war;   // rivals at war with you at the start
};
// The preset's city (with fewer people, so it runs in time), at the start and three weeks on.
Played play_preset(CustomRig& rig, const char* name) {
    Played p{};
    std::string text;
    for (const goc::game::ui::SetupPreset& s : goc::game::ui::built_in_presets())
        if (s.name == name) text = s.text;
    CustomRules r = CustomRules::parse_loose(text);
    EXPECT((r == CustomRules{}) == (std::string(name) == "Original"));
    r.set(Rule::People, 500);
    EXPECT(start(rig, r));
    World& w = rig.world;
    const auto gang_men = [&](int g) { return people(w, 28, 31, g); };
    p.police = people(w, 17, 18);
    p.men = gang_men(0);
    p.rival_men = gang_men(1);
    for (const Entity& e : w.entities().all()) p.cars += e.kind == EntityKind::Vehicle && e.alive && e.gang == 0;
    p.cash = w.gangs()[0].cash;
    p.rival_cash = w.gangs()[1].cash;
    p.goal = w.victory().type;
    p.target = w.victory().target_blocks;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        p.start_blocks = std::max(p.start_blocks, static_cast<int>(w.grid()->claimed_blocks(static_cast<int>(g))));
    for (std::size_t g = 1; g < w.gangs().size() && g < 4; ++g) p.at_war += w.gangs()[g].stance[0] == 4;
    w.debug_run_ticks(1);
    p.mayor_price = w.bribe_official_quote(0, World::BribeTarget::Mayor, 0);
    std::uint32_t constable = 0;
    for (std::size_t i = 0; i < w.entities().all().size() && !constable; ++i)
        if (w.entities().all()[i].raw_tag == 17) constable = static_cast<std::uint32_t>(i) + 1;
    p.constable_price = w.bribe_official_quote(0, World::BribeTarget::Constable, constable);
    p.shop_price = w.economy()->quote_setup(3, 0, 100, w.economy()->quote_empty_land(100));
    const int alive = people(w, 28, 31);
    rig.weeks(3, 400);
    p.dead = alive - people(w, 28, 31);
    p.gross = w.last_week().gross_income;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        p.end_blocks = std::max(p.end_blocks, static_cast<int>(w.grid()->claimed_blocks(static_cast<int>(g))));
    p.outcome = static_cast<int>(w.outcome());
    std::printf("  %-13s police %3d; you %2d men, %d cars, $%lld; a rival %2d men, $%lld; mayor's price $%d, "
                "constable's $%d; goal %d (%d blocks), most blocks %d then %d; week 3: businesses earn $%ld, "
                "gangs' men %d fewer, outcome %d; %d rivals at war with you; a shop costs $%ld\n",
                name, p.police, p.men, p.cars, p.cash, p.rival_men, p.rival_cash, p.mayor_price, p.constable_price,
                p.goal, p.target, p.start_blocks, p.end_blocks, p.gross, p.dead, p.outcome, p.at_war,
                p.shop_price);
    // No preset may end itself: with no orders given, nobody has won or lost three weeks on.
    EXPECT_EQ(p.outcome, 0);
    return p;
}
}  // namespace

GOC_TEST(cg16_effect_presets_law_and_war) {
    CustomRig rig("fx_presets_a");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const Played was = play_preset(rig, "Original");
    const Played sandbox = play_preset(rig, "Sandbox");
    const Played war = play_preset(rig, "Gang War");
    const Played crackdown = play_preset(rig, "Crackdown");
    const Played corrupt = play_preset(rig, "Corrupt City");
    EXPECT(sandbox.goal == goc::core::kGoalNone && sandbox.cash > was.cash * 5);
    EXPECT(war.rival_men > was.rival_men * 2 && war.rival_cash > was.rival_cash * 3 && war.men > was.men * 2);
    EXPECT(war.at_war == 3 && was.at_war == 0);
    EXPECT(crackdown.police > was.police * 3 / 2 && crackdown.mayor_price > was.mayor_price * 3 / 2);
    EXPECT(corrupt.mayor_price < was.mayor_price / 2 && corrupt.constable_price < was.constable_price / 2);
}

GOC_TEST(cg16_effect_presets_money_and_goals) {
    CustomRig rig("fx_presets_b");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    const Played was = play_preset(rig, "Original");
    const Played hard = play_preset(rig, "Hard Times");
    const Played boom = play_preset(rig, "Boom Town");
    const Played quick = play_preset(rig, "Quick Game");
    const Played community = play_preset(rig, "Community Mix");
    EXPECT(hard.cash < was.cash && hard.gross < was.gross && hard.shop_price > was.shop_price);
    EXPECT(boom.gross > was.gross * 3 / 2);
    EXPECT(quick.goal == 1 && quick.target == 50 && quick.men > was.men * 2 && quick.cash > was.cash);
    // A real gang, but the race is still to run.
    EXPECT(quick.start_blocks < 50);
    EXPECT(community.police < was.police && community.police > 0);
}
