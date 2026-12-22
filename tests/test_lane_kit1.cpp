// Lane KIT1 (for 1.2.1, 2026-12-01): New City gangs start with retail's guns;
// the Vehicle Pool counts the garage. Tester: "On a new game, the gang is shown as owning no
// vehicles or guns in the interface, but when playing week 1, they hop into a vehicle."
// Retail: 0x654C50 calls 0x6CC190(hoods - 1) on the four commands
// put Constants[6] model-0 sedans on the garage +0x19C, L257 +0x330 (revolvers) = hoods - 1,
// +0x340 (dynamite) = Constants[4]. The Vehicle Pool 0x5312D0 walks the garage by
// class (tag 12 van, tag 13 +0x164 0 sedan / 1 roadster), the lieutenant's page 0x5308F0 his
// +0x220; Give 0x683F10 / take 0x6842B0 move the first car of the class between the lists
// (0x531880), the buy 0x684660 builds a car on his list, the sale 0x685CC0 deletes one.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

std::unique_ptr<World> kit1_scene1() {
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

struct Kit1Fixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

Kit1Fixture& kit1_fixture() {
    static Kit1Fixture f = [] {
        Kit1Fixture x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.ok = x.names.has_value();
        return x;
    }();
    return f;
}

bool kit1_install(World& w, const goc::core::CityGenParams& p) {
    Kit1Fixture& f = kit1_fixture();
    if (!f.ok) return false;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                      f.ver_pool, f.hor_pool, nullptr);
    if (!r) return false;
    w.set_names(&*f.names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory);
}

int kit1_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

void kit1_restamp(const std::string& path, std::uint32_t v) {
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(goctest::downgrade_gocs_image(b, v));
    std::ofstream(path, std::ios::binary | std::ios::trunc)
        .write(b.data(), static_cast<std::streamsize>(b.size()));
}

}  // namespace

