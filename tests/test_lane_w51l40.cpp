// W51L40 pins (street_movement-7 / street_movement-8 items..).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <initializer_list>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/car_planner.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"
#include "core/move/traffic.h"
#include "core/rng/rng.h"
#include "test_framework.h"

namespace {

using goc::core::Cell;
using goc::core::CellClass;
using goc::core::CityGrid;
using goc::core::CivilianDirector;
using goc::core::EntityStore;
using goc::core::MovementSystem;

// Counts every draw of a stream; an optional script feeds the first draws once armed.
struct CountingRng : goc::core::IRng {
    goc::core::Msvc1998Rng inner;
    std::uint64_t draws = 0;
    bool armed = false;
    std::deque<std::uint32_t> script;
    std::uint64_t scripted_used = 0;
    explicit CountingRng(std::uint32_t seed) : inner(seed) {}
    std::uint32_t next_u32() override {
        ++draws;
        if (armed && !script.empty()) {
            const std::uint32_t v = script.front();
            script.pop_front();
            ++scripted_used;
            return v;
        }
        return inner.next_u32();
    }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

// A bw x bh block street grid in the stock pattern (as test_lane_m3b's m3b_streets, but the road
// cells carry attr 3: pavement + road net): x%5 == 4 southbound (0), x%5 == 0 northbound (1),
// y%5 == 4 westbound (2), y%5 == 0 eastbound (3), corners 4..7, block interiors forecourt 60.
CityGrid town(std::uint32_t bw, std::uint32_t bh) {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
        const std::uint32_t bc = blk % bw, br = blk / bw;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            const int mx = c.fine_col % 5, my = c.fine_row % 5;
            const bool vx = mx == 0 || mx == 4, hy = my == 0 || my == 4;
            if (vx && hy) c.shape = static_cast<std::uint8_t>(mx == 4 ? (my == 0 ? 4 : 7) : (my == 0 ? 5 : 6));
            else if (vx) c.shape = static_cast<std::uint8_t>(mx == 4 ? 0 : 1);
            else if (hy) c.shape = static_cast<std::uint8_t>(my == 4 ? 2 : 3);
            else c.shape = 60;
            c.attr = c.shape == 60 ? 0 : 3;
            c.levels = {1};
            c.level_lifts = {0};
            c.land_value = 0;   // no land-value stop rolls: the draw counts stay exact
            cells.push_back(c);
        }
    }
    return CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
}

// A building of `type` at (x, y) (template 0: a door on every side, template 56: none).
Cell* put(CityGrid& g, int x, int y, std::uint8_t type, std::uint16_t word = 0) {
    Cell* c = g.at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    c->type = type;
    c->shape = 0xFF;
    c->attr = 0;
    c->word_0c = word;
    return c;
}

constexpr std::uint32_t kProbe = 65536;   // the hang probe

}  // namespace

// / 0x606840: the window (vt+0x88) & 0x4C0 and the works state (vt+0xC8) refuse a
// sample; the shut-booked-only 0x200 and a closed-weeks count (+0x34, never read) do not.
GOC_TEST(w51l40_errand_pick_reads_window_0x4C0_and_works_0x606840) {
    CityGrid g = town(20, 20);   // 100 x 100 fine cells
    Cell* b = put(g, 51, 53, 3);
    MovementSystem mv;
    mv.set_grid(&g);
    EntityStore es;
    CivilianDirector cd;
    cd.bind(es, g, mv);
    const auto pick = [&](std::uint32_t seed, int& dc, int& dr) {
        goc::core::Msvc1998Rng rng(seed);
        return cd.pick_destination(10, 10, mv, rng, dc, dr);
    };
    int dc = -1, dr = -1;
    EXPECT(pick(3, dc, dr));
    EXPECT(dc == 51 && dr == 53);
    for (const std::uint16_t flags : std::initializer_list<std::uint16_t>{0x40, 0x400, 0x80}) {
        b->order_flags = flags;
        EXPECT(!pick(3, dc, dr));   // GUARD: no acceptable cell (retail would hang)
    }
    b->order_flags = 0;
    for (std::uint8_t works = 1; works <= 4; ++works) {
        b->works_state = works;
        EXPECT(!pick(3, dc, dr));
    }
    b->works_state = 0;
    b->order_flags = 0x200;   // sale booking alone: retail's mask is 0x4C0
    EXPECT(pick(3, dc, dr));
    b->order_flags = 0;
    b->closed_weeks = 4;      // +0x34 is not read
    EXPECT(pick(3, dc, dr));
    EXPECT(dc == 51 && dr == 53);
}

