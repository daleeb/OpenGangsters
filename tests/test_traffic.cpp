// Traffic tests: ambient tag-13 cars drive the directed lane net continuously
// — population scales with the road net, cars stay on drivable cells with
// lane-legal facings, one car per cell, edge recycling keeps the flow, and a
// seeded RNG makes the whole system deterministic.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

// (sec. 8): a stock scene's road traffic is its section-14 cars
// and vans; these pins used to watch the spawn_ambient top-up, gone there.
bool lane_stock(const goc::core::Entity& e) {
    if (e.raw_tag != 12 && e.raw_tag != 13) return false;   // section 14 has the trams too
    return e.source_section == 14 || e.source_section == goc::core::TrafficSystem::kAmbientSource;
}


bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

bool lane_legal_facing(std::uint8_t f) {
    return f == 0 || f == 4 || f == 8 || f == 12;
}

// Roadway whitelist pinned INDEPENDENTLY of TrafficSystem::drivable: directed
// lanes 0-3/8-11, junction corners 4..19, boulevard through lane 54. Cars on
// kerb bulbs (20), medians (37/38), alleys (41) or pavement/forecourt cells
// (>= 0x38) — or any non-type-0 cell — are regressions (QA: "cars on
// footpaths / through buildings").
bool roadway_cell(const goc::core::Cell* c) {
    if (!c || c->type != 0 || c->shape == 0xFF) return false;
    return c->shape <= 19 || c->shape == 54;
}

// Facing must point along the motion axis per the furniture-bank facing order
// (empirical contact sheet: f0=NW, f4=NE, f8=SE, f12=SW; screen +col=NE,
// +row=SE). QA: "cars are driving backwards".
bool facing_matches_motion(std::uint8_t facing, int dcol, int drow) {
    if (dcol > 0) return facing == 4;
    if (dcol < 0) return facing == 12;
    if (drow > 0) return facing == 8;
    if (drow < 0) return facing == 0;
    return true;   // no net motion this sample: any lane facing is fine
}

// ---- wide-road (avenue/boulevard) lane model, pinned INDEPENDENTLY of
// TrafficSystem (the Scene1
// anatomy probe):
//   avenue bands are 5-cell one-way half bands — vertical x%5 =
//   [8 kerb S | 54 S | 38 median | 54 N | 9 kerb N], horizontal y%5 =
//   [10 W | 54 W | 37 median | 54 E | 11 E]; corner shapes carry a
//   position-independent two-direction entry pair (Route_scanForTurn sets).
enum : std::uint8_t { kE = 1, kW = 2, kS = 4, kN = 8 };

// Band membership derived from the median shapes (38 = vertical-band median
// column, 37 = horizontal-band median row).
struct BandSets {
    std::vector<char> vcol, hrow;
};

BandSets derive_bands(const goc::core::CityGrid& g) {
    BandSets b;
    b.vcol.assign((g.fine_width() + 4) / 5, 0);
    b.hrow.assign((g.fine_height() + 4) / 5, 0);
    for (const auto& c : g.cells()) {
        if (c.type != 0) continue;
        if (c.shape == 38) b.vcol[c.fine_col / 5] = 1;
        if (c.shape == 37) b.hrow[c.fine_row / 5] = 1;
    }
    return b;
}

