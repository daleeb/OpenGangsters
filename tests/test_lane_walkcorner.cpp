// Lane WALKCORNER: (playtest item 9) - hoods stick walking round corners.
//
// The rig: gang men (copies of a real hood, his anim set and the shipped stride bytes) walk
// order_goto routes between street cells that differ in column and row (so every route turns
// at least one corner) in Scene1 and in a generated city, cars parked off the streets. A man
// whose position does not change for many ticks while his walk is live and no crossing holds
// him has stalled.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_gen.h"
#include "core/move/movement.h"
#include "core/move/ped_router.h"
#include "core/move/traffic.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::World;

namespace {

const goc::game::AppAssets& wc_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

void wc_tables(World& w) {
    const auto& a = wc_assets();
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
}

std::optional<World> wc_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    wc_tables(w);
    return w;
}

std::optional<World> wc_generated(std::uint32_t seed) {
    auto t = goc::data::EconomyTables::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    if (!t) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    auto r = goc::core::generate_city(p, *t, nullptr, nullptr, {}, {}, nullptr);
    if (!r) return std::nullopt;
    World w;
    if (!w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                          std::move(r->entities), r->victory))
        return std::nullopt;
    wc_tables(w);
    return w;
}

struct WcResult {
    int routes = 0, arrived = 0, gave_up = 0, unfinished = 0;
    int stalled = 0;        // still >= kStall ticks while live and not held
    int max_still = 0;      // longest such run
    int over_budget = 0;    // a router walk that finished later than retail's tick budget
    int bfs = 0;            // walks the recode's BFS planned (ped_path refused retail's route)
    int max_held = 0;       // longest crossing hold
    unsigned drift = 0;     // most paths one man dropped at the off-plan drift rule
};

constexpr int kStall = 48;

struct WcOpts {
    int legs = 1;            // walks per man, each from where the last one left him
    bool buildings = false;  // half the ends are built cells with a door (HQ / site walks)
    bool live = false;       // cars drive (the traffic tick) instead of parked
};