// G1: every New City command starts with +0x330 = hoods - 1 revolvers and +0x340 =
// Constants[4] (3 without the table) dynamite, the AI ones included; one model-0 sedan on the
// garage, which the Vehicle Pool reads.
GOC_TEST(kit1_newcity_start_kit_per_gang) {
    for (const int hoods : {6, 10}) {
        World w;
        goc::core::CityGenParams p;
        p.seed = 4244;
        p.starting_crew = hoods;
        if (!kit1_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
        EXPECT(w.gangs().size() >= 2u);
        for (std::size_t g = 0; g < w.gangs().size(); ++g) {
            const std::int32_t* a = w.armory(g);
            std::printf("  hoods %d g%zu: revolvers %d dynamite %d | pool sedan %d van %d "
                        "roadster %d (garage %d, planner %d)\n",
                        hoods, g, a[World::kArmoryPistol], a[World::kArmoryBomb],
                        w.res_vehicle_pool(g, 0), w.res_vehicle_pool(g, 1),
                        w.res_vehicle_pool(g, 2), w.garage_car_count(g),
                        static_cast<int>(w.gangs()[g].garage_vehicles));
            EXPECT_EQ(a[World::kArmoryPistol], hoods - 1);
            EXPECT_EQ(a[World::kArmoryBomb], 3);
            for (const int s : {World::kArmoryShotgun, World::kArmoryTommy, World::kArmoryRifle,
                                World::kArmoryTwinPistols, World::kArmorySedan,
                                World::kArmoryTruck, World::kArmorySpeedster})
                EXPECT_EQ(a[s], 0);
            EXPECT_EQ(w.res_weapon_pool(g, 4), hoods - 1);   // the Weapon Pool's revolver row
            EXPECT_EQ(w.res_weapon_pool(g, 5), 3);
            if (!w.gangs()[g].active) continue;
            EXPECT_EQ(w.res_vehicle_pool(g, 0), 1);
            EXPECT_EQ(w.res_vehicle_pool(g, 1), 0);
            EXPECT_EQ(w.res_vehicle_pool(g, 2), 0);
            EXPECT_EQ(w.garage_car_count(g), 1);
        }
    }
}

// Scene1: the Vehicle Pool reads each gang's authored sections 6-9 list by class (the
// recode had seeded the right count of cars with a cycling model and read the empty armory
// slots).
GOC_TEST(kit1_scene1_vehicle_pool_reads_the_authored_garage) {
    auto w = kit1_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& gd = w->scenario_extras().gang_detail;
    EXPECT(gd.ok);
    for (std::size_t g = 0; g < 4 && g < w->gangs().size(); ++g) {
        int want[3] = {0, 0, 0};
        for (const auto& v : gd.gangs[g].vehicles) {
            const int row = v.tag == 12 ? 1 : v.kind == 0 ? 0 : v.kind == 1 ? 2 : -1;
            if (row >= 0) ++want[row];
        }
        std::printf("  g%zu authored %zu: sedan %d van %d roadster %d | pool %d / %d / %d\n", g,
                    gd.gangs[g].vehicles.size(), want[0], want[1], want[2],
                    w->res_vehicle_pool(g, 0), w->res_vehicle_pool(g, 1),
                    w->res_vehicle_pool(g, 2));
        if (gd.gangs[g].vehicles.empty()) continue;   // g3: the staged minimum (no list)
        for (int r = 0; r < 3; ++r) EXPECT_EQ(w->res_vehicle_pool(g, r), want[r]);
        // The store's cars are the list in order, class for class.
        const std::vector<std::size_t> list = w->car_list(g, 0);
        EXPECT_EQ(list.size(), gd.gangs[g].vehicles.size());
        for (std::size_t k = 0; k < list.size() && k < gd.gangs[g].vehicles.size(); ++k) {
            const Entity& car = w->entities().all()[list[k]];
            const auto& rec = gd.gangs[g].vehicles[k];
            EXPECT_EQ(static_cast<int>(car.raw_tag), static_cast<int>(rec.tag));
            if (k == 0 || rec.tag == 12)
                std::printf("    car %zu: tag %u model %u sprite %u at (%u,%u)\n", list[k],
                            static_cast<unsigned>(car.raw_tag),
                            static_cast<unsigned>(car.type_index),
                            static_cast<unsigned>(car.sprite_row), car.fine_col, car.fine_row);
            if (rec.tag == 13) EXPECT_EQ(static_cast<int>(car.type_index), static_cast<int>(rec.kind));
        }
    }
}

// Give vehicle (cmd 31) moves the starting car entity onto the lieutenant's list and take-back
// (32) returns it to the garage; the lieutenant's page and the pool read the lists.
GOC_TEST(kit1_give_and_take_back_move_the_starting_car) {
    World w;
    goc::core::CityGenParams p;
    p.seed = 4244;
    if (!kit1_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    const int hg = kit1_human(w);
    EXPECT(hg >= 0);
    if (hg < 0) return;
    const auto g = static_cast<std::size_t>(hg);
    const auto roster = goc::game::gang_roster(w);
    EXPECT(!roster.empty());
    if (roster.empty()) return;
    const auto t1 = static_cast<std::uint32_t>(roster[0]) + 1;
    const std::vector<std::size_t> garage = w.car_list(g, 0);
    EXPECT_EQ(garage.size(), 1u);
    if (garage.empty()) return;
    const std::size_t car = garage[0];
    const int planner = w.gangs()[g].garage_vehicles;
    EXPECT(!w.res_apply(31, t1, 2, 0));   // no roadster on the garage
    EXPECT(w.res_apply(31, t1, 0, 0));
    EXPECT_EQ(w.entities().all()[car].car_holder1, t1);
    EXPECT_EQ(w.res_vehicle_pool(g, 0), 0);
    EXPECT_EQ(w.res_person_vehicles(t1, 0), 1);
    EXPECT_EQ(goc::core::held_car_count(w.entities().all(), t1), 1);
    EXPECT_EQ(w.gangs()[g].garage_vehicles, planner - 1);
    EXPECT(!w.res_apply(31, t1, 0, 0));   // the garage is empty now
    EXPECT(w.res_apply(32, t1, 0, 0));
    EXPECT_EQ(w.entities().all()[car].car_holder1, 0u);
    EXPECT_EQ(w.res_vehicle_pool(g, 0), 1);
    EXPECT_EQ(w.res_person_vehicles(t1, 0), 0);
    EXPECT_EQ(w.gangs()[g].garage_vehicles, planner);
    EXPECT(!w.res_apply(32, t1, 0, 0));
}

// A bought car (0x684660) is a new car entity on the lieutenant's list, parked by the HQ; taken
// back it shows in the pool; the sale (0x685CC0) deletes one. buy_armory's vehicle slots
// build a garage car. A v109 save keeps the lists and the bought / sold cars.
GOC_TEST(kit1_bought_car_shows_in_the_pool_and_round_trips) {
    World w;
    goc::core::CityGenParams p;
    p.seed = 4244;
    if (!kit1_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(400);
    const int hg = kit1_human(w);
    if (hg < 0) return;
    const auto g = static_cast<std::size_t>(hg);
    const auto roster = goc::game::gang_roster(w);
    if (roster.empty()) return;
    const auto t1 = static_cast<std::uint32_t>(roster[0]) + 1;
    w.debug_set_gang_cash(g, 20000);
    const std::size_t n0 = w.entities().all().size();
    EXPECT(w.res_apply(33, t1, 2, 5000));   // a roadster
    EXPECT_EQ(w.entities().all().size(), n0 + 1);
    const Entity& rd = w.entities().all()[n0];
    EXPECT(rd.kind == EntityKind::Vehicle);
    EXPECT_EQ(static_cast<int>(rd.raw_tag), 13);
    EXPECT_EQ(static_cast<int>(rd.type_index), 1);
    EXPECT_EQ(rd.car_holder1, t1);
    EXPECT_EQ(rd.gang, hg);
    const int hq_d = std::max(std::abs(rd.fine_col - w.gangs()[g].hq_col),
                              std::abs(rd.fine_row - w.gangs()[g].hq_row));
    std::printf("  roadster at (%u,%u), HQ (%d,%d), d %d\n", rd.fine_col, rd.fine_row,
                w.gangs()[g].hq_col, w.gangs()[g].hq_row, hq_d);
    EXPECT(hq_d < 30);
    EXPECT_EQ(w.gangs()[g].cash, 15000);
    EXPECT_EQ(w.res_person_vehicles(t1, 2), 1);
    EXPECT(w.res_apply(33, t1, 1, 3000));   // a van
    EXPECT_EQ(static_cast<int>(w.entities().all()[n0 + 1].raw_tag), 12);
    EXPECT_EQ(w.res_person_vehicles(t1, 1), 1);
    EXPECT(w.res_apply(32, t1, 2, 0));   // the roadster to the garage
    EXPECT_EQ(w.res_vehicle_pool(g, 2), 1);
    EXPECT(w.res_apply(34, t1, 1, 1500));   // the van sold
    EXPECT_EQ(w.res_person_vehicles(t1, 1), 0);
    EXPECT(w.entities().all()[n0 + 1].kind == EntityKind::Unknown);
    EXPECT(!w.entities().all()[n0 + 1].alive);
    EXPECT_EQ(w.gangs()[g].cash, 13500);
    EXPECT(w.buy_armory(g, World::kArmorySedan));
    EXPECT_EQ(w.res_vehicle_pool(g, 0), 2);
    EXPECT_EQ(w.armory(g)[World::kArmorySedan], 0);
    EXPECT(w.res_apply(31, t1, 0, 0));   // the first sedan (the starting car) to him
    const std::vector<std::size_t> pool = w.car_list(g, 0);
    const std::string tmp = goctest::temp_fixture("goc_kit1_v109");
    EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
    World w2;
    EXPECT(kit1_install(w2, p));
    w2.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w2, "New City #4244", tmp));
    EXPECT_EQ(w2.entities().all().size(), w.entities().all().size());
    for (int r = 0; r < 3; ++r) {
        EXPECT_EQ(w2.res_vehicle_pool(g, r), w.res_vehicle_pool(g, r));
        EXPECT_EQ(w2.res_person_vehicles(t1, r), w.res_person_vehicles(t1, r));
    }
    EXPECT(w2.car_list(g, 0) == pool);
    EXPECT(w2.entities().all()[n0].kind == EntityKind::Vehicle);
    EXPECT_EQ(static_cast<int>(w2.entities().all()[n0].type_index), 1);
    EXPECT(w2.entities().all()[n0 + 1].kind == EntityKind::Unknown);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A pre-v109 "New City" save keeps its own (empty) start: the armory is the save's, no gun is
// granted mid-game. Its lieutenant's counted car becomes a held car entity (the garage's
// starting sedan moves to his list), and the retired vehicle slot reads 0.
GOC_TEST(kit1_pre_v109_newcity_save_keeps_its_kit_and_migrates_cars) {
    World w;
    goc::core::CityGenParams p;
    p.seed = 4244;
    if (!kit1_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(400);
    const int hg = kit1_human(w);
    if (hg < 0) return;
    const auto g = static_cast<std::size_t>(hg);
    const auto roster = goc::game::gang_roster(w);
    if (roster.empty()) return;
    const auto t1 = static_cast<std::uint32_t>(roster[0]) + 1;
    // The world a v108 session wrote: no starting guns, a give made as counts.
    for (std::size_t k = 0; k < w.gangs().size(); ++k) {
        w.debug_set_armory(k, World::kArmoryPistol, 0);
        w.debug_set_armory(k, World::kArmoryBomb, 0);
    }
    w.debug_set_armory(g, World::kArmorySedan, 2);
    w.entities_mutable().all_mutable()[t1 - 1].lt_vehicles = {1, 0, 0};
    const std::string tmp = goctest::temp_fixture("goc_kit1_v108");
    EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
    kit1_restamp(tmp, 108);
    World w2;
    EXPECT(kit1_install(w2, p));
    w2.set_ticks_per_week(400);
    EXPECT_EQ(w2.armory(g)[World::kArmoryPistol], 5);   // the v109 generator's start ...
    EXPECT(goc::core::load_world_state(w2, "New City #4244", tmp));
    for (std::size_t k = 0; k < w2.gangs().size(); ++k) {   // ... the save's own armory
        EXPECT_EQ(w2.armory(k)[World::kArmoryPistol], 0);
        EXPECT_EQ(w2.armory(k)[World::kArmoryBomb], 0);
        EXPECT_EQ(w2.armory(k)[World::kArmorySedan], 0);
    }
    EXPECT_EQ(w2.res_person_vehicles(t1, 0), 1);
    EXPECT_EQ(w2.res_vehicle_pool(g, 0), 0);
    EXPECT_EQ(w2.entities().all().size(), w.entities().all().size());
    for (const Entity& e : w2.entities().all())
        for (const std::int32_t v : e.lt_vehicles) EXPECT_EQ(v, 0);
    // A v108 count with no garage car of its class: a new car of the class.
    w.entities_mutable().all_mutable()[t1 - 1].lt_vehicles = {1, 1, 0};
    EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
    kit1_restamp(tmp, 108);
    World w3;
    EXPECT(kit1_install(w3, p));
    w3.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w3, "New City #4244", tmp));
    EXPECT_EQ(w3.res_person_vehicles(t1, 0), 1);
    EXPECT_EQ(w3.res_person_vehicles(t1, 1), 1);
    EXPECT_EQ(w3.entities().all().size(), w.entities().all().size() + 1);
    const Entity& made = w3.entities().all().back();   // not in the file: nobody aboard it
    EXPECT(!made.aboard);
    EXPECT_EQ(made.vehicle_index1, 0u);
    EXPECT_EQ(made.driver_index1, 0u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The driving hook (KIT1 addendum): retail's gangster travel 0x4C5810 boards only his +0x154
// car, dealt from his lieutenant's +0x220 by 0x49C530; the garage +0x19C is nobody's. A given
// car is the holder's team's; another member and a garage car do not drive.
GOC_TEST(kit1_held_car_is_its_holders_team_car) {
    for (const bool give : {false, true}) {
        World w;
        goc::core::CityGenParams p;
        p.seed = 4244;
        if (!kit1_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
        const int hg = kit1_human(w);
        if (hg < 0) return;
        const auto g = static_cast<std::size_t>(hg);
        const auto roster = goc::game::gang_roster(w);
        if (roster.empty()) return;
        const auto t1 = static_cast<std::uint32_t>(roster[0]) + 1;
        if (give) EXPECT(w.res_apply(31, t1, 0, 0));
        const auto& all = w.entities().all();
        std::size_t other = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].gang == hg && all[i].alive &&
                all[i].raw_tag == 29 && i + 1 != t1 &&
                goc::core::crew_head_of(all, static_cast<std::uint32_t>(i) + 1) != t1) {
                other = i;
                break;
            }
        EXPECT(other != SIZE_MAX);
        if (other == SIZE_MAX) return;
        const goc::core::CityGrid* grid = w.grid();
        const int gw = static_cast<int>(grid->fine_width());
        const int gh = static_cast<int>(grid->fine_height());
        const int hc = w.gangs()[g].hq_col, hr = w.gangs()[g].hq_row;
        const auto dc = static_cast<std::uint16_t>(hc > gw / 2 ? 8 : gw - 9);
        const auto dr = static_cast<std::uint16_t>(hr > gh / 2 ? 8 : gh - 9);
        auto& ents = w.entities_mutable();
        const bool other_drives =
            w.driving().maybe_start_journey(ents, other, dc, dr, w.movement());
        std::printf("  give %d: member %zu (head %u) drives to (%u,%u): %d\n", give ? 1 : 0,
                    other, goc::core::crew_head_of(all, static_cast<std::uint32_t>(other) + 1),
                    dc, dr, other_drives ? 1 : 0);
        EXPECT(!other_drives);   // a garage car is nobody's; a given car is the team's
        // The lieutenant drives only the car given to him (0x4C5810 boards +0x154, which
        // 0x49C530 deals from his +0x220). Re-stage: Give vehicle (0x683F10) writes no
        // +0x154, so a given car is driven only after the next commit deals it.
        EXPECT(!w.driving().maybe_start_journey(ents, t1 - 1, dc, dr, w.movement()));
        goc::core::TeamSchedule ts;   // the commit's deal (no rows: he is no row's man)
        ts.gang = hg;
        ts.head1 = t1;
        w.deal_team_cars(ts);
        EXPECT_EQ(w.driving().maybe_start_journey(ents, t1 - 1, dc, dr, w.movement()), give);
    }
}

// The AI binding (0x6D4690) pops garage cars onto the group lieutenant's +0x220;
// the next turn's release (0x6D6DA0 -> 0x48D8F0) hands them back. The planner count and the
// car entities stay in step: garage count + team cars == the authored garage.
GOC_TEST(kit1_ai_binding_moves_garage_cars_to_teams) {
    auto w = kit1_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto team_cars = [&](std::size_t g) {
        int n = 0;
        for (const Entity& e : w->entities().all())
            if (World::is_gang_vehicle(e) && e.gang == static_cast<int>(g) && e.car_holder1 != 0)
                ++n;
        return n;
    };
    for (int turn = 0; turn < 2; ++turn) {
        w->debug_run_gang_ai();
        for (std::size_t g = 1; g < 3; ++g) {
            const int auth = static_cast<int>(w->scenario_extras().gang_detail.gangs[g].vehicles.size());
            std::printf("  turn %d g%zu: garage %d (planner %d), on teams %d, authored %d\n", turn, g,
                        w->garage_car_count(g), static_cast<int>(w->gangs()[g].garage_vehicles),
                        team_cars(g), auth);
            EXPECT_EQ(w->garage_car_count(g) + team_cars(g), auth);
            EXPECT_EQ(static_cast<int>(w->gangs()[g].garage_vehicles), w->garage_car_count(g));
        }
    }
}