// (0x5F6880: the cell test 005F6880.txt:277-283 admits 54 and the
// medians, the merge rows :289-375): a street crosses an avenue band on its
// lane rows. A vertical band's 54 / 38 cells on y%5 == 4 also take W and on
// y%5 == 0 E (a row band's 54 / 37 on x%5 == 4 S, x%5 == 0 N), where the
// street's lane meets the band's entry edge. Avenue x avenue cells excluded.
std::uint8_t crossing_dirs(const goc::core::CityGrid& g, const goc::core::Cell* c,
                           const BandSets& b) {
    if (!c || c->type != 0) return 0;
    const int x = c->fine_col, y = c->fine_row;
    const bool v = b.vcol[static_cast<std::size_t>(x / 5)] != 0;
    const bool h = b.hrow[static_cast<std::size_t>(y / 5)] != 0;
    if (!v && !h) return 0;
    // Avenue x avenue (gaptraffic r18 re-stage): 0x5F6880's straight walk rejects only a missing or
    // built cell, code 20, 41 or >= 0x38 (005F6880.txt), so a leg along one band's lane
    // half runs over the crossing band's 54 / 37 / 38 cells in that half's flow: a row band's
    // y%5 0-1 W / 3-4 E, a column band's x%5 0-1 S / 3-4 N.
    if (v && h) {
        if (c->shape != 54 && c->shape != 37 && c->shape != 38) return 0;
        std::uint8_t d = 0;
        if (y % 5 <= 1) d |= kW;
        if (y % 5 >= 3) d |= kE;
        if (x % 5 <= 1) d |= kS;
        if (x % 5 >= 3) d |= kN;
        return d;
    }
    const auto road = [&](int cx, int cy) {
        if (cx < 0 || cy < 0) return false;
        const goc::core::Cell* e =
            g.at(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cy));
        return e && e->type == 0 && (e->shape <= 19 || e->shape == 54);
    };
    if (v && x % 5 >= 1 && x % 5 <= 3 && (c->shape == 54 || c->shape == 38)) {
        const int x0 = x - x % 5;
        if (y % 5 == 4 && road(x0 + 4, y)) return kW;
        if (y % 5 == 0 && road(x0, y)) return kE;
    }
    if (h && y % 5 >= 1 && y % 5 <= 3 && (c->shape == 54 || c->shape == 37)) {
        const int y0 = y - y % 5;
        if (x % 5 == 4 && road(x, y0)) return kS;
        if (x % 5 == 0 && road(x, y0 + 4)) return kN;
    }
    return 0;
}

// Legal ENTRY directions for a cell; 0 = ambient cars must never enter
// (medians 37/38/39 off the street crossings, kerb bulbs 20, alleys 41,
// pavements, built cells).
std::uint8_t entry_dirs(const goc::core::CityGrid& g, const goc::core::Cell* c,
                        const BandSets& b) {
    if (!c || c->type != 0) return 0;
    const std::uint8_t cross = crossing_dirs(g, c, b);
    switch (c->shape) {
        case 0: case 8: return kS;
        case 1: case 9: return kN;
        case 2: case 10: return kW;
        case 3: case 11: return kE;
        case 4: case 12: case 16: return kS | kE;
        case 5: case 13: case 17: return kN | kE;
        case 6: case 14: case 18: return kN | kW;
        case 7: case 15: case 19: return kS | kW;
        case 54: {
            std::uint8_t f = 0;
            if (b.vcol[c->fine_col / 5]) f |= (c->fine_col % 5 < 2) ? kS : kN;
            if (b.hrow[c->fine_row / 5]) f |= (c->fine_row % 5 < 2) ? kW : kE;
            return static_cast<std::uint8_t>(f | cross);
        }
        case 37: case 38: return cross;
        default: return 0;
    }
}

bool is_median(const goc::core::Cell* c) {
    return c && c->type == 0 &&
           (c->shape == 37 || c->shape == 38 || c->shape == 39);
}

// The retail mover's view of an entity (gaptraffic r12, the flip): the head node of the car on
// that entity (0x5F25F0 node 0), or null (not a traffic car / an empty list).
const goc::core::MoverNode* mover_head(const goc::core::TrafficSystem& ts, std::size_t entity) {
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        if (ts.car_entity(k) != entity) continue;
        const auto& m = ts.car_mover(k);
        return m.nodes.empty() ? nullptr : &m.nodes.front();
    }
    return nullptr;
}

// A VehicleScript.vs script plays (0x6121F0 case 1 -> 0x6138A0): the head node is kind 1. The
// script steps turn the heading (+0x4A) and set the facing bias (+0x4B) a step at a time, and a
// corner / PARK / PULL_OUT path cuts across cell sides and lane halves (the script's geometry).
bool scripted(const goc::core::MoverNode* h) { return h && h->kind == 1; }

// A lane leg (0x6121F0 case 0 / 4 -> 0x613350): the head node is kind 0 or 4.
bool on_leg(const goc::core::MoverNode* h) { return h && (h->kind == 0 || h->kind == 4); }

// A cell 0x5F6880's flood ray steps through (car_planner.cpp, 005F6880.txt: the ray stops only on
// a non-road cell, shape 20, 41 or >= 0x38): the medians 37-39 are passable to retail's planner.
bool planner_ray_cell(const goc::core::Cell* c) {
    return c && c->type == 0 && c->shape != 20 && c->shape != 41 && c->shape < 0x38;
}

}  // namespace

