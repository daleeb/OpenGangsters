// Pedestrian/vehicle road-crossing interaction.
//
// Retail adjudication (gangsters.exe, IDA decompile — movement.cpp carries
// the full citation block): PEDESTRIANS WAIT FOR CARS, cars never brake for
// big-family persons. The Walk goal executor (0x5D2740 case 2) gates every
// pavement->roadway quadrant-boundary crossing on the approach scan
// 0x5DC8C0 (own cell + up to 7 along the crossing axis, testing the
// per-direction vehicle-approach counters cell+44 bits 8..23 that every
// driving vehicle projects 5 cells ahead — 9 near junctions — via
// 0x6144D0/0x6145C0); a hit pushes a 16-tick Stop goal and the step is not
// applied. The recode port holds at the kerb under the same geometry and
// re-probes every heavy tick; the car-side last-metre hold and the
// footprint backstop are recode extensions so the sprites can never
// overlap (retail tolerated brief overlaps in the races its heuristic
// missed).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/movement.h"
#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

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

// A straight street segment on stock Scene1 geometry: a SOUTHBOUND shape-0
// column C running junction-free for rows [R-8, R+4] (the approach track
// for both the near and the far-control car), with the NORTHBOUND shape-1
// cell right of the crossing row R (the northbound column interleaves
// corner cells at block mouths, so only the crossing row itself needs the
// plain lane). Diagnoses run lengths when nothing matches.
bool find_street_pair(const goc::core::CityGrid& g, int& out_c, int& out_r) {
    const int w = static_cast<int>(g.fine_width());
    const int h = static_cast<int>(g.fine_height());
    auto sh = [&](int c, int r) -> int {
        if (c < 0 || r < 0 || c >= w || r >= h) return -1;
        const goc::core::Cell* x = g.at(static_cast<std::uint32_t>(c),
                                        static_cast<std::uint32_t>(r));
        return (x && x->type == 0) ? x->shape : -1;
    };
    int best_run = 0;
    for (int c = 1; c + 1 < w; ++c) {
        int run = 0;
        for (int r = 0; r < h; ++r) {
            run = (sh(c, r) == 0) ? run + 1 : 0;
            if (run > best_run) best_run = run;
            if (run < 13) continue;
            // run covers [r-12, r]; crossing row = r - 4 (8 clear above,
            // 4 below); the northbound lane cell must sit beside it.
            const int cross_r = r - 4;
            if (sh(c + 1, cross_r) == 1) {
                out_c = c;
                out_r = cross_r;
                return true;
            }
        }
    }
    std::printf("  (street finder: longest shape-0 run=%d)\n", best_run);
    return false;
}

// Park every ambient traffic agent by dropping its entity onto a non-road
// cell far away (anchor() marks it parked; it stops moving and sweeping).
void quiesce_ambient_traffic(goc::core::World& w) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const auto& grid = *w.grid();
    // A built cell is never drivable.
    int bc = -1, br = -1;
    for (const goc::core::Cell& c : grid.cells())
        if (c.type != 0) { bc = c.fine_col; br = c.fine_row; break; }
    if (bc < 0) return;
    for (auto& e : all) {
        if (e.kind != goc::core::EntityKind::Vehicle ||
            (e.raw_tag != 13 && e.raw_tag != 12))   // The tag-12 vans drive too
            continue;
        e.fine_col = static_cast<std::uint16_t>(bc);
        e.fine_row = static_cast<std::uint16_t>(br);
        e.sub_x = 48;
        e.sub_y = 48;
    }
}

}  // namespace