// A part (cls BusinessB with a master) answers the window and the works
// state with its MASTER's: a part whose master carries 0x40 is refused, a part whose own word
// carries 0x40 while the master's is clean is accepted.
GOC_TEST(w51l40_errand_pick_forwards_a_part_to_its_master_0x606840) {
    CityGrid g = town(20, 20);
    Cell* part = put(g, 51, 53, 3);
    part->cls = CellClass::BusinessB;
    part->master_col = 53;
    part->master_row = 53;
    // The master has no door (template 56), so only the part's own door makes a sample pass.
    Cell* master = put(g, 53, 53, 3, 56);
    MovementSystem mv;
    mv.set_grid(&g);
    EntityStore es;
    CivilianDirector cd;
    cd.bind(es, g, mv);
    int dc = -1, dr = -1;
    goc::core::Msvc1998Rng r1(5);
    EXPECT(cd.pick_destination(10, 10, mv, r1, dc, dr));
    EXPECT(dc == 51 && dr == 53);
    master->order_flags = 0x40;
    goc::core::Msvc1998Rng r2(5);
    EXPECT(!cd.pick_destination(10, 10, mv, r2, dc, dr));
    master->order_flags = 0;
    part->order_flags = 0x40;   // the part's own word is never read
    goc::core::Msvc1998Rng r3(5);
    EXPECT(cd.pick_destination(10, 10, mv, r3, dc, dr));
    EXPECT(dc == 51 && dr == 53);
}

// No 6,400-sample cap. A seed whose first sample on the one acceptable cell lies beyond
// the old cap still finds it; with none acceptable the hang guard gives up after exactly the
// probe's draws (the roll, then 65,536 samples of two draws).
GOC_TEST(w51l40_pickers_uncapped_and_hang_guard_0x606840) {
    CityGrid g = town(20, 20);
    put(g, 51, 53, 3);
    MovementSystem mv;
    mv.set_grid(&g);
    EntityStore es;
    CivilianDirector cd;
    cd.bind(es, g, mv);
    bool found_late = false;
    for (std::uint32_t seed = 1; seed < 40 && !found_late; ++seed) {
        // Twin: the index of the first sample on the cell.
        goc::core::Msvc1998Rng twin(seed);
        (void)twin.next_u32();   // the threshold roll
        std::uint32_t n0 = 0;
        for (;; ++n0) {
            const std::uint32_t x = twin.next_u32() % 100u, y = twin.next_u32() % 100u;
            if (x == 51 && y == 53) break;
            if (n0 > 200000) break;
        }
        if (n0 <= 6400 || n0 > 20000) continue;
        CountingRng rng(seed);
        int dc = -1, dr = -1;
        EXPECT(cd.pick_destination(10, 10, mv, rng, dc, dr));
        EXPECT(dc == 51 && dr == 53);
        EXPECT(rng.draws > 2ull * 6400);
        found_late = true;
    }
    EXPECT(found_late);
    // No acceptable cell: false after exactly 1 + 2 * kProbe draws.
    CityGrid empty = town(20, 20);
    MovementSystem mv2;
    mv2.set_grid(&empty);
    CivilianDirector cd2;
    cd2.bind(es, empty, mv2);
    CountingRng rng(9);
    int dc = -1, dr = -1;
    EXPECT(!cd2.pick_destination(10, 10, mv2, rng, dc, dr));
    EXPECT_EQ(rng.draws, 1ull + 2ull * kProbe);
    CountingRng rh(9), rd(9);
    EXPECT(!cd2.pick_home(mv2, rh, 9, dc, dr));
    EXPECT_EQ(rh.draws, 1ull + 2ull * kProbe);
    EXPECT(!cd2.pick_redistribute(mv2, rd, dc, dr));
    EXPECT_EQ(rd.draws, 1ull + 2ull * kProbe);
}