GOC_TEST(traffic_population_scales_with_road_net) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Straight directed lane cells drive the density target.
    std::size_t lanes = 0;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 0) continue;
        const std::uint8_t s = c.shape & 0x7F;
        if (s <= 3 || (s >= 8 && s <= 11)) ++lanes;
    }
    std::size_t stock = 0, ambient = 0, vans = 0;
    for (const auto& e : w->entities().all()) {
        // (sec. 3): the section-14 tag-12 vans drive the lanes too.
        // KIT1 (GOCS v109): a gang's authored van (sections 6-9, 0x4474A0) is a garage
        // vehicle, not road-net traffic (Scene1: 3 / 4 / 5 for g0..g2).
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 12 && e.gang < 0) ++vans;
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (e.gang >= 0) continue;   // gang garage cars: the driving system's
                                     // fleet, not road-net traffic agents
        if (e.source_section == goc::core::TrafficSystem::kPoliceSource)
            continue;   // raid-squad police fleet: squad-driven
                        // scenery, not ambient road traffic
        if (e.source_section == goc::core::TrafficSystem::kAmbientSource)
            ++ambient;
        else
            ++stock;
    }
    std::printf("  lanes=%zu stock=%zu ambient=%zu agents=%zu driving=%zu\n",
                lanes, stock, ambient, w->traffic().vehicle_count(),
                w->traffic().driving_count());
    // Baked stock = the s15 sedan + the section-14 typed-car pool (now wired
    // as source-14 entities; the ambient top-up counts them instead of
    // replacing them — 18_scenario_files §14).
    const std::size_t baked_s14 =
        w->scenario_extras().traffic.vehicles.size();
    // (0x450F80): the loader trims the lists to T = 111 (18 cars and
    // 21 vans dropped from the heads of the 70 / 80 parsed records).
    EXPECT_EQ(stock, 1u + baked_s14 - 18u);
    EXPECT_EQ(vans, w->scenario_extras().traffic.civilians.size() - 21u);
    EXPECT_EQ(ambient, 0u);        // 0x450F80 runs no top-up (sec. 8)
    EXPECT_EQ(stock + vans, 112u);   // Scene1: the s15 sedan, 52 cars, 59 vans (retail lists 111)
    EXPECT(ambient <= goc::core::TrafficSystem::kMaxCars);
    // r18 / r19 re-stage: the gang and police cars are on the mover's list too (0x663EF0).
    EXPECT_EQ(w->traffic().vehicle_count() - (w->traffic().gang_car_count() + w->traffic().police_car_count()), stock + ambient + vans);
    // Every AMBIENT car spawns on a straight lane cell = a driving agent;
    // baked cars may sit on junction/parking cells (parked agents).
    EXPECT(w->traffic().driving_count() >= ambient);
    EXPECT(w->traffic().driving_count() <= stock + ambient + vans + (w->traffic().gang_car_count() + w->traffic().police_car_count()));
    const std::size_t driving_at_load = w->traffic().driving_count();

    // The population stays pinned (despawn = recycle-in-place, no add/remove):
    // save/load validates entity counts positionally, so this must hold.
    const std::size_t entities_before = w->entities().all().size();
    w->debug_run_ticks(2000);
    EXPECT_EQ(w->entities().all().size(), entities_before);
    // r18 / r19 re-stage: the gang and police cars are on the mover's list too (0x663EF0).
    EXPECT_EQ(w->traffic().vehicle_count() - (w->traffic().gang_car_count() + w->traffic().police_car_count()), stock + ambient + vans);
    EXPECT_EQ(w->traffic().driving_count(), driving_at_load);
    // Diagnostic: a few cars per facing at t=2000 (deterministic seed — useful
    // for focusing --dump-frame captures on live traffic in each direction).
    int seen[16] = {};
    for (const auto& e : w->entities().all()) {
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (e.facing < 16 && seen[e.facing] < 3) {
            ++seen[e.facing];
            std::printf("  facing %2u car at (%u,%u) sprite %u\n", e.facing,
                        e.fine_col, e.fine_row, e.sprite_row);
        }
    }
}