// Walk `n` men over corner routes at tick scale `scale`; every man is a copy of the first hood.
WcResult wc_rig(World& w, int scale, int n, std::uint32_t seed, bool verbose, WcOpts o = {}) {
    WcResult res;
    const auto& grid = *w.grid();
    auto& mv = w.movement();
    auto& store = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = store.all_mutable();
    // Park every vehicle on a built cell (no sweep, no body on a street).
    int bc = -1, br = -1;
    for (const goc::core::Cell& c : grid.cells())
        if (c.type != 0) {
            bc = c.fine_col;
            br = c.fine_row;
            break;
        }
    const goc::core::Entity* tmpl = nullptr;
    for (auto& e : all) {
        if (!o.live && e.kind == goc::core::EntityKind::Vehicle) {
            e.fine_col = static_cast<std::uint16_t>(bc);
            e.fine_row = static_cast<std::uint16_t>(br);
            e.sub_x = 48;
            e.sub_y = 48;
        }
        if (!tmpl && e.kind == goc::core::EntityKind::Person && e.gang >= 0 && e.alive &&
            e.raw_tag >= 26 && e.raw_tag <= 30)
            tmpl = &e;
    }
    w.traffic_mutable().bind(store, grid);
    if (!tmpl) return res;
    const goc::core::Entity hood = *tmpl;
    std::vector<std::pair<int, int>> street, built;
    for (const goc::core::Cell& c : grid.cells()) {
        // 0x606700(1) requires pavement. A type-0 cell with a valid
        // quadrant can still be entirely surrounded by forbidden tiles.
        if (c.type == 0 && (c.attr & 1u) && c.shape <= 0x36u &&
            mv.walkable(c.fine_col, c.fine_row))
            street.emplace_back(c.fine_col, c.fine_row);
        else if (c.type >= 1 && c.type <= 11 && mv.door_start(c.fine_col, c.fine_row))
            built.emplace_back(c.fine_col, c.fine_row);
    }
    if (street.size() < 2) return res;
    if (built.empty()) o.buildings = false;
    goc::core::Msvc1998Rng pick(seed);
    const auto end_cell = [&] {
        if (o.buildings && (pick.next_u32() & 1u)) return built[pick.next_u32() % built.size()];
        return street[pick.next_u32() % street.size()];
    };
    // A destination that differs from (c, r) in column and row: the walk turns a corner.
    const auto pick_dest = [&](int c, int r, int& dc, int& dr) {
        for (int tries = 0; tries < 2000; ++tries) {
            const auto b = end_cell();
            const int adx = std::abs(c - b.first), ady = std::abs(r - b.second);
            if (adx < 3 || ady < 3 || adx + ady > 40) continue;
            if (mv.walkable(c, r) && mv.walkable(b.first, b.second) &&
                !mv.reachable(c, r, b.first, b.second))
                continue;
            dc = b.first;
            dr = b.second;
            return true;
        }
        return false;
    };
    struct Probe {
        std::size_t idx;
        int sc = 0, sr = 0, dc = 0, dr = 0, legs_left = 0, leg_t0 = 0;
        int still = 0, max_still = 0, budget = 0, hold = 0, max_hold = 0;
        int route_px = -1, goals = 0, min_stride = 127;   // retail's route for the budget
        bool done = false;
        std::uint16_t lc = 0, lr = 0;
        std::int8_t lx = 0, ly = 0;
    };
    std::vector<Probe> probes;
    // 0x564060 -> 0x5642C0 now uses the shared draw stream. Read
    // the planned goals on the first movement tick, avoiding a second
    // route with different turns. Pass cells split a single goal.
    const auto measure = [&](Probe& pr, const goc::core::Entity& e) {
        pr.route_px = -1;
        pr.goals = 0;
        pr.min_stride = 127;
        pr.lc = e.fine_col;
        pr.lr = e.fine_row;
        pr.lx = e.sub_x;
        pr.ly = e.sub_y;
    };
    // Some start cells have no eligible turn in range. Sample a
    // replacement before issuing the order, keeping all n walkers.
    for (int k = 0; k < 2 * n && static_cast<int>(probes.size()) < n; ++k) {
        const auto a = end_cell();
        int dc = 0, dr = 0;
        if (!pick_dest(a.first, a.second, dc, dr)) continue;
        goc::core::Entity p = hood;
        p.id = 0xFFF0C000u + static_cast<std::uint32_t>(k);
        p.fine_col = static_cast<std::uint16_t>(a.first);
        p.fine_row = static_cast<std::uint16_t>(a.second);
        p.sub_x = 48;
        p.sub_y = 48;
        store.add(p);
        const std::size_t pi = w.entities().size() - 1;
        mv.ensure_agent(pi);
        mv.set_controlled(pi, true);
        const bool accepted = mv.order_goto(pi, dc, dr);
        EXPECT(accepted);
        if (!accepted) continue;
        Probe pr;
        pr.idx = pi;
        pr.sc = a.first;
        pr.sr = a.second;
        pr.dc = dc;
        pr.dr = dr;
        pr.legs_left = o.legs - 1;
        pr.lc = p.fine_col;
        pr.lr = p.fine_row;
        pr.lx = pr.ly = 48;
        measure(pr, w.entities().all()[pi]);
        probes.push_back(pr);
        ++res.routes;
    }
    auto& all2 = store.all_mutable();
    int shown = 0;
    const auto finish_leg = [&](Probe& pr, int t, bool finished) {
        const auto& e = all2[pr.idx];
        const auto wp = mv.walk_probe(pr.idx);
        const bool arrived = finished && mv.goto_arrived(pr.idx);
        if (!finished) ++res.unfinished;
        else if (arrived) ++res.arrived;
        else ++res.gave_up;
        res.max_still = std::max(res.max_still, pr.max_still);
        res.max_held = std::max(res.max_held, pr.max_hold);
        const bool stall = pr.max_still >= kStall;
        const int took = t - pr.leg_t0;
        // Retail's budget (0x5D2740 case 2): a step of tickSpeed x the stride byte per update
        // (the slowest stride the walk showed, 1 px of slack per 16 steps for the 1-in-32
        // jitter) plus the update that pops each goal (L587) and two for the
        // issue and the end. Only a measured street walk has one.
        pr.budget = 0;
        // Keep the existing allowance for 0x607D90's per-goal sub
        // bytes (up to 11 px per axis). No change to the time limit.
        if (pr.route_px >= 0 && pr.min_stride > 0 && pr.min_stride < 127) {
            const int step = scale * pr.min_stride;
            const int steps = (pr.route_px + step - 1) / step;
            pr.budget = steps + steps / 16 + pr.goals + 2 + pr.goals * ((22 + step - 1) / step);
        }
        // A walk the BFS planned (plan_src 2: ped_path refused retail's route on the recode's
        // fence-edge / cell walk model) is not retail's route: no budget, counted apart.
        const bool bfs = wp.plan_src == 2;
        if (bfs) ++res.bfs;
        const bool over =
            !o.live && (!finished || (!bfs && pr.budget > 0 && took > pr.budget));
        if (stall) ++res.stalled;
        if (over) ++res.over_budget;
        if (verbose && (stall || over || !arrived || (bfs && pr.budget > 0 && took > pr.budget)) &&
            shown < 12) {
            ++shown;
            std::printf("    x%d (%d,%d)->(%d,%d) took %d budget %d still %d now (%u,%u,%d,%d) "
                        "arrived %d path %u src %u\n",
                        scale, pr.sc, pr.sr, pr.dc, pr.dr, took, pr.budget, pr.max_still,
                        e.fine_col, e.fine_row, e.sub_x, e.sub_y, arrived ? 1 : 0, wp.path_len,
                        wp.plan_src);
        }
        pr.still = pr.max_still = pr.hold = pr.max_hold = 0;
    };
    goc::core::Msvc1998Rng rng(seed ^ 0x5A5Au);
    const int limit = o.legs * (40000 / scale + 400);
    int t = 1;
    for (; t <= limit; ++t) {
        if (o.live) w.traffic_mutable().tick(store, rng, scale);
        mv.tick(store, rng, scale);
        bool walking = false;
        for (Probe& pr : probes) {
            if (pr.done) continue;
            const auto& e = all2[pr.idx];
            if (!mv.goto_active(pr.idx)) {
                finish_leg(pr, t, true);
                int dc = 0, dr = 0;
                if (pr.legs_left > 0 && pick_dest(e.fine_col, e.fine_row, dc, dr) &&
                    mv.order_goto(pr.idx, dc, dr)) {
                    --pr.legs_left;
                    ++res.routes;
                    pr.sc = e.fine_col;
                    pr.sr = e.fine_row;
                    pr.dc = dc;
                    pr.dr = dr;
                    pr.leg_t0 = t;
                    measure(pr, e);
                    walking = true;
                } else {
                    pr.done = true;
                }
                continue;
            }
            walking = true;
            const auto wp = mv.walk_probe(pr.idx);
            if (t == pr.leg_t0 + 1 && wp.plan_src == 1 && mv.walkable(pr.sc, pr.sr) &&
                mv.walkable(pr.dc, pr.dr)) {
                int col = pr.sc, row = pr.sr;
                int px = col * 96 + pr.lx, py = row * 96 + pr.ly, len = 0;
                for (const auto& goal : mv.lane_of(pr.idx)) {
                    col += goal.dc;
                    row += goal.dr;
                    if (goal.pass) continue;
                    const int x = col * 96 + goal.sx, y = row * 96 + goal.sy;
                    len += std::abs(x - px) + std::abs(y - py);
                    px = x;
                    py = y;
                    ++pr.goals;
                }
                EXPECT(pr.goals > 0);
                pr.route_px = len;
            }
            res.drift = std::max(res.drift, wp.drift_replans);
            if (wp.walking && !wp.held)
                if (const auto* sh = mv.anim_shape(e))
                    for (const std::int8_t st : sh->strides)
                        if (st > 0 && st < pr.min_stride) pr.min_stride = st;
            const bool same = e.fine_col == pr.lc && e.fine_row == pr.lr && e.sub_x == pr.lx &&
                              e.sub_y == pr.ly;
            if (same && !wp.held) {
                if (++pr.still > pr.max_still) pr.max_still = pr.still;
            } else {
                pr.still = 0;
            }
            if (same && wp.held) {
                if (++pr.hold > pr.max_hold) pr.max_hold = pr.hold;
            } else {
                pr.hold = 0;
            }
            pr.lc = e.fine_col;
            pr.lr = e.fine_row;
            pr.lx = e.sub_x;
            pr.ly = e.sub_y;
        }
        if (!walking) break;
    }
    for (Probe& pr : probes)
        if (!pr.done) finish_leg(pr, t, false);
    for (const Probe& pr : probes) mv.cancel_goto(pr.idx);
    return res;
}

