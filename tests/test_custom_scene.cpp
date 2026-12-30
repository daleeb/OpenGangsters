// A custom game on the original's ready-made maps: what is not changed is the map's own, what is
// changed goes on top of it, and a save brings both back. And the length of the week, on any map.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/police/fbi_pool.h"
#include "core/rules/characters.h"
#include "core/rules/custom_rules.h"
#include "core/rules/rule_tables.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/save_state.h"
#include "custom_rig.h"
#include "game/command_log.h"
#include "game/easter_eggs.h"

using goc::core::CustomGame;
using goc::core::CustomRules;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::game::replay_state_hash;
using goctest::CustomRig;
using goctest::rules_with;
namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kSeed = 20260712;

goc::game::Session::CustomGamePtr game_with(const CustomRules& r) {
    return std::make_shared<const CustomGame>(CustomGame{r, {}});
}

bool start(CustomRig& rig, const std::string& pick, const CustomRules* r = nullptr) {
    return rig.session->start_pick(pick, 1, 1, "", r ? game_with(*r) : nullptr).started;
}

bool same_state(const goc::core::World& a, const goc::core::World& b) {
    const std::string parts = goctest::differing_parts(a, b);
    if (!parts.empty()) std::printf("  different in:%s\n", parts.c_str());
    return parts.empty() && replay_state_hash(a) == replay_state_hash(b);
}

std::uint8_t moved(int v, int by) { return static_cast<std::uint8_t>(std::clamp(v + by, 0, 255)); }

}  // namespace

GOC_TEST(custom_crew_wages_scale_once_on_both_city_types) {
    CustomRig rig("crew_wages");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    CustomGame game;
    game.crew[0] = goc::core::kDiamonds;
    game.rules.set(Rule::Wages, 200);
    for (const char* pick : {"Scene1", "new:20260712"}) {
        EXPECT(rig.session->start_pick(pick, 1, 1, "", std::make_shared<const CustomGame>(game)).started);
        int found = 0;
        const auto& record = rig.assets.hoods_table->record(game.crew[0] - 1u);
        for (const auto& e : rig.world.entities().all()) {
            if (e.kind != EntityKind::Person || e.gang != 0 || e.raw_tag != 29 ||
                !goc::core::is_of_record(e, record)) continue;
            ++found;
            EXPECT_EQ(static_cast<int>(e.wage), goc::core::wage_quote(e, 200));
            EXPECT_EQ(e.wage_demand, e.wage);
        }
        EXPECT_EQ(found, 1);
    }
}

GOC_TEST(custom_goals_accept_classic_placement_but_not_edited_rivals) {
    CustomRig rig("goals_placement");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    // The spacing setting added to older saves at load must not invalidate a run.
    CustomRules rules = rules_with({{Rule::FixOriginalBugs, 1}, {Rule::HqSpacing, 0}});
    EXPECT(start(rig, "Scene1", &rules));
    EXPECT(goc::game::goals_count(rig.world, false));
    rules.set(Rule::HqSpacing, 2);
    EXPECT(start(rig, "Scene1", &rules));
    EXPECT(!goc::game::goals_count(rig.world, false));
    rules = CustomRules{};
    rules.rivals[1].cash = 1000;
    EXPECT(start(rig, "Scene1", &rules));
    EXPECT(!goc::game::goals_count(rig.world, false));
}

GOC_TEST(cg16_map_nothing_changed_is_the_original) {
    CustomRig normal("map_normal"), custom("map_custom");
    if (!normal.ok || !custom.ok) { std::puts("  (skipped: no install)"); return; }
    const CustomRules stock;
    EXPECT(start(normal, "Scene1"));
    EXPECT(start(custom, "Scene1", &stock));
    EXPECT(custom.world.custom_game() == nullptr);
    EXPECT_EQ(custom.world.economy_strength(), normal.world.economy_strength());
    EXPECT_EQ(custom.world.opponents_ai(), normal.world.opponents_ai());
    EXPECT_EQ(replay_state_hash(custom.world), replay_state_hash(normal.world));
    normal.weeks(1);
    custom.weeks(1);
    EXPECT_EQ(replay_state_hash(custom.world), replay_state_hash(normal.world));
}