GOC_TEST(traffic_ambient_cars_stay_on_lanes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Phase 1 — placement invariants across 2000 ticks: every ambient car is
    // always on a ROADWAY cell (never sidewalks/medians/lots/buildings),
    // sane subs, and a car on a lane leg (head node kind 0 / 4: 0x613350 sets
    // the heading to the leg's axis and sign, the bias is 0 off a script) has a
    // lane-legal facing. Re-pinned at the flip (gaptraffic r12): a car playing a
    // VehicleScript.vs script (kind-1 head, 0x6138A0) faces the script's heading
    // and bias steps (TURN / PARK / PULL_OUT), off the quartet by design.
    const BandSets bands = derive_bands(*w->grid());
    const goc::core::TrafficSystem& ts = w->traffic();
    std::size_t samples = 0, off_road = 0, bad_facing = 0, bad_sub = 0;
    std::size_t script_samples = 0;
    std::size_t moved = 0;
    std::vector<std::uint32_t> start;
    const auto& all = w->entities().all();
    for (const auto& e : all)
        start.push_back((static_cast<std::uint32_t>(e.fine_row) << 16) |
                        e.fine_col);
    for (int slice = 0; slice < 10; ++slice) {
        w->debug_run_ticks(200);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle) continue;
            if (e.gang >= 0) continue;   // garage cars park off the roadway
            if (!lane_stock(e)) continue;
            ++samples;
            const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
            if (!roadway_cell(c) && crossing_dirs(*w->grid(), c, bands) == 0) ++off_road;
            const goc::core::MoverNode* head = mover_head(ts, i);
            if (scripted(head)) ++script_samples;
            else if (!lane_legal_facing(e.facing)) ++bad_facing;
            if (e.sub_x < 0 || e.sub_x > 95 || e.sub_y < 0 || e.sub_y > 95)
                ++bad_sub;
            if (slice == 9) {
                const std::uint32_t key =
                    (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
                if (key != start[i]) ++moved;
            }
        }
    }
    std::printf("  samples=%zu (scripted %zu) off_road=%zu bad_facing=%zu bad_sub=%zu moved=%zu\n",
                samples, script_samples, off_road, bad_facing, bad_sub, moved);
    EXPECT(samples > 0u);
    EXPECT_EQ(off_road, 0u);
    EXPECT_EQ(bad_facing, 0u);
    EXPECT_EQ(bad_sub, 0u);
    EXPECT(moved > 0u);   // the fleet actually flows

    // Phase 2 — no backwards driving (QA regression): per-TICK world-px
    // displacement. A tick that moves a car along exactly ONE axis must carry
    // the facing of that axis+sign (empirical furniture facing order). Turn /
    // lane-converge ticks move both axes (heading step + cross-axis nudge)
    // and are skipped; steady lane driving after the warmup is pure-axis.
    // Re-pinned at the flip: only cars on a lane leg (0x613350 drives along the
    // head node's axis, facing = heading); a script (0x6138A0) may reverse
    // (PARK runs with the bias +0x4B = 8 over heading 12: facing 4 moving west).
    std::size_t pure = 0, backwards = 0;
    std::vector<std::int64_t> px(all.size(), 0), py(all.size(), 0);
    std::vector<std::uint8_t> pf(all.size(), 0xFF);
    auto world_px = [&](const goc::core::Entity& e, std::int64_t& x,
                        std::int64_t& y) {
        x = static_cast<std::int64_t>(e.fine_col) * 96 + e.sub_x;
        y = static_cast<std::int64_t>(e.fine_row) * 96 + e.sub_y;
    };
    for (std::size_t i = 0; i < all.size(); ++i) {
        world_px(all[i], px[i], py[i]);
        pf[i] = all[i].facing;
    }
    // 240 ticks of 150 vehicles for the old 60 of 500, the same coverage.
    for (int t = 0; t < 240; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle) continue;
            if (!lane_stock(e)) continue;
            std::int64_t x = 0, y = 0;
            world_px(e, x, y);
            const std::int64_t dx = x - px[i], dy = y - py[i];
            const bool turned = (e.facing != pf[i]);
            px[i] = x;
            py[i] = y;
            pf[i] = e.facing;
            // Turn ticks mix the old heading's motion with the new facing —
            // skip them (a REAL backwards bug keeps a constant wrong facing
            // over steady motion, which this still catches en masse). Edge
            // respawns teleport the car; skip those jumps too.
            if (turned) continue;
            if (std::abs(dx) + std::abs(dy) > 48) continue;
            if (!on_leg(mover_head(ts, i))) continue;
            // |d| >= 2 excludes the 1-px cross-axis lane nudge of a car that
            // is momentarily blocked (its heading axis contributes 0 then).
            if (std::abs(dx) >= 2 && dy == 0) {
                ++pure;
                if (!facing_matches_motion(e.facing, dx > 0 ? 1 : -1, 0))
                    ++backwards;
            } else if (std::abs(dy) >= 2 && dx == 0) {
                ++pure;
                if (!facing_matches_motion(e.facing, 0, dy > 0 ? 1 : -1))
                    ++backwards;
            }
        }
    }
    std::printf("  pure-axis tick samples=%zu backwards=%zu\n", pure, backwards);
    EXPECT(pure > 1000u);        // the check has real coverage
    EXPECT_EQ(backwards, 0u);    // sprite points along the motion, always
}

