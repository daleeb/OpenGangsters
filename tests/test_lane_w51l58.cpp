// L58 (vehicles, 2026-12-02): the 1:1 port of the car removal, the weekly trip reset
// and the HQ parking miss.
//   0x618CD0 (vt+8 of 0x685CC0's sale): the car leaves the world with its Pos kept; a
//            trip on it is frozen (never ticked: 0x6D7AD0's list walk), not aborted to 0xFFFF.
//   0x460300: the weekly person reset deletes the order and the car goal in
//            any phase and touches no car; a riding trip goes on riderless.
//   0x6E01B0: an eliminated gang's listed cars are removed from the world.
//   0x614E10 / 0x6161E0 / 0x60C0D0: the spiral's miss parks at the last position,
//            one rand(0x2F3) per placement, the boarding target's door fix-up.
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
#include "core/move/car_planner.h"
#include "core/map/city_gen.h"
#include "core/move/driving.h"
#include "core/rng/rng.h"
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

struct L58Fixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

L58Fixture& l58_fixture() {
    static L58Fixture f = [] {
        L58Fixture x;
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

bool l58_install(World& w, const goc::core::CityGenParams& p) {
    L58Fixture& f = l58_fixture();
    if (!f.ok) return false;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                      f.ver_pool, f.hor_pool, nullptr);
    if (!r) return false;
    w.set_names(&*f.names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory);
}

int l58_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

bool l58_scene(World& w, const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

bool l58_scene1(World& w) { return l58_scene(w, "Scene1"); }

int l58_gang_cars(const World& w, int g) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Vehicle && e.gang == g && (e.raw_tag == 12 || e.raw_tag == 13))
            ++n;
    return n;
}

// A counting stream (the draws of 0x614E10 / 0x60C0D0 are the pin).
struct L58Rng final : goc::core::IRng {
    int draws = 0;
    std::uint32_t v = 0;
    std::uint32_t next_u32() override {
        ++draws;
        return v++;
    }
    void seed(std::uint32_t) override {}
};

// A New City world with the human lieutenant holding one given sedan, ordered to a far corner.
struct L58Trip {
    World w;
    int hg = -1;
    std::uint32_t t1 = 0;
    std::size_t car = SIZE_MAX;
    std::uint16_t dest_col = 0, dest_row = 0;
    bool ok = false;
};

void l58_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

bool l58_trip_setup(L58Trip& t) {
    goc::core::CityGenParams p;
    p.seed = 4244;
    if (!l58_install(t.w, p)) return false;
    t.w.set_ticks_per_week(400);
    t.w.scheduler().set_speed_level(0);
    t.hg = l58_human(t.w);
    if (t.hg < 0) return false;
    const auto roster = goc::game::gang_roster(t.w);
    if (roster.empty()) return false;
    t.t1 = static_cast<std::uint32_t>(roster[0]) + 1;
    if (!t.w.res_apply(31, t.t1, 0, 0)) return false;   // a sedan to his +0x220
    const auto g = static_cast<std::size_t>(t.hg);
    const auto cars = t.w.car_list(g, t.t1);
    if (cars.empty()) return false;
    t.car = cars.front();
    // Giving the sedan adds it to the team list. Travel reads the
    // driver's assignment, made separately at handout (0x49C530).
    goc::core::TeamSchedule ts;
    ts.gang = t.hg;
    ts.head1 = t.t1;
    t.w.deal_team_cars(ts);
    const goc::core::CityGrid* grid = t.w.grid();
    const int gw = static_cast<int>(grid->fine_width());
    const int gh = static_cast<int>(grid->fine_height());
    const int hc = t.w.gangs()[g].hq_col, hr = t.w.gangs()[g].hq_row;
    const auto dc = static_cast<std::uint16_t>(hc > gw / 2 ? 8 : gw - 9);
    const auto dr = static_cast<std::uint16_t>(hr > gh / 2 ? 8 : gh - 9);
    auto& ents = t.w.entities_mutable();
    if (!t.w.driving().maybe_start_journey(ents, t.t1 - 1, dc, dr, t.w.movement())) return false;
    t.dest_col = dc;
    t.dest_row = dr;
    t.ok = true;
    return true;
}