void wc_report(const char* tag, int scale, const WcResult& r) {
    std::printf("  %s x%d: %d routes, %d arrived, %d gave up, %d unfinished, %d stalled "
                "(max still %d), %d over budget, %d BFS walks, max held %d, drift %u\n",
                tag, scale, r.routes, r.arrived, r.gave_up, r.unfinished, r.stalled, r.max_still,
                r.over_budget, r.bfs, r.max_held, r.drift);
}

}  // namespace

// pin: corner walks at tick scales 1 / 4 / 10 in Scene1 and a generated city
// (street to street, cars parked) finish within retail's tick budget with no man standing still;
// chained walks with built ends (a door start / door end, as an HQ or site walk) and the same with
// live traffic (only a crossing hold may stop a man) finish with no stall.
GOC_TEST(walkcorner_corner_walks_finish_in_retail_budget_no_stall) {
    const auto check = [](const char* tag, int scale, const WcResult& r, bool budget, int expected) {
        wc_report(tag, scale, r);
        EXPECT_EQ(r.routes, expected);
        EXPECT_EQ(r.stalled, 0);
        EXPECT_EQ(r.unfinished, 0);
        EXPECT_EQ(r.gave_up, 0);
        EXPECT_EQ(r.arrived, r.routes);
        if (budget) EXPECT_EQ(r.over_budget, 0);
    };
    for (int scale : {1, 4, 10}) {
        auto w = wc_scene1();
        if (!w) return;
        check("scene1", scale, wc_rig(*w, scale, 100, 0xC0A1u + scale, true), true, 100);
        auto g = wc_generated(3);
        if (!g) return;
        check("gen3", scale, wc_rig(*g, scale, 100, 0xC0B1u + scale, true), true, 100);
    }
    WcOpts chain;
    chain.legs = 5;
    chain.buildings = true;
    for (int scale : {1, 10}) {
        auto w = wc_scene1();
        if (!w) return;
        check("scene1 chain", scale, wc_rig(*w, scale, 60, 0xC0D1u + scale, true, chain), true, 300);
        auto g = wc_generated(5);
        if (!g) return;
        check("gen5 chain", scale, wc_rig(*g, scale, 60, 0xC0E1u + scale, true, chain), true, 300);
    }
    WcOpts live = chain;
    live.live = true;
    for (int scale : {1, 10}) {
        auto w = wc_scene1();
        if (!w) return;
        check("scene1 live chain", scale, wc_rig(*w, scale, 60, 0xC0C1u + scale, true, live), false, 300);
    }
}


// A walkable quadrant does not imply an approach exists. The original
// live chain reached this pair via the door of (167,88). Keep the failure
// as its own check, outside the pavement-to-pavement arrival trials.
GOC_TEST(walkcorner_isolated_quadrant_refuses_without_a_pavement_approach) {
    auto w = wc_scene1();
    if (!w) return;
    const auto& grid = *w->grid();
    EXPECT(w->movement().walkable(172, 84));
    EXPECT_EQ(grid.at(172, 84)->shape, 0x29);
    const auto crosses = [&](int x, int y) {
        const auto* c = grid.at(x, y);
        return c && c->type == 0 && c->shape <= 0x36u && (c->attr & 1u);
    };
    EXPECT(!crosses(171, 84));
    EXPECT(!crosses(173, 84));
    EXPECT(!crosses(172, 83));
    EXPECT(!crosses(172, 85));
    goc::core::Msvc1998Rng rng(1);
    goc::core::PedRouter router(grid, w->movement().river_course(), 0);
    router.drawing(&rng);
    EXPECT(!router.route({167, 89, 48, 11}, {172, 84, 48, 48}, 1));
    EXPECT(router.goals().empty());
}