GOC_TEST(traffic_wide_roads_hold_lanes_and_medians) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    const BandSets bands = derive_bands(*grid);
    // Scene1 carries the stock 4+4 avenue lattice; the invariant needs it.
    std::size_t vbands = 0, hbands = 0;
    for (char v : bands.vcol) vbands += v ? 1u : 0u;
    for (char h : bands.hrow) hbands += h ? 1u : 0u;
    EXPECT_EQ(vbands, 4u);
    EXPECT_EQ(hbands, 4u);

    // Boulevard-following invariant: EVERY tick over 2200 ticks, EVERY
    // driving neutral tag-13 car sits on a whitelisted roadway cell — zero
    // median cells (37/38/39: the grass/lamp strips), zero kerb bulbs /
    // alleys / pavements / built cells ("cars on footpaths"). Baked cars
    // parked off-road at load are exempt scenery, but once a car has been
    // seen ON the roadway it may never leave it. On one-way band-half 54
    // cells the facing must match the half's flow (direction adherence:
    // west half of a vertical avenue drives south = facing 8, east half
    // north = 0; north half of a horizontal one west = 12, south east = 4).
    // Re-pinned at the flip (gaptraffic r12): a median / off-roadway sample is
    // retail's when the car plays a script (kind-1 head: 0x6138A0's corner path
    // cuts across the cell side) or drives a lane leg (kind 0 / 4) over a cell
    // 0x5F6880's flood ray passes (a non-road cell, shape 20, 41 or >= 0x38 ends
    // the ray; the medians 37-39 do not). Only an unexplained sample fails.
    const goc::core::TrafficSystem& ts = w->traffic();
    std::size_t samples = 0, escaped = 0, on_median = 0;
    std::size_t escaped_unexplained = 0, median_unexplained = 0;
    std::size_t on_54 = 0, bad_54_facing = 0;
    std::set<std::uint32_t> band54_cells;   // distinct through-lane cells used
    const auto& all = w->entities().all();
    std::vector<char> was_driving(all.size(), 0);
    for (int t = 0; t < 2200; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
                continue;
            if (e.gang >= 0) continue;   // garage cars: the driving system's
            const goc::core::Cell* c = grid->at(e.fine_col, e.fine_row);
            const bool ambient = lane_stock(e);
            if (!roadway_cell(c) && crossing_dirs(*grid, c, bands) == 0) {
                const goc::core::MoverNode* head = mover_head(ts, i);
                const bool retail_path = scripted(head) || (on_leg(head) && planner_ray_cell(c));
                if (is_median(c)) {
                    ++on_median;
                    if (!retail_path) ++median_unexplained;
                }
                if (ambient || was_driving[i]) {
                    ++escaped;
                    if (!retail_path) {
                        if (escaped_unexplained < 4 && c)
                            std::printf("  UNEXPLAINED off-roadway (%u,%u) shape %u head kind %d\n", e.fine_col,
                                        e.fine_row, c->shape, head ? head->kind : -1);
                        ++escaped_unexplained;
                    }
                }
                continue;
            }
            was_driving[i] = 1;
            ++samples;
            if (c->shape == 54) {
                ++on_54;
                const std::uint8_t f = entry_dirs(*grid, c, bands);
                std::uint8_t expect_facing = 0xFF;
                if (f == kS) expect_facing = 8;
                else if (f == kN) expect_facing = 0;
                else if (f == kW) expect_facing = 12;
                else if (f == kE) expect_facing = 4;
                if (expect_facing != 0xFF && e.facing != expect_facing)
                    ++bad_54_facing;
                band54_cells.insert(
                    (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col);
            }
        }
    }
    std::printf("  samples=%zu escaped=%zu (unexplained %zu) on_median=%zu (unexplained %zu) on_54=%zu "
                "(distinct cells %zu) bad_54_facing=%zu\n",
                samples, escaped, escaped_unexplained, on_median, median_unexplained, on_54,
                band54_cells.size(), bad_54_facing);
    // Deterministic QA dump: a few in-band cars at t=2200 with the numbers
    // that pin lane discipline (cell, cross-axis offset within the band,
    // sub point, facing) — cross-checkable against --dump-frame shots.
    int shown = 0;
    for (const auto& e : all) {
        if (shown >= 6) break;
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
            continue;
        if (e.gang >= 0) continue;
        const goc::core::Cell* c = grid->at(e.fine_col, e.fine_row);
        if (!roadway_cell(c)) continue;
        const bool v = bands.vcol[e.fine_col / 5] != 0;
        const bool h = bands.hrow[e.fine_row / 5] != 0;
        if (!v && !h) continue;
        std::printf("  band car at (%u,%u) shape %u %s%%5=%u sub=(%d,%d) "
                    "facing %u\n",
                    e.fine_col, e.fine_row, c->shape, v ? "x" : "y",
                    v ? e.fine_col % 5 : e.fine_row % 5, e.sub_x, e.sub_y,
                    e.facing);
        ++shown;
    }
    EXPECT(samples > 100000u);        // real coverage
    EXPECT_EQ(median_unexplained, 0u);    // on a strip only by a script or a 0x5F6880 leg
    EXPECT_EQ(escaped_unexplained, 0u);   // off the roadway only by a script or a 0x5F6880 leg
    EXPECT_EQ(bad_54_facing, 0u);     // one-way through lanes: flow only
    EXPECT(on_54 > 2000u);            // avenues actually carry traffic
    EXPECT(band54_cells.size() > 100u);   // spread across the bands
}