// / 0x606FF0 L18: the sample counter is a BYTE. With the first acceptance at sample 300 the
// byte reads 45 afterwards and sampling goes on until it reads 100 again (total 356: samples
// 0..355), where an int counter stops at once. A twin of the retail loop counts the draws.
GOC_TEST(w51l40_home_pick_byte_counter_0x606FF0) {
    CityGrid g = town(20, 20);
    put(g, 51, 53, 9);
    MovementSystem mv;
    mv.set_grid(&g);
    EntityStore es;
    CivilianDirector cd;
    cd.bind(es, g, mv);
    int checked = 0;
    for (std::uint32_t seed = 1; seed < 4000 && checked < 2; ++seed) {
        // Twin of 0x606FF0: roll, then (x, y) samples with a byte counter.
        goc::core::Msvc1998Rng twin(seed);
        (void)twin.next_u32();
        std::uint8_t n = 0;
        bool accepted = false;
        std::uint64_t samples = 0, hits = 0, first = 0;
        while (!(n >= 100 && accepted)) {
            const std::uint32_t x = twin.next_u32() % 100u, y = twin.next_u32() % 100u;
            if (x == 51 && y == 53) {
                if (!accepted) first = samples;
                accepted = true;
                ++hits;
                (void)twin.next_u32();   // the door scan's start side
                (void)twin.next_u32();   // and its travel-axis sub
            }
            ++n;
            ++samples;
            if (samples > 100000) break;
        }
        if (first < 256 || first > 355) continue;
        CountingRng rng(seed);
        int dc = -1, dr = -1;
        EXPECT(cd.pick_home(mv, rng, 9, dc, dr));
        EXPECT(dc == 51 && dr == 53);
        // roll + two per sample + the door scan's two draws per hit (start side, travel jitter).
        EXPECT_EQ(rng.draws, 1ull + 2ull * samples + 2ull * hits);
        EXPECT(samples > first + 1);   // an int counter would have stopped after the acceptance
        ++checked;
    }
    EXPECT(checked >= 1);
}

// / 0x606AF0: the ambient car's pick returns the BUILDING (a Lot passes the type
// test too), not the door's road cell; the cell tests are the window 0x4C0 and the works state.
GOC_TEST(w51l40_car_pick_returns_the_building_0x606AF0) {
    CityGrid g = town(8, 8);   // 40 x 40
    Cell* b = put(g, 21, 16, 3);
    EntityStore es;
    goc::core::TrafficSystem ts;
    ts.bind(es, g);
    const int fc = 35, fr = 35;
    int dc = -1, dr = -1;
    goc::core::Msvc1998Rng r1(4);
    EXPECT(ts.pick_destination(&fc, &fr, r1, dc, dr));
    EXPECT(dc == 21 && dr == 16);
    b->type = 1;   // a Lot is a car destination (type 1..11), unlike the errand roll
    goc::core::Msvc1998Rng r2(4);
    EXPECT(ts.pick_destination(&fc, &fr, r2, dc, dr));
    EXPECT(dc == 21 && dr == 16);
    b->type = 3;
    for (const std::uint16_t flags : std::initializer_list<std::uint16_t>{0x40, 0x400, 0x80}) {
        b->order_flags = flags;
        goc::core::Msvc1998Rng r(4);
        EXPECT(!ts.pick_destination(&fc, &fr, r, dc, dr));   // GUARD only
    }
    b->order_flags = 0x200;
    goc::core::Msvc1998Rng r3(4);
    EXPECT(ts.pick_destination(&fc, &fr, r3, dc, dr));
    b->order_flags = 0;
    b->works_state = 2;
    goc::core::Msvc1998Rng r4(4);
    EXPECT(!ts.pick_destination(&fc, &fr, r4, dc, dr));
    // A source whose +-9 window covers every sample the draw can give spins forever in
    // retail; the guard returns false before drawing anything but the roll.
    b->works_state = 0;
    CityGrid small = town(3, 3);   // samples x, y in [5, 9]: a source at (7, 7) covers all of them
    goc::core::TrafficSystem ts2;
    ts2.bind(es, small);
    const int mc = 7, mr = 7;
    CountingRng cr(4);
    EXPECT(!ts2.pick_destination(&mc, &mr, cr, dc, dr));
    EXPECT_EQ(cr.draws, 0ull);
}