GOC_TEST(cg16_map_takes_the_changes) {
    CustomRig a("map_plain"), b("map_changed");
    if (!a.ok || !b.ok) { std::puts("  (skipped: no install)"); return; }
    const CustomRules changes = rules_with({{Rule::Money, 50000}, {Rule::RivalMoney, 21000}, {Rule::Dynamite, 9},
                                            {Rule::Fbi, 150}, {Rule::PoliceHostility, -100},
                                            {Rule::CitizenHostility, -40}, {Rule::CitizenFear, 60},
                                            {Rule::OwnerHostility, 80}, {Rule::OwnerFear, -20}, {Rule::Loyalty, 40},
                                            {Rule::Economy, 150}, {Rule::Attitude, 2}, {Rule::Goal, 1},
                                            {Rule::GoalBlocks, 75}});
    const CustomRules fewer = rules_with({{Rule::Fbi, 5}, {Rule::Police, 50}, {Rule::Judges, 3},
                                          {Rule::Attitude, goc::core::kNormalOnMap}}),
                      none = rules_with({{Rule::Police, 0}});
    const auto policemen = [](const goc::core::World& w) {
        return std::ranges::count_if(w.entities().all(), [](const auto& e) {
            return e.kind == EntityKind::Person && e.alive && (e.raw_tag == 17 || e.raw_tag == 18);
        });
    };
    const auto judges = [](const goc::core::World& w) {
        return std::ranges::count_if(w.entities().all(), [](const auto& e) {
            return e.kind == EntityKind::Person && e.alive && e.raw_tag == 21 && !e.retired_judge;
        });
    };
    int maps = 0;
    const auto run_a_week = [](const std::string& map) { return map == "Scene1" || map == "Scene2"; };
    for (int n = 1; n <= 10; ++n) {
        const std::string map = "Scene" + std::to_string(n);
        if (!start(a, map)) continue;
        ++maps;
        EXPECT(start(b, map, &changes));
        const auto &was = a.world, &is = b.world;
        const auto& v = was.victory();
        std::printf("  %s: goal %d/%d/%lld/%d, economy %d, %zu agents; cash", map.c_str(), v.type, v.target_blocks,
                    static_cast<long long>(v.target_assets), v.target_weeks, was.economy_strength(),
                    was.justice().fbi().pool.size());
        for (const auto& g : was.gangs()) std::printf(" %lld", static_cast<long long>(g.cash));
        std::printf("; dynamite");
        for (std::size_t g = 0; g < was.gangs().size(); ++g) std::printf(" %d", was.armory(g)[5]);
        std::printf("\n");

        for (std::size_t g = 0; g < is.gangs().size(); ++g) {
            EXPECT_EQ(is.gangs()[g].human, was.gangs()[g].human);
            EXPECT_EQ(static_cast<long long>(is.gangs()[g].cash), is.gangs()[g].human ? 50000LL : 21000LL);
            EXPECT_EQ(is.armory(g)[5], 9);
        }
        EXPECT_EQ(is.victory().type, 1);
        EXPECT_EQ(is.victory().target_blocks, 75);
        EXPECT_EQ(is.economy_strength(), was.economy_strength() * 150 / 100);
        EXPECT_EQ(was.opponents_ai(), 0);
        EXPECT_EQ(is.opponents_ai(), 2);
        EXPECT_EQ(is.justice().fbi().pool.size(), 150u);
        EXPECT_EQ(policemen(is), policemen(was));
        EXPECT(start(b, map, &fewer));
        EXPECT_EQ(b.world.justice().fbi().pool.size(), 5u);
        EXPECT_EQ(b.world.victory().type, v.type);
        EXPECT_EQ(policemen(b.world), 49);   // and the chief
        EXPECT(judges(was) > 3);
        EXPECT_EQ(judges(b.world), 3);
        EXPECT_EQ(b.world.opponents_ai(), 1);
        if (run_a_week(map)) {
            b.weeks(1);
            EXPECT_EQ(judges(b.world), 3);
            std::printf("    of %lld policemen 49 are left; a week later %lld\n",
                        static_cast<long long>(policemen(was)), static_cast<long long>(policemen(b.world)));
            EXPECT_EQ(policemen(b.world), 49);
            EXPECT(start(b, map, &none));
            b.weeks(1);
            EXPECT_EQ(policemen(b.world), 0);
        }
        EXPECT(start(b, map, &changes));

        const auto &old = was.entities().all(), &now = is.entities().all();
        EXPECT_EQ(now.size(), old.size());
        int citizens = 0, police = 0, hoods = 0, wrong = 0;
        for (std::size_t i = 0; i < std::min(old.size(), now.size()); ++i) {
            const auto &o = old[i], &e = now[i];
            if (o.kind != EntityKind::Person) continue;
            const bool citizen = o.raw_tag == 16, cop = o.raw_tag >= 17 && o.raw_tag <= 20;
            for (std::size_t g = 0; g < 4; ++g) {
                wrong += e.attitude_hostility[g] != moved(o.attitude_hostility[g], citizen ? -40 : cop ? -100 : 0);
                wrong += e.attitude_fear[g] != moved(o.attitude_fear[g], citizen ? 60 : 0);
            }
            const bool hood = o.raw_tag >= 26 && o.raw_tag <= 29;
            wrong += e.loyalty != moved(o.loyalty, hood ? 40 : 0);
            citizens += citizen;
            police += cop;
            hoods += hood;
        }
        int keepers = 0;
        const auto &cells = was.grid()->cells(), &cells2 = is.grid()->cells();
        EXPECT_EQ(cells2.size(), cells.size());
        for (std::size_t i = 0; i < std::min(cells.size(), cells2.size()); ++i) {
            const bool keeper = goc::core::keeper_is_class15(cells[i]);
            keepers += keeper;
            for (std::size_t g = 0; g < 4; ++g) {
                wrong += cells2[i].occ_hostility[g] != moved(cells[i].occ_hostility[g], keeper ? 80 : 0);
                wrong += cells2[i].occ_fear[g] != moved(cells[i].occ_fear[g], keeper ? -20 : 0);
            }
        }
        std::printf("    %d citizens, %d policemen, %d gang members, %d shopkeepers, %d not as they should be\n",
                    citizens, police, hoods, keepers, wrong);
        EXPECT_EQ(wrong, 0);
        EXPECT(citizens > 100 && police > 0 && hoods > 0 && keepers > 100);
    }
    EXPECT_EQ(maps, 10);
}