GOC_TEST(traffic_cell_entries_lane_legal) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    const BandSets bands = derive_bands(*grid);

    // Every single-cell step of every neutral tag-13 car must enter the new
    // cell along one of its legal entry directions (the scanForTurn table +
    // band flow) — this covers junction-turn legality on wide crossings
    // (corners 12..15 only along their pair), one-way adherence on lanes AND
    // 54 through lanes, and proves medians/pavements are never entered
    // (their entry mask is 0). Edge-respawn teleports (multi-cell jumps) are
    // skipped.
    const auto& all = w->entities().all();
    std::vector<std::uint32_t> prev(all.size(), 0xFFFFFFFFu);
    auto key_of = [](const goc::core::Entity& e) {
        return (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
    };
    for (std::size_t i = 0; i < all.size(); ++i) prev[i] = key_of(all[i]);
    // Re-pinned at the flip (gaptraffic r12): an entry off the table is retail's
    // when the car plays a script (kind-1 head: 0x5F31E0's corner node, the
    // script's curve cuts into the next cell across its side) or drives a lane
    // leg (kind 0 / 4) into a cell 0x5F6880's flood ray passes (the planner lays
    // legs across the avenue medians 0x25-0x27). Only an unexplained entry fails.
    const goc::core::TrafficSystem& ts = w->traffic();
    std::size_t steps = 0, illegal = 0, illegal_unexplained = 0;
    std::size_t corner_entries = 0, blvd_corner_entries = 0, entries_54 = 0;
    // 150 vehicles over 8000 ticks for the old 500 over 2200.
    for (int t = 0; t < 8000; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle ||
                (e.raw_tag != 13 && e.raw_tag != 12))
                continue;
            if (e.gang >= 0) continue;
            const std::uint32_t k = key_of(e);
            const std::uint32_t p = prev[i];
            prev[i] = k;
            if (p == 0xFFFFFFFFu || k == p) continue;
            const int pc = static_cast<int>(p & 0xFFFF);
            const int pr = static_cast<int>(p >> 16);
            const int dc = static_cast<int>(e.fine_col) - pc;
            const int dr = static_cast<int>(e.fine_row) - pr;
            if (std::abs(dc) + std::abs(dr) != 1) continue;   // respawn jump
            ++steps;
            const goc::core::Cell* c = grid->at(e.fine_col, e.fine_row);
            const std::uint8_t legal = entry_dirs(*grid, c, bands);
            const std::uint8_t bit = dc > 0   ? kE
                                     : dc < 0 ? kW
                                     : dr > 0 ? kS
                                              : kN;
            if (!(legal & bit)) {
                const goc::core::MoverNode* head = mover_head(ts, i);
                const bool retail_path = scripted(head) || (on_leg(head) && planner_ray_cell(c));
                if (!retail_path) {
                    if (illegal_unexplained < 5 && c)
                        std::printf("  UNEXPLAINED entry (%d,%d)->(%u,%u) shape %u "
                                    "dir %u head kind %d\n",
                                    pc, pr, e.fine_col, e.fine_row, c->shape, bit, head ? head->kind : -1);
                    ++illegal_unexplained;
                }
                ++illegal;
            }
            if (c && c->type == 0) {
                if (c->shape >= 12 && c->shape <= 15) ++blvd_corner_entries;
                else if (c->shape >= 4 && c->shape <= 7) ++corner_entries;
                else if (c->shape == 54) ++entries_54;
            }
        }
    }
    std::printf("  steps=%zu illegal=%zu (unexplained %zu) corner=%zu blvd_corner=%zu "
                "on54=%zu\n",
                steps, illegal, illegal_unexplained, corner_entries, blvd_corner_entries,
                entries_54);
    // ~150 vehicles crossing a 96-px cell every ~32 ticks over 8000 ticks.
    EXPECT(steps > 20000u);
    EXPECT_EQ(illegal_unexplained, 0u);
    // Coverage guards: minor-junction turns, WIDE-crossing turns (boulevard
    // corners 12..15), and through-lane driving all actually exercised.
    EXPECT(corner_entries > 1000u);
    EXPECT(blvd_corner_entries > 200u);
    EXPECT(entries_54 > 1000u);
}