// Unit-level pin of the retail kerb-wait: a pedestrian about to cross a
// two-lane street HOLDS at the kerb line (the pavement->asphalt quadrant
// boundary) while a car's approach claims its crossing line (0x5DC8C0 on
// the +0x2C counters), resumes the moment they clear, and completes the
// crossing; claims off its line never cause a hold.
GOC_TEST(crossing_ped_holds_at_kerb_for_approaching_car) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& grid = *w->grid();
    auto& mv = w->movement();
    auto& tf = w->traffic_mutable();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    int C = -1, R = -1;
    EXPECT(find_street_pair(grid, C, R));
    if (C < 0) return;
    quiesce_ambient_traffic(*w);

    // Test walker on the kerb half (west, walkable quadrant of shape 0) —
    // goal: cross east over both lanes.
    goc::core::Entity probe;
    probe.id = 0xFFF0C001u;
    probe.kind = goc::core::EntityKind::Person;
    probe.fine_col = static_cast<std::uint16_t>(C);
    probe.fine_row = static_cast<std::uint16_t>(R);
    probe.sub_x = 40;
    probe.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(probe);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);

    // Re-pinned at the flip (gaptraffic r12): the retail mover keeps the
    // approach in the cells' +0x2C claim counters (0x6144D0 over each car's
    // lookahead), and 0x5DC8C0 reads them along the walker's step: the own
    // cell first, then up to 7 ahead. A teleported entity no longer carries a
    // car (the retail world drives the mover's own position), so the claims a
    // southbound car lays stand in for it. The traffic is not ticked here:
    // every counter is cleared and only ours are set. E/W scan masks: sy <= 47
    // byte 1 (0xFF00), else byte 2 (0xFF0000); one counter in each.
    goc::core::TrafficMoverWorld* rw = tf.retail_mover_world_mutable();
    EXPECT(rw != nullptr);
    if (!rw) return;
    auto& cw = rw->claims_mutable();
    std::fill(cw.begin(), cw.end(), 0u);
    const std::size_t fw = grid.fine_width();
    const auto claim = [&](int c, int r) -> std::uint32_t& {
        return cw[static_cast<std::size_t>(r) * fw + static_cast<std::size_t>(c)];
    };

    goc::core::Msvc1998Rng rng(11u);
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());

    // Cross east to the far (northbound) lane cell — a 1-cell straight-east
    // leg, so the BFS cannot route around and the walker MUST take the kerb
    // line into the southbound drive half.
    const int dest_c = C + 1, dest_r = R;
    EXPECT(mv.walkable(dest_c, dest_r));
    EXPECT(mv.order_goto(pi, dest_c, dest_r));

    // Phase 1: the crossing line claimed (the walker's own cell) for 120 ticks:
    // the walker holds on the kerb half and never steps into the lane.
    claim(C, R) = 0x10100u;
    int held_ticks = 0;
    bool stepped_in = false;
    for (int t = 0; t < 120; ++t) {
        mv.tick(store, rng, 1);
        const auto& ped = all[pi];
        if (ped.fine_col == C && ped.sub_x < 48 && ped.action == 2) ++held_ticks;
        if (ped.fine_col != C || ped.sub_x >= 48) stepped_in = true;
    }
    // Phase 2: the claims cleared (the car has passed): the walker resumes and
    // completes the crossing.
    claim(C, R) = 0u;
    bool crossed = false;
    for (int t = 0; t < 900 && !crossed; ++t) {
        mv.tick(store, rng, 1);
        if (mv.goto_arrived(pi)) crossed = true;
    }
    std::printf("  held=%d ticks, steppedIn=%d, crossed=%d\n", held_ticks,
                stepped_in ? 1 : 0, crossed ? 1 : 0);
    EXPECT(held_ticks > 60);   // the kerb wait holds while the line is claimed
    EXPECT(!stepped_in);       // never into the lane while it is claimed
    EXPECT(crossed);           // resumed and completed (no deadlock)

    // Control: claims OFF the walker's line (3 cells upstream on the same
    // column, where a southbound car is before its lookahead reaches the
    // crossing cell) never hold: 0x5DC8C0 scans only along the step.
    all[pi].fine_col = static_cast<std::uint16_t>(C);
    all[pi].fine_row = static_cast<std::uint16_t>(R);
    all[pi].sub_x = 40;
    all[pi].sub_y = 48;
    claim(C, R - 3) = 0xFFFF00u;
    EXPECT(mv.order_goto(pi, dest_c, dest_r));
    bool held_any = false;
    for (int t = 0; t < 40; ++t) {
        mv.tick(store, rng, 1);
        const auto& ped = all[pi];
        if (t > 4 && ped.fine_col == C && ped.sub_x < 48 &&
            ped.action == 2 /* stand = held */)
            held_any = true;
    }
    std::printf("  off-line control: heldAny=%d, ped sub_x=%d col=%u\n",
                held_any ? 1 : 0, all[pi].sub_x, all[pi].fine_col);
    EXPECT(!held_any);
    mv.cancel_goto(pi);
}


// 0x5D2740 case 5 (the flee) runs no kerb scan: only the walk goal (case 2) calls
// 0x405083 -> 0x5DC8C0. A fleeing man (goal 5) crosses a line whose +0x2C counters are set, where
// the same walk without the flee holds at the kerb (gaptraffic r15).
GOC_TEST(crossing_flee_runs_no_kerb_scan_0x5D2740) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool flee : {false, true}) {
        auto w = load_world("Scene1");
        EXPECT(w.has_value());
        if (!w) return;
        const auto& grid = *w->grid();
        auto& mv = w->movement();
        auto& tf = w->traffic_mutable();
        int C = -1, R = -1;
        EXPECT(find_street_pair(grid, C, R));
        if (C < 0) return;
        quiesce_ambient_traffic(*w);
        goc::core::Entity probe;
        probe.id = 0xFFF0C002u;
        probe.kind = goc::core::EntityKind::Person;
        probe.fine_col = static_cast<std::uint16_t>(C);
        probe.fine_row = static_cast<std::uint16_t>(R);
        probe.sub_x = 40;
        probe.sub_y = 48;
        auto& store = const_cast<goc::core::EntityStore&>(w->entities());
        store.add(probe);
        const std::size_t pi = store.size() - 1;
        mv.ensure_agent(pi);
        mv.set_controlled(pi, true);
        goc::core::TrafficMoverWorld* rw = tf.retail_mover_world_mutable();
        EXPECT(rw != nullptr);
        if (!rw) return;
        auto& cw = rw->claims_mutable();
        std::fill(cw.begin(), cw.end(), 0u);
        cw[static_cast<std::size_t>(R) * grid.fine_width() + static_cast<std::size_t>(C)] = 0x10100u;
        EXPECT(mv.order_goto(pi, C + 1, R));
        if (flee) store.all_mutable()[pi].flee_from1 = 1;   // goal 5 (any threat; the gate reads the goal)
        goc::core::Msvc1998Rng rng(11u);
        bool crossed_half = false;
        for (int t = 0; t < 120; ++t) {
            mv.tick(store, rng, 1);
            const auto& ped = store.all()[pi];
            if (ped.fine_col != C || ped.sub_x >= 48) crossed_half = true;
        }
        std::printf("  flee %d: stepped into the claimed lane %d\n", flee ? 1 : 0, crossed_half ? 1 : 0);
        EXPECT_EQ(crossed_half, flee);
    }
}
