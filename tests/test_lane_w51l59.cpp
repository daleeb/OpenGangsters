// L59 (vehicles, 2026-12-04): the 1:1 port of the car side of the vehicles-3 / -4 specs.
//   0x611300 / 0x617540 / 0x6145C0 / 0x616F50: retail cars never hold for a person; the
//            recode's last-metre hold (ped_yield_) is off, its person index is never built.
//   0x4C3DD0 0x617090: a ride that ends gets a plain walk to the trip's
//            destination (no new drive decision); a car off the lane codes sets no target and does
//            not move.
//   0x6121F0 L417 / 0x611300 L950: no trip budget; every route-empty car plans in the call.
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
#include "core/move/driving.h"
#include "core/move/traffic.h"
#include "core/rng/rng.h"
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

struct L59Fixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

L59Fixture& l59_fixture() {
    static L59Fixture f = [] {
        L59Fixture x;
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

bool l59_install(World& w, std::uint32_t seed) {
    L59Fixture& f = l59_fixture();
    if (!f.ok) return false;
    goc::core::CityGenParams p;
    p.seed = seed;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                      f.ver_pool, f.hor_pool, nullptr);
    if (!r) return false;
    w.set_names(&*f.names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory);
}

bool l59_scene1(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

void l59_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

}  // namespace

// Retail has no trip budget (0x6121F0's route-empty arm plans in the same call for every
// such car); the recode capped the plans at two a tick. Re-pinned at the flip (gaptraffic r12): the
// retail mover's cars reach an empty list at their own times (a finished leg parks, state 6 -> 0,
// then 0x6121F0 pulls out and routes), so the pin primes the arm: unmounted, unstopped,
// moving errand-0 cars with their lists emptied and state 0 all route in the one tick (0x618360).
GOC_TEST(w51_496_route_empty_cars_plan_without_a_per_tick_cap_0x6121F0) {
    World w;
    if (!l59_scene1(w)) { std::printf("  (skipped: no install)\n"); return; }
    w.debug_run_ticks(200);
    auto& t = w.traffic_mutable();
    EXPECT(t.retail_mover());
    std::vector<std::size_t> primed;
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) {
        auto& m = t.car_mover_mutable(k);
        if ((m.flags54 & 4u) != 0 || (m.flags60 & 0x80u) != 0 || !m.errand_present || m.errand_tag != 0 ||
            m.rate == 0)
            continue;
        m.nodes.clear();
        m.state = 0;
        primed.push_back(k);
    }
    const int before = t.plans_made();
    w.debug_run_ticks(1);
    const int d = t.plans_made() - before;
    // r18 re-stage (a trajectory move: the gang cars on the mover hold their seats): a primed car
    // that reaches a gated junction's edge in the tick stops there and returns before 0x6121F0
    // (0x611300 via 0x617540: speed and rate := 0), so it cannot route; every other
    // primed car routes in the one tick.
    std::size_t routed = 0, edge_held = 0;
    for (std::size_t k : primed) {
        const auto& m = t.car_mover(k);
        if (!m.nodes.empty()) ++routed;
        else if (m.speed == 0 && m.rate == 0) ++edge_held;
    }
    std::printf("  primed %zu, plans in the tick %d, primed cars with a list %zu, held at an edge %zu\n",
                primed.size(), d, routed, edge_held);
    EXPECT(primed.size() > 10u);
    EXPECT_EQ(routed + edge_held, primed.size());                       // routed, or edge-held
    EXPECT(static_cast<std::size_t>(d) >= primed.size() - edge_held);   // no cap: a plan each
}

// (0x617090): a gang car off the lane codes sets no target and does not move in
// its cell for the ride; the ride ends at once and the driver WALKS to the destination
// (0x4C3DD0)
// instead of re-deciding the drive: one boarding, not a get-in / get-out loop.
GOC_TEST(w51_494_unmoved_ride_ends_in_a_walk_not_a_new_ride) {
    auto w = std::make_unique<World>();
    if (!l59_install(*w, 4244)) { std::printf("  (skipped: no install)\n"); return; }
    w->set_ticks_per_week(400000);
    w->scheduler().set_speed_level(0);
    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    EXPECT(hg >= 0);
    const auto roster = goc::game::gang_roster(*w);
    EXPECT(!roster.empty());
    if (hg < 0 || roster.empty()) return;
    const std::uint32_t t1 = static_cast<std::uint32_t>(roster[0]) + 1;
    EXPECT(w->res_apply(31, t1, 0, 0));
    const auto cars = w->car_list(static_cast<std::size_t>(hg), t1);
    EXPECT(!cars.empty());
    if (cars.empty()) return;
    // Re-stage (lane teamsched r4): Give vehicle (0x683F10) writes no +0x154 and the
    // gangster's travel 0x4C5810 boards only that slot, so the given car is dealt to him as the
    // next commit's 0x49C530 does (he is no row's man: L111).
    {
        goc::core::TeamSchedule ts;
        ts.gang = hg;
        ts.head1 = t1;
        w->deal_team_cars(ts);
    }
    auto& ents = w->entities_mutable();
    EXPECT_EQ(ents.all()[t1 - 1].car_slot1, static_cast<std::uint32_t>(cars.front()) + 1);
    Entity& car = ents.all_mutable()[cars.front()];
    // Park the car on a pavement cell next to the road (off the lane codes).
    // gapcity re-stage (was r <= 4): on the v204 lot builders (GOCS v204: 0x54AE60(mask) /
    // 0x554070 parks, 0x553840.. civics) seed 4244's car stands where ring 4 holds no walkable
    // off-lane cell; the search ring only stages the pin, which is unchanged.
    const goc::core::CityGrid* grid = w->grid();
    bool placed = false;
    for (int r = 1; r <= 8 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                const int c = car.fine_col + dx, rr = car.fine_row + dy;
                if (c < 0 || rr < 0) continue;
                const goc::core::Cell* cell =
                    grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
                if (!cell || goc::core::TrafficSystem::drivable(cell) ||
                    !w->movement().walkable(c, rr))
                    continue;
                car.fine_col = static_cast<std::uint16_t>(c);
                car.fine_row = static_cast<std::uint16_t>(rr);
                car.sub_x = car.sub_y = 48;
                placed = true;
            }
    EXPECT(placed);
    if (!placed) return;
    const int gw = static_cast<int>(grid->fine_width()), gh = static_cast<int>(grid->fine_height());
    const int hc = w->gangs()[static_cast<std::size_t>(hg)].hq_col;
    const int hr = w->gangs()[static_cast<std::size_t>(hg)].hq_row;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(hc > gw / 2 ? 8 : gw - 9);
    o.dest_row = static_cast<std::uint16_t>(hr > gh / 2 ? 8 : gh - 9);
    w->orders().assign(t1 - 1, o);
    // Merge 55 re-stage: the counters are the whole city's, and the merged lanes start other men's
    // rides inside these 4000 ticks (two more by tick 131, none this man's). The pin is about THIS
    // man: he boards once and his unmoved ride ends in the walk (0x4C3DD0), so his
    // boardings are counted as rising edges of his own journey.
    int his_rides = 0;
    bool was_riding = false;
    for (int k = 0; k < 4000; ++k) {
        l59_tick(*w);
        const bool now = w->driving().riding(t1 - 1);
        if (now && !was_riding) ++his_rides;
        was_riding = now;
    }
    std::printf("  his rides %d; city journeys started %d completed %d aborted %d\n", his_rides,
                w->driving().journeys_started, w->driving().journeys_completed,
                w->driving().journeys_aborted);
    EXPECT_EQ(his_rides, 1);
}