// Ticks until the rider is hidden aboard (the Drive stage) or the budget is spent.
bool l58_run_until_aboard(L58Trip& t, int budget) {
    for (int k = 0; k < budget; ++k) {
        l58_tick(t.w);
        if (t.w.entities().all()[t.t1 - 1].aboard) return true;
    }
    return false;
}

}  // namespace

// A sold car is removed from the world (0x618CD0): off every list, its Pos kept (the
// recode's tombstone used to overwrite it with 0xFFFF).
GOC_TEST(w51l58_sold_car_keeps_its_pos_in_limbo) {
    World w;
    goc::core::CityGenParams p;
    p.seed = 4244;
    if (!l58_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    const int hg = l58_human(w);
    if (hg < 0) return;
    const auto g = static_cast<std::size_t>(hg);
    const auto roster = goc::game::gang_roster(w);
    if (roster.empty()) return;
    const auto t1 = static_cast<std::uint32_t>(roster[0]) + 1;
    w.debug_set_gang_cash(g, 20000);
    const std::size_t n0 = w.entities().all().size();
    EXPECT(w.res_apply(33, t1, 1, 3000));   // a van
    EXPECT_EQ(w.entities().all().size(), n0 + 1);
    const Entity before = w.entities().all()[n0];
    EXPECT(w.res_apply(34, t1, 1, 1500));   // the van sold
    const Entity& after = w.entities().all()[n0];
    EXPECT(after.kind == EntityKind::Unknown);
    EXPECT(!after.alive);
    EXPECT_EQ(after.car_holder1, Entity::kCarNoList);
    EXPECT(goc::core::DrivingSystem::car_in_limbo(after));
    EXPECT_EQ(static_cast<int>(after.fine_col), static_cast<int>(before.fine_col));
    EXPECT_EQ(static_cast<int>(after.fine_row), static_cast<int>(before.fine_row));
    EXPECT_EQ(static_cast<int>(after.sub_x), static_cast<int>(before.sub_x));
    EXPECT(after.fine_col != 0xFFFF);
}

// A team riding a car that is sold stays aboard in the stopped car: the trip is
// frozen, not aborted, and nobody is ever set off the map. (0x611300 / 0x6121F0 never run for
// a car on no list.) the weekly reset then ends the frozen trip and sets him at the HQ.
GOC_TEST(w51l58_team_in_a_sold_car_stays_aboard_until_the_reset) {
    auto t = std::make_unique<L58Trip>();
    if (!l58_fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(l58_trip_setup(*t));
    if (!t->ok) return;
    World& w = t->w;
    const auto g = static_cast<std::size_t>(t->hg);
    EXPECT(l58_run_until_aboard(*t, 6000));
    if (!w.entities().all()[t->t1 - 1].aboard) return;
    const Entity car0 = w.entities().all()[t->car];
    const Entity rider0 = w.entities().all()[t->t1 - 1];
    EXPECT(w.res_apply(34, t->t1, 0, 1000));   // the sedan sold under him
    EXPECT(goc::core::DrivingSystem::car_in_limbo(w.entities().all()[t->car]));
    const int aborted0 = w.driving().journeys_aborted;
    const std::uint32_t week0 = w.week();
    int guard = 0;
    while (w.week() == week0 && ++guard < 20000) {
        l58_tick(w);
        const Entity& r = w.entities().all()[t->t1 - 1];
        const Entity& c = w.entities().all()[t->car];
        EXPECT(r.fine_col < 5000 && r.fine_row < 5000);   // nobody at 0xFFFF
        EXPECT_EQ(static_cast<int>(c.fine_col), static_cast<int>(car0.fine_col));
        EXPECT_EQ(static_cast<int>(c.fine_row), static_cast<int>(car0.fine_row));
        if (w.week() == week0) {
            EXPECT(r.aboard);   // hidden in the stopped car until the rollover
            EXPECT_EQ(static_cast<int>(r.fine_col), static_cast<int>(rider0.fine_col));
            EXPECT_EQ(static_cast<int>(r.fine_row), static_cast<int>(rider0.fine_row));
        }
    }
    EXPECT(w.week() != week0);
    EXPECT_EQ(w.driving().journeys_aborted, aborted0);
    // The reset: he stands at the HQ, no longer aboard, and the frozen trip is gone.
    const Entity& r = w.entities().all()[t->t1 - 1];
    EXPECT(!r.aboard);
    EXPECT_EQ(static_cast<int>(r.fine_col), w.gangs()[g].hq_col);
    EXPECT_EQ(static_cast<int>(r.fine_row), w.gangs()[g].hq_row);
    EXPECT(w.driving().journeys_reset >= 1);   // the frozen trip ended at the reset
}

// The weekly reset deletes the car goal in the Drive phase and leaves the car alone. It
// drives on alone and parks (0x6121F0 case 2). The man is set at the HQ, not aboard.
GOC_TEST(w51l58_reset_sets_the_rider_at_the_hq_and_the_car_drives_on) {
    auto t = std::make_unique<L58Trip>();
    if (!l58_fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(l58_trip_setup(*t));
    if (!t->ok) return;
    World& w = t->w;
    const auto g = static_cast<std::size_t>(t->hg);
    EXPECT(l58_run_until_aboard(*t, 6000));
    if (!w.entities().all()[t->t1 - 1].aboard) return;
    const std::uint32_t week0 = w.week();
    const int completed0 = w.driving().journeys_completed;
    int guard = 0;
    while (w.week() == week0 && ++guard < 20000) l58_tick(w);
    EXPECT(w.week() != week0);
    const Entity& r = w.entities().all()[t->t1 - 1];
    EXPECT(!r.aboard);
    EXPECT_EQ(r.vehicle_index1, 0u);
    EXPECT_EQ(static_cast<int>(r.fine_col), w.gangs()[g].hq_col);
    EXPECT_EQ(static_cast<int>(r.fine_row), w.gangs()[g].hq_row);
    const Entity c_at_reset = w.entities().all()[t->car];
    EXPECT(c_at_reset.kind == EntityKind::Vehicle);
    EXPECT_EQ(c_at_reset.driver_index1, 0u);
    // Follow this car's code 6, the same signal used by DrivingSystem::car_called.
    // Other gangs may start trips while the riderless sedan is driving.
    // Allow a full journey before another weekly HQ parking pass.
    w.set_ticks_per_week(30000);
    bool parked = false;
    for (guard = 0; guard < 20000 && !parked; ++guard) {
        l58_tick(w);
        const auto& calls = w.traffic().rider_calls();
        parked = std::find(calls.begin(), calls.end(), t->car) != calls.end();
    }
    EXPECT(parked);
    EXPECT(w.driving().journeys_completed > completed0);
    EXPECT_EQ(w.entities().all()[t->car].driver_index1, 0u);
    EXPECT_EQ(w.driving().driverless_moves, 0LL);
}

// A man still walking to the car (or boarding) at the reset: the trip is erased, the
// car stays where it is and free, and he is at the HQ, not walking back.
GOC_TEST(w51l58_reset_drops_a_fetch_and_leaves_the_car) {
    auto t = std::make_unique<L58Trip>();
    if (!l58_fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(l58_trip_setup(*t));
    if (!t->ok) return;
    World& w = t->w;
    const auto g = static_cast<std::size_t>(t->hg);
    // End this week before the walk to the sedan can finish.
    EXPECT(w.driving().fetching(t->t1 - 1));
    w.set_ticks_per_week(1);
    const Entity car0 = w.entities().all()[t->car];
    // The person reset must leave the car in place. The subsequent gang-wide
    // HQ garage pass is allowed to choose a different parking space.
    EXPECT(w.driving().reset_trip(w.entities_mutable(), t->t1 - 1, w.movement()));
    EXPECT_EQ(w.entities().all()[t->car].fine_col, car0.fine_col);
    EXPECT_EQ(w.entities().all()[t->car].fine_row, car0.fine_row);
    EXPECT_EQ(w.entities().all()[t->car].driver_index1, 0u);
    // Repeat through the full weekly reset as well.
    EXPECT(w.driving().maybe_start_journey(w.entities_mutable(), t->t1 - 1,
                                           t->dest_col, t->dest_row, w.movement()));
    EXPECT(w.driving().fetching(t->t1 - 1));
    const std::uint32_t week0 = w.week();
    l58_tick(w);
    EXPECT(w.week() != week0);
    EXPECT(!w.driving().riding(t->t1 - 1));
    const Entity& r = w.entities().all()[t->t1 - 1];
    EXPECT(!r.aboard);
    EXPECT_EQ(static_cast<int>(r.fine_col), w.gangs()[g].hq_col);
    EXPECT_EQ(static_cast<int>(r.fine_row), w.gangs()[g].hq_row);
    EXPECT_EQ(w.entities().all()[t->car].driver_index1, 0u);
}

// An eliminated gang's cars on its lists leave the world (0x6E01B0: unlinked,
// vt+8 = 0x618CD0). The recode left them on the map as gang -1 cars, which TrafficSystem::bind
// adopts as moving traffic after a load.
GOC_TEST(w51l58_elimination_removes_the_dead_gangs_cars) {
    World w;
    if (!l58_scene1(w) || !w.grid()) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(200);
    w.scheduler().set_speed_level(0);
    EXPECT(w.gangs().size() >= 4 && !w.gangs()[2].human);
    std::vector<std::size_t> g2;
    for (std::size_t i = 0; i < w.entities().all().size(); ++i) {
        const Entity& e = w.entities().all()[i];
        if (e.kind == EntityKind::Vehicle && e.gang == 2) g2.push_back(i);
    }
    EXPECT(!g2.empty());
    w.debug_set_gang_cash(2, -50000);
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    EXPECT(!w.gangs()[2].active);
    int removed = 0, neutral = 0;
    for (const std::size_t i : g2) {
        const Entity& e = w.entities().all()[i];
        if (goc::core::DrivingSystem::car_in_limbo(e)) ++removed;
        if (e.kind == EntityKind::Vehicle && e.gang < 0) ++neutral;
    }
    std::printf("  g2 cars %zu: removed %d, neutral %d\n", g2.size(), removed, neutral);
    EXPECT_EQ(removed, static_cast<int>(g2.size()));
    EXPECT_EQ(neutral, 0);
}

// 0x614E10 ignores 0x6161E0's return: a spiral that finds no cell parks the car at its
// LAST position (the start + (50, 50) for the north first step), on a code that is no lane the
// start's subs 48 / 48, and draws exactly one rand(0x2F3) per placement.
GOC_TEST(w51l58_hq_spiral_miss_parks_at_the_walk_end_and_draws_once) {
    World w;
    if (!l58_scene1(w) || !w.grid()) { std::printf("  (skipped: no install)\n"); return; }
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    const auto& hq = w.gangs()[0];
    const int hc = hq.hq_col, hr = hq.hq_row;
    // A hit first: one draw, the lane pose.
    {
        L58Rng rng;
        Entity car;
        EXPECT(goc::core::DrivingSystem::park_new_car_at_hq(w.entities(), *grid, hc, hr, car,
                                                            &rng));
        EXPECT_EQ(rng.draws, 1);
    }
    // No cell inside the square the spiral can reach: every cell within 52 becomes a kerb
    // bulb (code 20, not a lane).
    for (auto& c : grid->cells_mutable()) {
        if (std::abs(static_cast<int>(c.fine_col) - hc) <= 52 &&
            std::abs(static_cast<int>(c.fine_row) - hr) <= 52) {
            c.type = 0;
            c.shape = 20;
        }
    }
    L58Rng rng;
    Entity car;
    car.facing = 4;
    EXPECT(goc::core::DrivingSystem::park_new_car_at_hq(w.entities(), *grid, hc, hr, car, &rng));
    EXPECT_EQ(static_cast<int>(car.fine_col), hc + 50);
    EXPECT_EQ(static_cast<int>(car.fine_row), hr + 50);
    EXPECT_EQ(static_cast<int>(car.sub_x), 48);
    EXPECT_EQ(static_cast<int>(car.sub_y), 48);
    EXPECT_EQ(static_cast<int>(car.facing), 4);   // +0x4A unchanged by 0x614E10's default arm
    EXPECT_EQ(rng.draws, 1);
}

// The door fix-up 0x60C0D0 (the boarding target's miss arm): on a building cell it
// takes the side that has a door onto a road-net cell and steps onto it; a road cell is a no-op
// that draws nothing.
GOC_TEST(w51l58_door_fixup_steps_onto_the_road_net_and_a_road_cell_is_a_no_op) {
    World w;
    if (!l58_scene1(w) || !w.grid()) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::CityGrid& grid = *w.grid();
    int tested = 0, moved = 0;
    for (const auto& c : grid.cells()) {
        if (c.type < 1 || c.type > 10) continue;
        if ((c.fine_col % 5 == 2 && c.fine_row % 5 == 2)) continue;   // the block-centre step
        goc::core::CarPos p;
        p.x = c.fine_col;
        p.y = c.fine_row;
        L58Rng rng;
        const bool ok = goc::core::door_point_60c0d0(grid, p, rng);
        if (!ok) {
            EXPECT_EQ(rng.draws, 1);   // only the side pick (L65)
            EXPECT_EQ(p.x, static_cast<int>(c.fine_col));
            EXPECT_EQ(p.y, static_cast<int>(c.fine_row));
        } else {
            EXPECT_EQ(rng.draws, 2);   // the side pick and the sub across the door
            EXPECT(std::max(std::abs(p.x - static_cast<int>(c.fine_col)),
                            std::abs(p.y - static_cast<int>(c.fine_row))) == 1);
            const auto* n = grid.at(static_cast<std::uint32_t>(p.x),
                                    static_cast<std::uint32_t>(p.y));
            EXPECT(n && n->type == 0 && (n->attr & 2u) != 0);
            ++moved;
        }
        if (++tested >= 400) break;
    }
    EXPECT(moved > 0);
    for (const auto& c : grid.cells()) {
        if (c.type != 0 || c.shape == 0xFF) continue;
        goc::core::CarPos p;
        p.x = c.fine_col;
        p.y = c.fine_row;
        L58Rng rng;
        EXPECT(!goc::core::door_point_60c0d0(grid, p, rng));
        EXPECT_EQ(rng.draws, 0);
        break;
    }
}

// 0x4474A0 builds exactly the authored list (v202 cars, no minimum, no cap). Scene1 is
// 8 / 9 / 10 / 0, Scene2 has none, Scene10 1 / 12 / 1 / 6 (the cap of 10 used to drop two).
GOC_TEST(w51l58_scenario_garages_are_exactly_the_authored_lists) {
    struct Row { const char* scene; int n[4]; };
    const Row rows[] = {{"Scene1", {8, 9, 10, 0}}, {"Scene2", {0, 0, 0, 0}},
                        {"Scene10", {1, 12, 1, 6}}};
    for (const Row& r : rows) {
        World w;
        if (!l58_scene(w, r.scene)) { std::printf("  (skipped %s: no install)\n", r.scene); continue; }
        for (int g = 0; g < 4 && g < static_cast<int>(w.gangs().size()); ++g) {
            std::printf("  %s g%d: %d cars (authored %d, planner %d)\n", r.scene, g,
                        l58_gang_cars(w, g), r.n[g], w.gangs()[static_cast<std::size_t>(g)].garage_vehicles);
            EXPECT_EQ(l58_gang_cars(w, g), r.n[g]);
            EXPECT_EQ(static_cast<int>(w.gangs()[static_cast<std::size_t>(g)].garage_vehicles),
                      r.n[g]);
        }
    }
}

// A scenario save stamped below the exact-garage version was written under the staged
// rule (minimum 2, cap 10); the session hands its stamp to the boot so the store lines up.
GOC_TEST(w51l58_pre_bump_scenario_boot_keeps_the_staged_garage) {
    World w;
    w.set_scenario_boot_stamp(World::kExactScenarioGarageStamp - 1);
    if (!l58_scene1(w)) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT_EQ(l58_gang_cars(w, 0), 8);
    EXPECT_EQ(l58_gang_cars(w, 1), 9);
    EXPECT_EQ(l58_gang_cars(w, 2), 10);
    EXPECT_EQ(l58_gang_cars(w, 3), 2);   // the staged minimum
    World w2;
    w2.set_scenario_boot_stamp(World::kExactScenarioGarageStamp);
    EXPECT(l58_scene1(w2));
    EXPECT_EQ(l58_gang_cars(w2, 3), 0);
}