// Carriageway-half discipline (the "cars drive on the sidewalk" QA report):
// the section-11 walk-quadrant plane (city+0x1220, u8[94][2][2], 1 = raised
// pavement quadrant) encodes which HALF of every lane cell is kerb/pavement
// art vs asphalt — e.g. shape 0 (southbound column) = [1,1,0,0]: subX<48 is
// the pavement strip, subX>=48 the carriageway. A correctly driven car may
// NEVER have its anchor (sub_x, sub_y) inside a pavement quadrant of a
// directed lane / kerb lane / junction corner cell — through corners the
// original follows the inserted turn nodes around the inside-kerb quadrant
// (Route_insertTurnNodes 0x5F31E0), and its lane offsets are tickScale-
// scaled like every other per-tick distance. Bridge
// ramps 16..19 are excluded (their plane marks the raised DECK, which is
// shared road+walk surface). Checked at 1X (world loop) and 10X (standalone
// TrafficSystem at tick_scale 10 — the user report was at 10X).
namespace {

std::size_t pavement_violations(const goc::core::CityGrid& grid,
                                const std::array<std::uint8_t, 376>& plane,
                                const goc::core::EntityStore& entities,
                                std::size_t* samples, std::size_t* corner_bucket,
                                bool print_first,
                                const goc::core::TrafficSystem* ts = nullptr,
                                std::size_t* unexplained = nullptr) {
    std::size_t bad = 0;
    std::size_t idx = static_cast<std::size_t>(-1);
    for (const auto& e : entities.all()) {
        ++idx;
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
            continue;
        if (e.gang >= 0) continue;
        const goc::core::Cell* c = grid.at(e.fine_col, e.fine_row);
        if (!c || c->type != 0) continue;
        if (c->shape > 15) continue;   // 16..19 bridge ramps / 54 all-road
        if (samples) ++*samples;
        const int q = 2 * (e.sub_x >= 48 ? 1 : 0) + (e.sub_y >= 48 ? 1 : 0);
        if (plane[4u * c->shape + static_cast<unsigned>(q)] == 0) continue;
        ++bad;
        if (ts && unexplained) {
            // The 10X re-pin (gaptraffic r12): retail's when a script plays (kind-1 head)
            // or the car rides a lane leg one cell off the leg's line: 0x611300
            // 0x6121F0 run 0x617490 on +8 / +9 whatever the head's kind, so with a
            // parked-on next cell a 10X budget (rate x city+0x16D8) shoves a mid-turn car to
            // the cell edge and over; 0x6138A0's end then sets only the cross SUB from the
            // next kind-0 node, and 0x613350 compares only the leg axis until the node.
            const goc::core::MoverNode* h = mover_head(*ts, idx);
            const bool off_line = on_leg(h) && (h->dx != 0 ? e.fine_row != h->pos.row
                                                           : e.fine_col != h->pos.col);
            if (!scripted(h) && !off_line) ++*unexplained;
        }
        if (corner_bucket && c->shape >= 4 && (c->shape & 0x7F) != 8 &&
            (c->shape & 0x7F) != 9 && (c->shape & 0x7F) != 10 &&
            (c->shape & 0x7F) != 11)
            ++*corner_bucket;
        if (print_first && bad <= 4)
            std::printf("  PAVEMENT car id=%08X at (%u,%u) shape %u "
                        "sub=(%d,%d) facing %u\n",
                        e.id, e.fine_col, e.fine_row, c->shape, e.sub_x,
                        e.sub_y, e.facing);
    }
    return bad;
}

}  // namespace