// / 0x60C0D0: the block-centre redirect (a non-type-2 centre reads the cell at x - 1 and
// ITS template; no re-test), and the quadrant row (city+0x1220) of the neighbour: an `attr & 2`
// neighbour whose shape has an all-zero row is no door.
GOC_TEST(w51l40_car_door_step_block_centre_and_quads_0x60C0D0) {
    CityGrid g = town(8, 8);
    goc::core::TrafficSystem ts;
    EntityStore es;
    MovementSystem mv;
    ts.set_movement(&mv);
    // A centre building at (12, 17) (x % 5 == 2, y % 5 == 2): the template is that of (11, 17).
    put(g, 12, 17, 3, 56);   // its own template has no door
    Cell* west = put(g, 11, 17, 3, 0);   // the redirected cell: doors on every side
    ts.bind(es, g);
    goc::core::CarPos out;
    goc::core::Msvc1998Rng rng(1);
    // (11, 17): west (10, 17) is a road cell (x % 5 == 0: shape 1, attr 3).
    EXPECT(ts.door_step_60c0d0(12, 17, &rng, out));
    EXPECT(out.x == 10 && out.y == 17);
    west->word_0c = 56;   // the redirected cell has no door: the centre's own template (0) is unused
    put(g, 12, 17, 3, 0);
    EXPECT(!ts.door_step_60c0d0(12, 17, &rng, out));
    // A type-2 centre takes its premises link cell.
    Cell* office = put(g, 12, 17, 2, 56);
    goc::core::CellPremises pr;
    pr.tile_col = 11;
    pr.tile_row = 16;
    office->premises = pr;
    Cell* link = put(g, 11, 16, 3, 0);
    (void)link;
    EXPECT(ts.door_step_60c0d0(12, 17, &rng, out));
    // (11, 16): the west (10, 16) and north (11, 15) neighbours are roads; either may be first.
    EXPECT((out.x == 10 && out.y == 16) || (out.x == 11 && out.y == 15));
    // The quadrant row: shapes whose row is zero are no door even with attr & 2.
    int zero_shape = -1;
    for (std::size_t s = 0; s < mv.walk_quad_rows().size(); ++s)
        if (mv.walk_quad_rows()[s] == 0) { zero_shape = static_cast<int>(s); break; }
    EXPECT(zero_shape >= 0);
    if (zero_shape < 0) return;
    // (11, 16): west (10, 16) and north (11, 15) are the road neighbours; zero both rows.
    g.at_mutable(10, 16)->shape = static_cast<std::uint8_t>(zero_shape);
    g.at_mutable(11, 15)->shape = static_cast<std::uint8_t>(zero_shape);
    ts.bind(es, g);
    EXPECT(!ts.door_step_60c0d0(12, 17, &rng, out));
    // The no-draw probe agrees and draws nothing.
    EXPECT(!ts.door_step_60c0d0(12, 17, nullptr, out));
    g.at_mutable(11, 15)->shape = 3;   // eastbound row: a nonzero quadrant row
    ts.bind(es, g);
    EXPECT(ts.door_step_60c0d0(12, 17, nullptr, out));
    EXPECT(out.x == 11 && out.y == 15);
    // One start-side draw and one travel-axis draw on a hit.
    CountingRng c2(2);
    EXPECT(ts.door_step_60c0d0(12, 17, &c2, out));
    EXPECT_EQ(c2.draws, 2ull);
}

// / 0x6121F0: +0x2C 0x80 is a PARKED car. An ambient car in motion on a cell is no claim;
// a car with the stop bit is.
GOC_TEST(w51l40_trip_claims_parked_cars_only_0x6121F0) {
    CityGrid g = town(8, 8);
    EntityStore es;
    // An ambient car on a southbound lane (x % 5 == 4), moving.
    goc::core::Entity car;
    car.kind = goc::core::EntityKind::Vehicle;
    car.raw_tag = 13;
    car.source_section = goc::core::TrafficSystem::kAmbientSource;
    car.gang = -1;
    car.fine_col = 14;
    car.fine_row = 12;
    car.sub_x = 48;
    car.sub_y = 48;
    es.add(car);
    // A gang car (not ambient traffic: never in cars_) parked on the next lane cell.
    goc::core::Entity parked = car;
    parked.gang = 0;
    parked.source_section = 0;
    parked.fine_col = 14;
    parked.fine_row = 13;
    es.add(parked);
    goc::core::TrafficSystem ts;
    ts.bind(es, g);
    std::vector<std::uint32_t> claims;
    ts.parked_claims(es, claims);
    const auto has = [&](int c, int r) {
        return std::find(claims.begin(), claims.end(),
                         (static_cast<std::uint32_t>(r) << 16) | static_cast<std::uint32_t>(c)) !=
               claims.end();
    };
    EXPECT(has(14, 13));    // the parked car's cell
    EXPECT(!has(14, 12));   // the ambient car in motion is no claim
}