GOC_TEST(cg16_save_brings_a_custom_game_back) {
    CustomRig a("save_from"), b("save_to");
    if (!a.ok || !b.ok) { std::puts("  (skipped: no install)"); return; }
    const CustomRules changes = rules_with({{Rule::Money, 40000}, {Rule::Fbi, 130}, {Rule::Police, 200},
                                            {Rule::CitizenFear, 60}, {Rule::OwnerHostility, -40}, {Rule::Goal, 3},
                                            {Rule::GoalWeeks, 40}, {Rule::WeekLength, 150}, {Rule::Suspicion, 200},
                                            {Rule::BribePrices, 50}, {Rule::HitChance, 150}, {Rule::Protection, 200},
                                            {Rule::Hoods, 9}, {Rule::RivalCars, 3}});
    const fs::path file = goctest::temp_fixture("cg16_custom_save");
    for (const std::string& pick : {std::string("Scene1"), "new:" + std::to_string(kSeed)}) {
        EXPECT(start(a, pick, &changes));
        a.weeks(2);
        EXPECT(goc::core::save_world_state(a.world, a.session->scene_name, file.string()));
        const auto hash = replay_state_hash(a.world);
        const auto back = b.session->start_save(file.string(), 1, 1, "");
        EXPECT(back.started);
        if (!back.started) { std::printf("  %s: %s\n", pick.c_str(), back.load_fail_detail.c_str()); continue; }
        EXPECT(b.world.custom_game() != nullptr);
        if (b.world.custom_game()) EXPECT(b.world.custom_game()->rules == changes);
        EXPECT_EQ(replay_state_hash(b.world), hash);
        EXPECT_EQ(b.world.ticks_per_week(), 36000u);
        EXPECT_EQ(b.world.week_time(), 18000);
        // Both play on alike.
        a.world.debug_run_ticks(300);
        b.world.debug_run_ticks(300);
        EXPECT_EQ(replay_state_hash(b.world), replay_state_hash(a.world));
    }
    // The next game is a normal one again, from the menu or from a save.
    CustomRig fresh("save_after");
    for (const std::string& pick : {std::string("Scene1"), "new:" + std::to_string(kSeed + 1)}) {
        EXPECT(start(fresh, pick));
        EXPECT(start(a, pick));
        EXPECT(a.world.custom_game() == nullptr);
        EXPECT_EQ(a.world.ticks_per_week(), 24000u);
        EXPECT_EQ(a.world.week_time(), 12000);
        EXPECT(same_state(a.world, fresh.world));
    }
    fresh.weeks(1);
    EXPECT(goc::core::save_world_state(fresh.world, fresh.session->scene_name, file.string()));
    EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
    EXPECT(b.world.custom_game() == nullptr);
    EXPECT_EQ(b.world.week_time(), 12000);
    EXPECT(same_state(b.world, fresh.world));
    std::error_code ec;
    fs::remove(file, ec);
}