GOC_TEST(traffic_cars_ride_the_carriageway_half) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->scenario_extras().quadrants_ok);
    if (!w->scenario_extras().quadrants_ok) return;
    const auto& plane = w->scenario_extras().quadrants;

    // 1X: the full world loop (turns at minor corners, boulevard corners,
    // band crossings all happen within 2400 ticks).
    std::size_t samples = 0, corner = 0, bad_1x = 0;
    for (int t = 0; t < 2400; ++t) {
        w->debug_run_ticks(1);
        bad_1x += pavement_violations(*w->grid(), plane, w->entities(),
                                      &samples, &corner, bad_1x == 0);
    }
    std::printf("  1X: samples=%zu violations=%zu (corner-cell %zu)\n",
                samples, bad_1x, corner);

    // 10X: fast-forward is where the old 1px-per-TICK cross-axis nudge left
    // cars riding the pavement half for a dozen cells after every turn.
    // Re-pinned at the flip (gaptraffic r12): at 10X retail's own mover shoves a
    // turning car across a cell edge (0x617490 on a parked-on next cell) and
    // resumes the leg one cell off its line; only an unexplained sample fails.
    auto w10 = load_world("Scene1");
    EXPECT(w10.has_value());
    if (!w10) return;
    auto& store = const_cast<goc::core::EntityStore&>(w10->entities());
    goc::core::TrafficSystem ts;
    ts.bind(store, *w10->grid());
    goc::core::DefaultRng rng(1234);
    std::size_t samples10 = 0, corner10 = 0, bad_10x = 0, unexplained10 = 0;
    for (int t = 0; t < 240; ++t) {
        ts.tick(store, rng, 10);
        bad_10x += pavement_violations(*w10->grid(), plane, w10->entities(),
                                       &samples10, &corner10, bad_10x == 0, &ts, &unexplained10);
    }
    std::printf("  10X: samples=%zu violations=%zu (corner-cell %zu, unexplained %zu)\n",
                samples10, bad_10x, corner10, unexplained10);

    EXPECT(samples > 100000u);
    EXPECT(samples10 > 10000u);
    EXPECT_EQ(bad_1x, 0u);
    EXPECT_EQ(unexplained10, 0u);
}

GOC_TEST(traffic_deterministic_with_seeded_rng) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto a = load_world("Scene1");
    auto b = load_world("Scene1");
    EXPECT(a.has_value() && b.has_value());
    if (!a || !b) return;

    a->debug_run_ticks(600);
    b->debug_run_ticks(600);
    const auto& ea = a->entities().all();
    const auto& eb = b->entities().all();
    EXPECT_EQ(ea.size(), eb.size());
    std::size_t mismatches = 0, cars = 0;
    for (std::size_t i = 0; i < ea.size() && i < eb.size(); ++i) {
        if (ea[i].kind != goc::core::EntityKind::Vehicle) continue;
        if (ea[i].raw_tag != 13) continue;
        ++cars;
        if (ea[i].fine_col != eb[i].fine_col || ea[i].fine_row != eb[i].fine_row ||
            ea[i].sub_x != eb[i].sub_x || ea[i].sub_y != eb[i].sub_y ||
            ea[i].facing != eb[i].facing)
            ++mismatches;
    }
    std::printf("  cars=%zu mismatches=%zu after 600 ticks\n", cars, mismatches);
    EXPECT(cars > 20u);
    EXPECT_EQ(mismatches, 0u);   // same seed -> identical traffic
}