// / 0x5D2740: a civilian whose walk ended takes the phase-1 step: rand(0x285) & 7
// == 0 -> rest only (rand(0x286) % 32 + 16), no gate, no entry; otherwise the 0x609CF0 gate on the
// building (one rand(0x13) % 4): refused -> a new errand AT ONCE, passed -> the entry (here the
// set-down stand-in), the door dwell and the rest draw.
namespace {
struct ArrivalFixture {
    CityGrid g = town(8, 8);
    MovementSystem mv;
    EntityStore es;
    CivilianDirector cd;
    goc::core::Msvc1998Rng mrng{77};
    CountingRng drng{5};
    ArrivalFixture() {
        // H = home (flagged: never a destination), D = the destination, E = a spare destination.
        put(g, 11, 16, 3)->order_flags = 0x40;
        put(g, 21, 26, 3);
        put(g, 31, 16, 3);
        goc::core::Entity e;
        e.kind = goc::core::EntityKind::Person;
        e.raw_tag = 16;
        e.id = 0;
        e.fine_col = 11;
        e.fine_row = 16;
        e.sub_x = 48;
        e.sub_y = 48;
        es.add(e);
        mv.set_grid(&g);
        mv.bind(es);
        cd.bind(es, g, mv);
    }
    // Run until the civilian is walking; arm the script; return the building he walks to.
    bool start_walk() {
        for (int t = 0; t < 40 && cd.walking_count() == 0; ++t) {
            mv.tick(es, mrng, 1);
            cd.tick(es, mv, nullptr, drng, 1);
        }
        return cd.walking_count() == 1;
    }
    // Run ticks until the walk ends (the director leaves Walking) and return the draws that tick took.
    bool run_to_arrival() {
        for (int t = 0; t < 6000; ++t) {
            mv.tick(es, mrng, 1);
            const std::uint64_t before = drng.draws;
            cd.tick(es, mv, nullptr, drng, 1);
            if (drng.draws != before) return true;
        }
        return false;
    }
};
}  // namespace

GOC_TEST(w51l40_civilian_arrival_one_in_eight_rests_without_a_gate_0x5D2740) {
    ArrivalFixture f;
    f.drng.armed = false;
    EXPECT(f.start_walk());
    // The two destinations are D (21, 26) and E (31, 16); either way the 1-in-8 arm draws
    // rand(0x285) then rand(0x286) and no gate draw.
    f.drng.script = {8, 5};
    f.drng.armed = true;
    EXPECT(f.run_to_arrival());
    EXPECT_EQ(f.drng.scripted_used, 2ull);
    EXPECT_EQ(f.cd.walking_count(), 0u);
    const auto& e = f.es.all()[0];
    // He stays where the walk ended: outdoors, not set down on the building cell.
    EXPECT(!((e.fine_col == 21 && e.fine_row == 26) || (e.fine_col == 31 && e.fine_row == 16)));
}

GOC_TEST(w51l40_civilian_arrival_gate_refused_errands_at_once_0x5D2740) {
    ArrivalFixture f;
    EXPECT(f.start_walk());
    // Book both destinations (flag 0x80, the raze booking): the 0x609CF0 front gate refuses
    // whichever he walks to, and a new errand cannot find a destination (guard rest).
    f.g.at_mutable(21, 26)->order_flags = 0x80;
    f.g.at_mutable(31, 16)->order_flags = 0x80;
    // A spare acceptable building keeps the new errand findable in the same update.
    goc::core::Cell* spare = put(f.g, 36, 6, 3);
    (void)spare;
    f.drng.script = {1};   // rand(0x285) & 7 != 0, then the gate draw: refused (no door scan draw
                           // when the front gate fails), then the new errand's own draws
    f.drng.armed = true;
    EXPECT(f.run_to_arrival());
    // The refused gate drew nothing after rand(0x285); the same update went on to the errand pick
    // (many draws, the script exhausted).
    EXPECT_EQ(f.drng.scripted_used, 1ull);
    EXPECT(f.drng.draws > 4);
    EXPECT_EQ(f.cd.walking_count(), 1u);   // already walking to the new destination
}

GOC_TEST(w51l40_civilian_arrival_gate_passes_to_the_entry_0x5D2740) {
    ArrivalFixture f;
    EXPECT(f.start_walk());
    // rand(0x285) & 7 != 0; the gate's start side 0 (west); the door dwell; the rest.
    f.drng.script = {1, 0, 0, 5};
    f.drng.armed = true;
    EXPECT(f.run_to_arrival());
    EXPECT_EQ(f.drng.scripted_used, 4ull);
    EXPECT_EQ(f.cd.walking_count(), 0u);
    const auto& e = f.es.all()[0];
    // The stand-in entry: set down on the building cell he walked to.
    EXPECT((e.fine_col == 21 && e.fine_row == 26) || (e.fine_col == 31 && e.fine_row == 16));
}