// GOCS v306: a killer who has not found his man yet has no shoot goal; the first look at him starts one.
// A load took it as begun, so his first step was another one, and the loaded game parted from the saved one.
GOC_TEST(cg16_a_hunt_goes_on_after_a_load) {
    CustomRig a("hunt_from"), b("hunt_to");
    if (!a.ok || !b.ok) { std::puts("  (skipped: no install)"); return; }
    using goc::core::Entity;
    EXPECT(start(a, "Scene1"));
    a.world.set_planning_enabled(false);
    if (a.world.planning()) a.world.begin_working_week();
    a.world.scheduler().set_speed_level(0);
    const auto step = [](goc::core::World& w) { w.advance(w.scheduler().tick_seconds()); };
    const auto people = [](goc::core::World& w) -> auto& {
        return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    };
    step(a.world);
    auto& all = people(a.world);
    const auto& walk = a.world.movement();
    // His man sits in a building 20 to 40 squares off, where nobody of his gang has seen him.
    const auto hood = [&](const Entity& e, int gang) {
        return e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == gang && e.raw_tag == 29;
    };
    std::size_t man = all.size(), hunter = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (man == all.size() && hood(all[i], 1) && !walk.walkable(all[i].fine_col, all[i].fine_row)) man = i;
        if (hunter == all.size() && hood(all[i], 0)) hunter = i;
    }
    EXPECT(man < all.size() && hunter < all.size());
    if (man == all.size() || hunter == all.size()) return;
    const auto open_row = [&](int c, int r) {   // four street squares side by side
        for (int k = 0; k < 4; ++k) if (!walk.walkable(c + k, r)) return false;
        return true;
    };
    int hc = -1, hr = -1;
    for (int d = 20; d <= 40 && hc < 0; ++d)
        for (int dx = -d; dx <= d && hc < 0; ++dx)
            if (open_row(all[man].fine_col + dx, all[man].fine_row + d)) { hc = all[man].fine_col + dx; hr = all[man].fine_row + d; }
    EXPECT(hc >= 0);
    if (hc < 0) return;
    Entity& h = all[hunter];
    a.world.orders().clear(hunter);
    a.world.movement().cancel_goto(hunter);
    h.fine_col = static_cast<std::uint16_t>(hc);
    h.fine_row = static_cast<std::uint16_t>(hr);
    h.sub_x = h.sub_y = 48;
    h.weapon = 9;
    h.raw_tag = 28;   // only the head of a team looks for the man
    for (Entity& e : all) e.seen_cooldown = {};
    goc::core::Order kill;
    kill.kind = goc::core::OrderKind::KillPerson;
    kill.flags = goc::core::kOrderAutoIssued;
    kill.target_index1 = static_cast<std::uint32_t>(man) + 1;
    kill.target_id = all[man].id;
    a.world.orders().set_order(hunter, kill);
    for (int i = 0; i < 6; ++i) step(a.world);
    const auto phase = [&](goc::core::World& w) {
        const auto* q = w.orders().queue(hunter);
        return q && q->current() ? static_cast<int>(q->current()->phase()) : -1;
    };
    EXPECT_EQ(phase(a.world), static_cast<int>(goc::core::kOrderPhaseKillSearch));

    const fs::path file = goctest::temp_fixture("cg16_hunt");
    EXPECT(goc::core::save_world_state(a.world, a.session->scene_name, file.string()));
    EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
    b.world.set_planning_enabled(false);
    b.world.scheduler().set_speed_level(0);
    EXPECT(same_state(a.world, b.world));
    EXPECT_EQ(phase(b.world), static_cast<int>(goc::core::kOrderPhaseKillSearch));
    // In both games the man now stands in the street before him, seen.
    for (goc::core::World* w : {&a.world, &b.world}) {
        auto& p = people(*w);
        w->orders().clear(man);
        w->movement().cancel_goto(man);
        w->movement().cancel_goto(hunter);
        for (const std::size_t i : {man, hunter}) {
            p[i].fine_col = static_cast<std::uint16_t>(i == man ? hc + 3 : hc);
            p[i].fine_row = static_cast<std::uint16_t>(hr);
            p[i].sub_x = p[i].sub_y = 48;
        }
        p[man].seen_cooldown[0] = 166;
    }
    bool drew = false;   // he found him: the gun came out
    int alike = 0;
    for (int i = 0; i < 12; ++i) {
        step(a.world);
        step(b.world);
        drew = drew || people(a.world)[hunter].action == 6;
        if (replay_state_hash(a.world) == replay_state_hash(b.world)) ++alike;
    }
    EXPECT(drew);
    EXPECT_EQ(alike, 12);
    std::error_code ec;
    fs::remove(file, ec);
}

GOC_TEST(cg16_length_of_the_week) {
    CustomRig rig("week");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    for (const int percent : {50, 100, 200, 250}) {
        const CustomRules r = rules_with({{Rule::WeekLength, percent}});
        EXPECT(start(rig, "new:" + std::to_string(kSeed), &r));
        auto& w = rig.world;
        EXPECT_EQ(w.ticks_per_week(), 24000u * static_cast<unsigned>(percent) / 100);
        EXPECT_EQ(w.week_time(), 12000 * percent / 100);
        // An order for the whole week still fills it, and any other leaves half of it for the way there.
        const auto& stock = *rig.assets.crime_table;
        const auto t = goc::core::make_custom_tables({r, {}}, nullptr, &stock, nullptr);
        int whole = 0, less = 0;
        for (std::size_t i = 0; i < stock.size(); ++i) {
            const int was = stock[i].order_time, is = (*t->crime)[i].order_time;
            if (was >= 12000) { ++whole; EXPECT_EQ(is, was * percent / 100); }
            else { ++less; EXPECT_EQ(is, std::min(was, w.week_time() / 2)); }
        }
        EXPECT(whole > 0 && less > 0);
    }
}

// A step keeps what it noted about the city while nobody has changed a square (World::advance). The second
// game is made to look afresh at every step, as every game did before.
GOC_TEST(cg16_kept_lists_change_nothing) {
    CustomRig kept("kept"), fresh("looks");
    if (!kept.ok || !fresh.ok) { std::puts("  (skipped: no install)"); return; }
    const CustomRules many = rules_with({{Rule::Gangs, 8}, {Rule::Attitude, 2}});
    for (const CustomRules* rules : {static_cast<const CustomRules*>(nullptr), &many}) {
        for (CustomRig* g : {&kept, &fresh}) {
            EXPECT(g->city(kSeed, rules));
            const_cast<std::vector<goc::core::GangDef>&>(g->world.gangs())[0].human = false;   // the computer plays all
            g->world.set_planning_enabled(false);
            if (g->world.planning()) g->world.begin_working_week();
            g->world.scheduler().set_speed_level(3);   // eight times as fast: 3,000 steps a week
        }
        for (int step = 1; step <= 3400; ++step) {
            kept.world.advance(0.03);
            (void)const_cast<goc::core::CityGrid&>(*fresh.world.grid()).cells_mutable();
            fresh.world.advance(0.03);
            if (step % 425 == 0) EXPECT_EQ(replay_state_hash(kept.world), replay_state_hash(fresh.world));
        }
        EXPECT_EQ(kept.world.week(), 1u);
    }
}
