// GAPTRAFFIC pins: S3a, the vehicle mover's script player and node-axis mover
// (core/move/vehicle_mover.{h,cpp}). Each pin states the retail rule with its address.
#include <algorithm>
#include <array>
#include <memory>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <iterator>
#include <fstream>
#include <vector>

#include "core/move/civilian_director.h"
#include "core/move/driving.h"
#include "core/move/movement.h"
#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/move/vehicle_mover.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/sim/command_tabs.h"
#include "core/sim/team_schedule.h"
#include "core/move/vertex_queue.h"
#include "core/police/police_squad.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "core/map/city_grid.h"
#include "core/map/road_vertex.h"
#include "core/map/city_gen.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "data/xtx/vehicle_script.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::MoverCtx;
using goc::core::MoverNode;
using goc::core::MoverXPos;
using goc::core::VehicleMoverState;
using goc::data::VehicleScript;
using goc::data::VehicleScriptStep;
using goc::data::VehicleScriptSub;
using goc::data::VehicleScriptTable;

namespace {

const goc::data::TrafficTypeRecord& car_type() { return goc::data::stock_traffic_type_records()[0]; }

// A table of `n` one-step scripts (turn `turn`, length `len`).
VehicleScriptTable flat_table(int n, std::uint8_t turn, std::uint16_t len) {
    VehicleScriptTable t;
    for (int i = 0; i < n; ++i) {
        VehicleScript s;
        VehicleScriptStep st;
        st.turn = turn;
        st.len = len;
        s.steps.push_back(st);
        t.scripts.push_back(s);
    }
    return t;
}

}  // namespace

// 0x609A90 widens, 0x606390 narrows, 0x6099E0 is {-1, -1, 48, 48}; 0x609A00 re-bases a sub outside
// 0..95 through col + 200 (a negative sub borrows from the cell before).
GOC_TEST(gaptraffic_pos6_widen_normalise_0x609A00) {
    const goc::core::MoverPos6 a{3, 4, -5, 95};
    MoverXPos x = goc::core::mover_widen(a);
    EXPECT(x == (MoverXPos{3, 4, -5, 95}));
    goc::core::mover_normalise(x);
    EXPECT(x == (MoverXPos{2, 4, 91, 95}));
    x.sy = 96;
    goc::core::mover_normalise(x);
    EXPECT(x == (MoverXPos{2, 5, 91, 0}));
    x.sx = -96 - 10;
    goc::core::mover_normalise(x);
    EXPECT(x == (MoverXPos{0, 5, 86, 0}));
    EXPECT(goc::core::mover_narrow(MoverXPos{7, 8, 24, 72}) == (goc::core::MoverPos6{7, 8, 24, 72}));
    EXPECT(goc::core::mover_unset_xpos() == (MoverXPos{-1, -1, 48, 48}));
}

// 0x613680 for all 16 headings (angle = heading << typeRec[7] = 16 h): the axis nearer the travel
// direction gets 0x10000, the other dword_8FCD70[angle off that axis]; the diagonals both 0x10000
// and the rate (2 v + 2) / 3; +0x78 is the minor axis's sign.
GOC_TEST(gaptraffic_build_vector_16_headings_0x613680) {
    const auto& tan = goc::data::vehicle_tan16();
    for (int h = 0; h < 16; ++h) {
        VehicleMoverState m;
        m.heading = static_cast<std::uint8_t>(h);
        m.speed = 3;
        m.vec[4] = 1234;
        goc::core::mover_build_vector(m, car_type());
        const int a = h * 16;
        const int sx = (a == 0 || a == 128) ? 0 : (a < 128 ? 1 : -1);
        const int sy = (a == 64 || a == 192) ? 0 : ((a > 64 && a < 192) ? 1 : -1);
        int dv = a % 128;
        if (dv > 64) dv = 128 - dv;   // degrees (of 256) off the vertical axis
        std::int32_t rx, ry;
        if (dv < 32) { ry = 0x10000; rx = tan[static_cast<std::size_t>(dv)]; }
        else if (dv > 32) { rx = 0x10000; ry = tan[static_cast<std::size_t>(64 - dv)]; }
        else { rx = ry = 0x10000; }
        EXPECT_EQ(m.vec[0], rx);
        EXPECT_EQ(m.vec[1], ry);
        EXPECT_EQ(m.vec[2], sx);
        EXPECT_EQ(m.vec[3], sy);
        EXPECT_EQ(m.vec[4], 0);
        EXPECT_EQ(m.vec[5], ry > rx ? sx : sy);
        EXPECT_EQ(static_cast<int>(m.rate), rx == ry ? 2 : 3);
    }
}

// 0x613B60: the minor axis moves HIWORD(ratio * budget) and carries the low word in +0x74, so 96
// one-pixel steps at heading 1 move x by floor(96 * 27145 / 65536) = 39, the same as one 96 step.
GOC_TEST(gaptraffic_segment_minor_axis_carry_0x613B60) {
    MoverCtx c;
    c.type = &car_type();
    VehicleMoverState a, b;
    a.heading = b.heading = 1;
    a.speed = b.speed = 3;
    goc::core::mover_build_vector(a, car_type());
    goc::core::mover_build_vector(b, car_type());
    EXPECT_EQ(a.vec[0], 27145);
    a.vec[6] = b.vec[6] = 1000;
    MoverXPos pa{10, 10, 48, 48}, pb{10, 10, 48, 48};
    for (int i = 0; i < 96; ++i) EXPECT_EQ(goc::core::mover_segment_step(a, c, 1, pa), 0);
    EXPECT_EQ(goc::core::mover_segment_step(b, c, 96, pb), 0);
    EXPECT(pa == (MoverXPos{10, 9, 87, 48}));
    EXPECT(pb == pa);
    EXPECT_EQ(a.vec[4], 50016);
    EXPECT_EQ(b.vec[4], 50016);
    EXPECT_EQ(a.vec[6], 1000 - 96);
    // The segment end: the leftover comes back (-1 for an exact finish) and +0x7C is 0.
    a.vec[6] = 5;
    EXPECT_EQ(goc::core::mover_segment_step(a, c, 8, pa), 3);
    EXPECT_EQ(a.vec[6], 0);
    b.vec[6] = 8;
    EXPECT_EQ(goc::core::mover_segment_step(b, c, 8, pb), -1);
}

// 0x613DC0: the sub-steps whose trigger >= the remaining length run in order: op 0 speed (+ rate),
// op 1 add clamped 1..5, op 2 bias, op 3 add to the bias mod N, op 5 wait, op 7 turn mod N + vector.
GOC_TEST(gaptraffic_substep_ops_0x613DC0) {
    VehicleScriptTable t = flat_table(1, 0, 50);
    auto& subs = t.scripts[0].steps[0].subs;
    subs.push_back(VehicleScriptSub{0, 4, 50});
    subs.push_back(VehicleScriptSub{1, 0xFF, 50});   // 4 - 1 = 3
    subs.push_back(VehicleScriptSub{2, 3, 50});
    subs.push_back(VehicleScriptSub{3, 0xFE, 50});   // 3 - 2 = 1
    subs.push_back(VehicleScriptSub{3, 0x10, 50});   // 1 + 16 = 17 -> 1
    subs.push_back(VehicleScriptSub{5, 9, 50});
    subs.push_back(VehicleScriptSub{7, 4, 50});      // heading 14 + 4 = 18 -> 2 (a diagonal)
    subs.push_back(VehicleScriptSub{1, 9, 20});      // due only at remaining <= 20
    MoverCtx c;
    c.type = &car_type();
    c.scripts = &t;
    VehicleMoverState m;
    m.heading = 14;
    goc::core::mover_run_substeps(m, c, 50);
    EXPECT_EQ(static_cast<int>(m.speed), 3);
    EXPECT_EQ(static_cast<int>(m.bias), 1);
    EXPECT_EQ(static_cast<int>(m.wait), 9);
    EXPECT_EQ(static_cast<int>(m.heading), 2);
    EXPECT_EQ(m.vec[0], 0x10000);
    EXPECT_EQ(m.vec[1], 0x10000);
    EXPECT_EQ(static_cast<int>(m.rate), 2);   // (2 * 3 + 2) / 3 on the diagonal
    EXPECT_EQ(static_cast<int>(m.script_sub), 7);
    goc::core::mover_run_substeps(m, c, 20);
    EXPECT_EQ(static_cast<int>(m.speed), 5);     // 3 + 9 clamped to 5
    EXPECT_EQ(static_cast<int>(m.rate), 4);      // (2 * 5 + 2) / 3
    EXPECT_EQ(static_cast<int>(m.script_sub), 8);
    // op 1 never leaves 0: 1 + 0xFF wraps to 0 -> 1.
    VehicleScriptTable t2 = flat_table(1, 0, 10);
    t2.scripts[0].steps[0].subs.push_back(VehicleScriptSub{1, 0xFF, 10});
    c.scripts = &t2;
    VehicleMoverState m2;
    m2.speed = 1;
    goc::core::mover_run_substeps(m2, c, 10);
    EXPECT_EQ(static_cast<int>(m2.speed), 1);
}

// 0x6137D0: with +0x158 bit 2 and the speed above the type's (byte 4, byte 5 when +0x54 bit 0),
// TURN_RIGHT_SLOW / TURN_LEFT_SLOW start as SKID_RIGHT_1 / SKID_LEFT_1; the start sets +0x54 bit 1,
// zeroes the bias and the cursor, loads the segment length and turns the heading by the step.
GOC_TEST(gaptraffic_script_start_skid_0x6137D0) {
    VehicleScriptTable t = flat_table(14, 0xFE, 40);   // turn -2
    MoverCtx c;
    c.type = &car_type();   // byte 4 = 3, byte 5 = 4
    c.scripts = &t;
    auto start = [&](std::uint16_t id, std::uint32_t f158, std::uint32_t f54, std::uint8_t speed) {
        VehicleMoverState m;
        m.flags158 = f158;
        m.flags54 = f54;
        m.speed = speed;
        m.bias = 5;
        m.heading = 1;
        m.script_step = 3;
        goc::core::mover_start_script(m, c, id);
        return m;
    };
    EXPECT_EQ(static_cast<int>(start(0, 4, 0, 4).script_id), 6);
    EXPECT_EQ(static_cast<int>(start(1, 4, 0, 4).script_id), 7);
    EXPECT_EQ(static_cast<int>(start(2, 4, 0, 4).script_id), 2);
    EXPECT_EQ(static_cast<int>(start(0, 0, 0, 4).script_id), 0);   // no +0x158 bit 2
    EXPECT_EQ(static_cast<int>(start(0, 4, 0, 3).script_id), 0);   // not above byte 4
    EXPECT_EQ(static_cast<int>(start(0, 4, 1, 4).script_id), 0);   // mounted: byte 5 = 4
    const VehicleMoverState m = start(3, 0, 0, 3);
    EXPECT_EQ(m.flags54 & 2u, 2u);
    EXPECT_EQ(static_cast<int>(m.bias), 0);
    EXPECT_EQ(static_cast<int>(m.script_step), 0);
    EXPECT_EQ(m.vec[6], 40);
    EXPECT_EQ(static_cast<int>(m.heading), 15);   // 1 - 2 mod 16
}

// 0x6138A0 on the stock VehicleScript.vs: TURN_RIGHT_SLOW plays every step, then clears +0x54 bit 1,
// pops its kind-1 node and takes the cross sub from the next kind-0 node (+7 on an x leg). The
// heading ends at the start plus every step turn and op-7 turn, mod 16; the wait (op 5) stalls it.
GOC_TEST(gaptraffic_stock_turn_plays_out_0x6138A0) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    const auto t = VehicleScriptTable::load(GOC_GAME_ROOT);
    EXPECT(t.has_value());
    if (!t) return;
    MoverCtx c;
    c.type = &car_type();
    c.scripts = &*t;
    for (std::uint16_t id : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{4}}) {
        VehicleMoverState m;
        m.heading = 0;
        m.speed = 3;
        MoverNode k1;
        k1.kind = 1;
        k1.word8 = id;
        MoverNode k0;
        k0.kind = 0;
        k0.dx = 1;
        k0.pos = {20, 10, 50, 61};
        m.nodes = {k1, k0};
        MoverXPos p{10, 10, 24, 48};
        goc::core::mover_start_script(m, c, id);
        int turns = 0;
        for (const auto& st : t->scripts[id].steps) {
            turns += static_cast<std::int8_t>(st.turn);
            for (const auto& s : st.subs)
                if (s.op == 7) turns += s.arg;
        }
        int calls = 0;
        while ((m.flags54 & 2u) != 0 && calls < 10000) {
            goc::core::mover_play_script(m, c, 3, p, 1);
            ++calls;
        }
        EXPECT(calls < 10000);
        EXPECT_EQ(static_cast<int>(m.heading), ((turns % 16) + 16) % 16);
        EXPECT_EQ(m.nodes.size(), std::size_t{1});
        EXPECT_EQ(static_cast<int>(m.nodes.front().kind), 0);
        EXPECT_EQ(static_cast<int>(p.sy), 61);   // the next node's +7 (an x leg)
        EXPECT_EQ(static_cast<int>(m.rate), static_cast<int>(m.speed));
        EXPECT_EQ(static_cast<int>(m.bias), 0);
    }
}

// 0x613350: along the node's axis; short of the node the sub advances by the budget and the heading
// is N/4 (east); reaching it snaps to the node, pops it, returns the leftover (-1 exact, the full
// budget when the node is behind), and a next kind-0 park node (+9 bit 0) gets +9 bit 1 unless the
// lookahead cell +0x98 is placed and unclaimed (+0x2C bit 7, no nibble).
GOC_TEST(gaptraffic_axis_step_snap_pop_0x613350) {
    MoverCtx c;
    c.type = &car_type();
    VehicleMoverState m;
    MoverNode a;
    a.kind = 0;
    a.dx = 1;
    a.pos = {11, 10, 20, 48};
    MoverNode park;
    park.kind = 0;
    park.dy = 1;
    park.pos = {11, 12, 72, 30};
    park.word8 = 0x0100;
    m.nodes = {a, park};
    m.flags54 = 2;
    MoverXPos p{10, 10, 30, 48};
    EXPECT_EQ(goc::core::mover_axis_step(m, c, 50, p), 0);
    EXPECT(p == (MoverXPos{10, 10, 80, 48}));
    EXPECT_EQ(static_cast<int>(m.heading), 4);
    EXPECT_EQ(m.nodes.size(), std::size_t{2});
    c.next_cell = true;
    c.next_cell_type = 0;
    c.next_cell_claims = 0x80;   // placed, no nibble: bit 1 cleared
    EXPECT_EQ(goc::core::mover_axis_step(m, c, 50, p), 14);   // 36 to go
    EXPECT(p == (MoverXPos{11, 10, 20, 48}));
    EXPECT_EQ(m.nodes.size(), std::size_t{1});
    EXPECT_EQ(m.flags54 & 2u, 0u);
    EXPECT_EQ(static_cast<int>(m.nodes.front().word8), 0x0100);
    // The y leg: 18 + 96 * 2 - 48 = 162 south, exactly the budget -> -1, heading N/2.
    m.nodes.front().pos = {11, 12, 72, 18};
    EXPECT_EQ(goc::core::mover_axis_step(m, c, 162, p), -1);
    EXPECT_EQ(static_cast<int>(m.heading), 8);
    EXPECT(p == (MoverXPos{11, 12, 72, 18}));
    // A node behind the car: snapped and popped, the whole budget returned.
    MoverNode back;
    back.kind = 0;
    back.dx = 1;
    back.pos = {10, 12, 0, 18};
    MoverNode park2 = park;
    m.nodes = {back, park2};
    c.next_cell_claims = 0x81;   // a nibble: bit 1 set
    EXPECT_EQ(goc::core::mover_axis_step(m, c, 7, p), 7);
    EXPECT(p == (MoverXPos{10, 12, 0, 18}));
    EXPECT_EQ(static_cast<int>(m.nodes.front().word8), 0x0300);
}

// 0x617490 runs to the cell edge on the major axis; 0x616F50 brakes (-1) inside the margin and
// clamps at 0 / 95 (0) past it; 0x617540 the same with the edge held short by +0x54 bits 3-6.
GOC_TEST(gaptraffic_edge_tests_0x617490_0x616F50_0x617540) {
    VehicleMoverState east, north;
    east.heading = 4;
    north.heading = 0;
    goc::core::mover_build_vector(east, car_type());
    goc::core::mover_build_vector(north, car_type());
    std::int8_t sx = 90, sy = 48;
    int budget = 10;
    EXPECT_EQ(goc::core::mover_reach_edge(east, sx, sy, budget), 1);
    EXPECT_EQ(static_cast<int>(sx), 95);
    EXPECT_EQ(budget, 5);
    sx = 80;
    budget = 10;
    EXPECT_EQ(goc::core::mover_reach_edge(east, sx, sy, budget), 0);
    sx = 90;
    EXPECT_EQ(goc::core::mover_edge_brake(east, sx, sy, 3, 5), -1);
    EXPECT_EQ(goc::core::mover_edge_brake(east, sx, sy, 10, 5), 0);
    EXPECT_EQ(static_cast<int>(sx), 95);
    sx = 50;
    EXPECT_EQ(goc::core::mover_edge_brake(east, sx, sy, 3, 5), 1);
    east.flags54 = 5u << 3;   // gap 5: the edge is 90
    sx = 80;
    EXPECT_EQ(goc::core::mover_edge_stop_short(east, sx, sy, 3, 5), 1);
    sx = 84;
    EXPECT_EQ(goc::core::mover_edge_stop_short(east, sx, sy, 3, 5), -1);
    sx = 88;
    EXPECT_EQ(goc::core::mover_edge_stop_short(east, sx, sy, 3, 5), 0);
    EXPECT_EQ(static_cast<int>(sx), 90);
    north.flags54 = 5u << 3;
    sy = 4;
    EXPECT_EQ(goc::core::mover_edge_stop_short(north, sx, sy, 3, 2), 0);
    EXPECT_EQ(static_cast<int>(sy), 5);
}

namespace {

struct TestCells : goc::core::MoverCells {
    std::vector<std::uint32_t> slot{0, 0, 0, 0, 0};
    std::uint32_t at = 0;
    std::uint8_t at_type = 0;
    int asked_col = -1, asked_row = -1;
    std::uint32_t* slot_claims(std::size_t i) override { return i < slot.size() ? &slot[i] : nullptr; }
    std::uint32_t* claims_at(int col, int row, std::uint8_t& type) override {
        asked_col = col;
        asked_row = row;
        type = at_type;
        return &at;
    }
};

}  // namespace

// 0x6144D0 / 0x614400: per lookahead slot (until x == 0xFF, at most +0x144 deep, at least one pass)
// the slot flags pick counters (bit 2 -> 8-11, bit 0 -> 12-15, bit 3 -> 20-23, bit 1 -> 16-19); a
// bump stops at 15, a drop at 0, neither carries into the next counter.
GOC_TEST(gaptraffic_claim_counters_0x6144D0_0x614400) {
    VehicleMoverState m;
    m.slots[0] = {1, 1, 4};
    m.slots[1] = {2, 1, 1u | 8u};
    m.slots[2] = {3, 1, 2};
    m.slots[3] = {0xFF, 0xFF, 4};
    m.b144 = 5;
    TestCells c;
    goc::core::mover_claims_bump(m, c);
    goc::core::mover_claims_bump(m, c);
    EXPECT_EQ(c.slot[0], 0x200u);
    EXPECT_EQ(c.slot[1], 0x202000u);
    EXPECT_EQ(c.slot[2], 0x20000u);
    EXPECT_EQ(c.slot[3], 0u);
    goc::core::mover_claims_drop(m, c);
    goc::core::mover_claims_drop(m, c);
    goc::core::mover_claims_drop(m, c);
    EXPECT_EQ(c.slot[0], 0u);
    EXPECT_EQ(c.slot[1], 0u);
    EXPECT_EQ(c.slot[2], 0u);
    m.b144 = 0;   // the do-while still takes slot 0
    goc::core::mover_claims_bump(m, c);
    EXPECT_EQ(c.slot[0], 0x100u);
    EXPECT_EQ(c.slot[1], 0u);
    EXPECT_EQ(goc::core::mover_claim_bump_word(0xF00u, 4), 0xF00u);
    EXPECT_EQ(goc::core::mover_claim_bump_word(0xFF0F00u, 1u | 2u | 8u), 0xFF1F00u);
    EXPECT_EQ(goc::core::mover_claim_drop_word(0x1000u, 4u | 1u), 0u);
}

// 0x614340 / 0x614040: the car's own cell (+0x8C) takes / loses the slot-0 nibble (+0x88 & 0xF);
// a head CHANGE_TO_LEFT_LANE / CHANGE_TO_RIGHT_LANE node off the car's row (x leg) also writes the
// complement nibble on 0x402851(col, row) when that cell is type 0.
GOC_TEST(gaptraffic_claim_nibble_0x614340_0x614040) {
    VehicleMoverState m;
    m.slots[0] = {1, 1, 0x5};
    MoverNode lc;
    lc.kind = 1;
    lc.word8 = 10;
    lc.dx = 1;
    lc.pos = {30, 41, 48, 24};
    m.nodes = {lc};
    TestCells c;
    c.slot[0] = 0x80;
    goc::core::mover_claim_set(m, c, 30, 40);
    EXPECT_EQ(c.slot[0], 0x85u);
    EXPECT_EQ(c.at, 0xAu);
    EXPECT_EQ(c.asked_col, 30);
    EXPECT_EQ(c.asked_row, 40);
    goc::core::mover_claim_clear(m, c, 30, 40);
    EXPECT_EQ(c.slot[0], 0x80u);
    EXPECT_EQ(c.at, 0u);
    // Same row, a non-type-0 cell, or another script: only the own cell.
    m.nodes.front().pos.row = 40;
    goc::core::mover_claim_set(m, c, 30, 40);
    EXPECT_EQ(c.at, 0u);
    m.nodes.front().pos.row = 41;
    c.at_type = 3;
    goc::core::mover_claim_set(m, c, 30, 40);
    EXPECT_EQ(c.at, 0u);
    c.at_type = 0;
    m.nodes.front().word8 = 4;
    goc::core::mover_claim_set(m, c, 30, 40);
    EXPECT_EQ(c.at, 0u);
    EXPECT_EQ(c.slot[0], 0x85u);
}

// ---- S4: the junction vertex queues (core/move/vertex_queue.{h,cpp}) ----

namespace {

struct QCars : goc::core::VertexCars {
    std::vector<std::uint32_t> f;
    std::vector<int> nx, pv;
    explicit QCars(std::size_t n) : f(n, 0), nx(n, -1), pv(n, -1) {}
    std::uint32_t& f140(int c) override { return f[static_cast<std::size_t>(c)]; }
    int& next(int c) override { return nx[static_cast<std::size_t>(c)]; }
    int& prev(int c) override { return pv[static_cast<std::size_t>(c)]; }
};

std::uint32_t req(int turn, int approach, int lane) {
    return static_cast<std::uint32_t>(turn | (approach << 2) | (lane << 4));
}

}  // namespace

// The claim routines, read line by line: 0x47EC40 case 0 ANDs mask[own+1] with 0xFFFFFFF1 and
// mask[own+2] with 0xFFFFFFF3; case 3 clears four nibble-0s and bit 7 again; 0x47E9F0 case 1 clears
// bits 1-3 of every nibble of mask[own+1], 0xC of mask[own+2], all of mask[own+3]; 0x47E0E0 lane 2
// turn 2 leaves own 0x0F33; and 0x47D450 / 0x47E0E0 test nibble 1 for lanes 1-3 (their case 2 / 3
// read `(mask & 0xF0) >> 4`), while 0x47CE20 tests the lane's own nibble.
GOC_TEST(gaptraffic_vertex_claims_0x47D450_0x47E0E0_0x47E9F0_0x47EC40) {
    goc::core::VertexQueue v;
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    std::uint32_t f = req(0, 1, 0);
    goc::core::vq_claim_47EC40(v, f);
    EXPECT_EQ(f & 0x80u, 0x80u);
    EXPECT(v.mask == (std::array<std::uint32_t, 4>{0xFFFF, 0xFFFF, 0xFFF1, 0xFFF3}));
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    f = req(3, 0, 0);
    goc::core::vq_claim_47EC40(v, f);
    EXPECT_EQ(f & 0x80u, 0u);
    EXPECT(v.mask == (std::array<std::uint32_t, 4>{0xFFF0, 0xFFF0, 0xFFF0, 0xFFF0}));
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    f = req(1, 3, 2);
    goc::core::vq_claim_47E9F0(v, f);
    EXPECT(v.mask == (std::array<std::uint32_t, 4>{0x1111, 0xFFF3, 0x0000, 0xFFFF}));
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    f = req(2, 0, 2);
    goc::core::vq_claim_47E0E0(v, f);
    EXPECT(v.mask == (std::array<std::uint32_t, 4>{0x0F33, 0xFFF1, 0x0000, 0xFFF0}));
    // Lane 2 asks for turn 0: 0x47CE20 reads nibble 2 (clear here), 0x47D450 reads nibble 1 (set).
    v.mask = {0x0010, 0, 0, 0};
    f = req(0, 0, 2);
    EXPECT_EQ(goc::core::vq_may_go(v, f), 0u);
    goc::core::vq_claim_47D450(v, f);
    EXPECT_EQ(f & 0x80u, 0x80u);
    v.mask = {0x0100, 0, 0, 0};
    f = req(0, 0, 2);
    EXPECT(goc::core::vq_may_go(v, f) != 0u);
    goc::core::vq_claim_47D450(v, f);
    EXPECT_EQ(f & 0x80u, 0u);
}

// 0x47D100 refills by type (0: all; 1..3: even approaches all, odd nibble 0; 4..6 the reverse;
// 7..15 nibble 0) and 0x47D300 picks the claim by type and +0x140 bit 2.
GOC_TEST(gaptraffic_vertex_refill_dispatch_0x47D100_0x47D300) {
    QCars cars(2);
    goc::core::VertexQueue v;
    const std::array<std::uint8_t, 4> types{0, 2, 5, 9};
    const std::array<std::array<std::uint32_t, 4>, 4> want{{{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF},
                                                            {0xFFFF, 0x000F, 0xFFFF, 0x000F},
                                                            {0x000F, 0xFFFF, 0x000F, 0xFFFF},
                                                            {0x000F, 0x000F, 0x000F, 0x000F}}};
    for (std::size_t i = 0; i < types.size(); ++i) {
        goc::core::vq_construct(v);
        v.type = types[i];
        goc::core::vq_refill(v, cars, -1);
        EXPECT(v.mask == want[i]);
    }
    // Type 2, bit 2 clear -> 0x47E0E0 (own 0xEEEF for lane 0 turn 0); bit 2 set -> 0x47E9F0
    // (own untouched). Type 5 the other way round.
    v.type = 2;
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    cars.f[0] = req(0, 0, 0);
    goc::core::vq_claim(v, cars, 0);
    EXPECT_EQ(v.mask[0], 0xEEEFu);
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    cars.f[0] = req(0, 1, 0);   // approach 1: bit 2 set
    goc::core::vq_claim(v, cars, 0);
    EXPECT_EQ(v.mask[1], 0xFFFFu);
    EXPECT_EQ(v.mask[2], 0x1111u);
    v.type = 5;
    v.mask = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    goc::core::vq_claim(v, cars, 0);
    EXPECT_EQ(v.mask[1], 0xEEEFu);
}

// 0x47CB50 / 0x47C910 / 0x47EF00 / 0x47F150 on a type-9 vertex: the first car heads the queue and
// is granted; a blocked request waits at the tail; a free one jumps to the FRONT; the head leaving
// refills for the new head and grants the waiting car, which moves up behind it.
GOC_TEST(gaptraffic_vertex_queue_flow_0x47CB50_0x47C910_0x47EF00_0x47F150) {
    QCars cars(3);
    goc::core::VertexQueue v;
    goc::core::vq_construct(v);
    v.type = 9;
    const int A = 0, B = 1, C = 2;
    cars.f[A] = req(0, 0, 0);
    EXPECT_EQ(goc::core::vq_enter(v, cars, A), 1);
    EXPECT(v.mask == (std::array<std::uint32_t, 4>{0xF, 0xF & 0xFFF1, 0xF & 0xFFF3, 0xF}));
    cars.f[B] = req(1, 1, 0);   // mask[1] nibble 0 is 1: turn 1 blocked
    EXPECT_EQ(goc::core::vq_enter(v, cars, B), 0);
    EXPECT_EQ(v.head, A);
    EXPECT_EQ(v.tail, B);
    cars.f[C] = req(0, 1, 0);   // turn 0 free -> front
    EXPECT_EQ(goc::core::vq_enter(v, cars, C), 1);
    EXPECT_EQ(v.head, C);
    EXPECT_EQ(cars.nx[C], A);
    EXPECT_EQ(cars.nx[A], B);
    EXPECT_EQ(cars.f[B] & 0x40u, 0x40u);   // queued
    EXPECT_EQ(cars.f[B] & 0x80u, 0u);
    // A polls again: queued and granted, nothing changes.
    EXPECT_EQ(goc::core::vq_enter(v, cars, A), 1);
    goc::core::vq_leave(v, cars, A);
    EXPECT_EQ(cars.f[A] & 0x40u, 0u);
    EXPECT_EQ(v.head, C);
    EXPECT_EQ(cars.nx[C], B);
    EXPECT_EQ(v.tail, B);
    EXPECT_EQ(cars.f[B] & 0x80u, 0x80u);   // refilled for C, then B was free
    // C goes to the back: B heads, C behind it.
    goc::core::vq_requeue(v, cars, C);
    EXPECT_EQ(v.head, B);
    EXPECT_EQ(v.tail, C);
    EXPECT_EQ(cars.nx[B], C);
    EXPECT_EQ(cars.pv[C], B);
    goc::core::vq_week_clear(v, cars);
    EXPECT_EQ(v.head, -1);
    EXPECT_EQ(v.tail, -1);
    EXPECT_EQ(cars.f[B] & 0x40u, 0u);
    EXPECT_EQ(cars.f[C] & 0x40u, 0u);
    EXPECT_EQ(cars.nx[B], -1);
}

// 0x614100: no node -> 10 / 5 on an x step by sub_y, 6 / 9 on a y step by sub_x; a straight x step
// toward an x node -> 10 / 5 by the node's +7; an east step on the far half turning toward a north
// node (+11 <= 0) -> 14 / 9 by the node's +6; a north step (dy < 0) near half toward a west node
// (+10 < 0) -> 8 + (node +7 < 48).
GOC_TEST(gaptraffic_lookahead_mask_0x614100) {
    EXPECT_EQ(goc::core::mover_lookahead_mask(10, 60, 1, 0, nullptr), 10);
    EXPECT_EQ(goc::core::mover_lookahead_mask(10, 20, -1, 0, nullptr), 5);
    EXPECT_EQ(goc::core::mover_lookahead_mask(60, 20, 0, 1, nullptr), 6);
    EXPECT_EQ(goc::core::mover_lookahead_mask(20, 20, 0, -1, nullptr), 9);
    MoverNode n;
    n.dx = 1;
    n.pos = {0, 0, 24, 72};
    EXPECT_EQ(goc::core::mover_lookahead_mask(0, 0, 1, 0, &n), 10);
    n.pos.sy = 24;
    EXPECT_EQ(goc::core::mover_lookahead_mask(0, 0, -1, 0, &n), 5);
    n.dx = 0;
    n.dy = 0xFF;   // north
    n.pos = {0, 0, 72, 0};
    EXPECT_EQ(goc::core::mover_lookahead_mask(0, 60, 1, 0, &n), 14);
    n.pos.sx = 24;
    EXPECT_EQ(goc::core::mover_lookahead_mask(0, 60, 1, 0, &n), 9);
    // A y step whose node turns onto y again (+11 != 0) -> 6 / 9 by +6.
    EXPECT_EQ(goc::core::mover_lookahead_mask(0, 0, 0, 1, &n), 9);
    n.dy = 0;
    n.dx = 0xFF;   // west
    n.pos = {0, 0, 0, 24};
    EXPECT_EQ(goc::core::mover_lookahead_mask(20, 0, 0, -1, &n), 9);
    n.pos.sy = 72;
    EXPECT_EQ(goc::core::mover_lookahead_mask(20, 0, 0, -1, &n), 8);
}

// ---- S4 stage 3: the per-cell claim / road words and the vertex records ----

namespace {

std::optional<goc::core::CityGrid> scene_grid(const char* scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

}  // namespace

// 0x7110A0 (the three +0x2C bytes), 0x6738E0 / 0x673880 (the road word) and 0x47C500 (a vertex
// record) decode as the retail expressions.
GOC_TEST(gaptraffic_cell_words_codecs_0x7110A0_0x6738E0_0x47C500) {
    EXPECT_EQ(goc::core::cell_claims_unpack(0x9F, 0x21, 0x43), 0x43219Fu);
    // 0x6738E0: bits 5-15 = v << 5, bits 2-4 = v >> 11, bits 0-1 = v >> 14.
    EXPECT_EQ(goc::core::road_word_unpack(0xD555), ((0xD555u << 5) & 0xFFE0u) | ((0xD555u >> 11 & 7u) << 2) | 3u);
    for (std::uint32_t v = 0; v < 0x10000; v += 0x135)
        EXPECT_EQ(goc::core::road_word_pack(goc::core::road_word_unpack(static_cast<std::uint16_t>(v))), v);
    const std::uint8_t rec[12] = {9, 40, 41, 0xB5, 0x12, 0x34, 0xFF, 0x00, 0x0A, 0xBC, 0x00, 0x01};
    const auto r = goc::core::road_vertex_record_unpack(rec);
    EXPECT_EQ(static_cast<int>(r.type), 9);
    EXPECT_EQ(static_cast<int>(r.x), 40);
    EXPECT_EQ(static_cast<int>(r.y), 41);
    // 0xB5: bits 0-2 = v >> 5 = 5, bits 3-5 = (v >> 2) & 7 = 5, bit 6 = (v >> 1) & 1 = 0, bit 7 = v & 1.
    EXPECT_EQ(r.flags, 5u | (5u << 3) | 0x80u);
    EXPECT(r.mask == (std::array<std::uint32_t, 4>{0x1234, 0xFF00, 0x0ABC, 0x0001}));
}

// 0x673970 by hand, from its disassembly (avenue columns {8, 16, 24, 32}, rows {8, 16, 24, 30}, 40 x 32 blocks) and
// 0x47C7C0's flag pairs.
GOC_TEST(gaptraffic_road_vertex_assign_0x673970_0x47C7C0) {
    const std::array<int, 4> ax{8, 16, 24, 32}, ay{8, 16, 24, 30};
    auto a = goc::core::road_vertex_assign(40, 40, ax, ay, 40, 32);   // avenue x avenue, rem 0 / 0
    EXPECT_EQ(a.code, 0u);
    EXPECT_EQ(a.index, 8u + 41u * 8u);
    EXPECT_EQ(a.type, 0);
    a = goc::core::road_vertex_assign(43, 40, ax, ay, 40, 32);        // x rem 3 -> LABEL_39
    EXPECT_EQ(a.code, 4u);
    EXPECT_EQ(a.type, 0);
    a = goc::core::road_vertex_assign(40, 12, ax, ay, 40, 32);        // avenue column, y rem 2
    EXPECT_EQ(a.code, 0u);
    EXPECT_EQ(a.index, 8u + 41u * 3u);                                // the next lattice row
    EXPECT_EQ(a.type, 1);
    a = goc::core::road_vertex_assign(44, 10, ax, ay, 40, 32);        // avenue column, y rem 0
    EXPECT_EQ(a.code, 2u);
    EXPECT_EQ(a.type, -1);                                            // created unregistered
    a = goc::core::road_vertex_assign(12, 14, ax, ay, 40, 32);        // minor x minor, rem 2 / 4: both step
    EXPECT_EQ(a.code, 0u);
    EXPECT_EQ(a.index, 3u + 41u * 3u);
    EXPECT_EQ(a.type, 7);
    a = goc::core::road_vertex_assign(10, 10, ax, ay, 40, 32);        // minor x minor, rem 0 / 0
    EXPECT_EQ(a.code, 2u);
    EXPECT_EQ(a.index, 2u + 41u * 2u);
    EXPECT_EQ(a.type, 12);
    a = goc::core::road_vertex_assign(14, 10, ax, ay, 40, 32);        // rem 4 / 0 -> code 3
    EXPECT_EQ(a.code, 3u);
    EXPECT_EQ(a.type, 10);
    a = goc::core::road_vertex_assign(12, 40, ax, ay, 40, 32);        // minor column x avenue row 8
    EXPECT_EQ(a.code, 0u);
    EXPECT_EQ(a.index, 3u + 41u * 8u);
    EXPECT_EQ(a.type, 4);
    a = goc::core::road_vertex_assign(199, 159, ax, ay, 40, 32);      // the far corner
    EXPECT_EQ(a.code, 0u);
    EXPECT_EQ(a.index, 40u + 41u * 32u);
    EXPECT_EQ(a.type, 14);
    EXPECT_EQ(goc::core::road_vertex_type_flags(0), 5u | (5u << 3));
    EXPECT_EQ(goc::core::road_vertex_type_flags(9), 1u | (2u << 3));
    EXPECT_EQ(goc::core::road_vertex_type_flags(12), 1u | (1u << 3));
    EXPECT_EQ(goc::core::road_vertex_type_flags(16), 0u);
}

// The stock scenes carry 0x673970's output: every road-junction cell's saved +0x30 word (code
// and vertex index) equals road_vertex_assign at its own cell, the vertex it names is present,
// and every present vertex whose creating cell is a junction cell holds the type that cell
// registers.
GOC_TEST(gaptraffic_scene_road_words_match_0x673970) {
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios")) { std::printf("  (skipped: no install)\n"); return; }
    for (const char* scene : {"Scene1", "Scene5"}) {
        auto g = scene_grid(scene);
        EXPECT(g.has_value());
        if (!g) continue;
        std::array<int, 4> ax{}, ay{};
        for (int i = 0; i < 4; ++i) {
            ax[static_cast<std::size_t>(i)] = g->avenue_col(i);
            ay[static_cast<std::size_t>(i)] = g->avenue_row(i);
        }
        const int w = static_cast<int>(g->width()), h = static_cast<int>(g->height());
        int roads = 0, code_bad = 0, index_bad = 0, absent = 0, gated = 0;
        for (const auto& c : g->cells()) {
            if (c.cls != goc::core::CellClass::Road) continue;
            ++roads;
            if ((c.claims & 0x10u) != 0) ++gated;
            const auto a = goc::core::road_vertex_assign(c.fine_col, c.fine_row, ax, ay, w, h);
            if (((c.word30 >> 2) & 7u) != a.code) ++code_bad;
            const std::uint32_t idx = (c.word30 >> 5) & 0x7FFu;
            if (idx != a.index) ++index_bad;
            if (idx >= g->road_vertices().size() || !g->road_vertices()[idx].present) ++absent;
        }
        int typed = 0, type_bad = 0;
        for (const auto& v : g->road_vertices()) {
            if (!v.present) continue;
            const goc::core::Cell* c = g->at(v.x, v.y);
            if (!c || c->cls != goc::core::CellClass::Road) continue;
            const auto a = goc::core::road_vertex_assign(v.x, v.y, ax, ay, w, h);
            if (a.type < 0) continue;
            ++typed;
            if (a.type != v.type || goc::core::road_vertex_type_flags(a.type) != (v.flags & 0x3Fu)) ++type_bad;
        }
        std::printf("  %s: %d road cells (%d gated), code %d / index %d off, %d absent; %d typed vertices, %d off\n",
                    scene, roads, gated, code_bad, index_bad, absent, typed, type_bad);
        EXPECT(roads > 0);
        EXPECT_EQ(code_bad, 0);
        EXPECT_EQ(index_bad, 0);
        EXPECT_EQ(absent, 0);
        EXPECT(typed > 0);
        EXPECT_EQ(type_bad, 0);
    }
}

namespace {

// A 40 x 40 type-0 world for 0x6145C0: claims / word30 per cell, vertex types, cell objects.
struct LookWorld : goc::core::MoverWorld {
    goc::core::VehicleMoverState* m = nullptr;
    std::vector<std::uint32_t> claims = std::vector<std::uint32_t>(1600, 0);
    std::vector<std::uint32_t> word30 = std::vector<std::uint32_t>(1600, 0);
    std::vector<std::uint8_t> type = std::vector<std::uint8_t>(1600, 0);
    std::vector<int> vtype = std::vector<int>(16, -1);
    std::vector<std::vector<goc::core::MoverCellObject>> objs = std::vector<std::vector<goc::core::MoverCellObject>>(1600);
    int rand_calls = 0;
    std::int32_t left = -2;
    static int at(int c, int r) { return r * 40 + c; }
    std::uint32_t* slot_claims(std::size_t i) override {
        const auto& s = m->slots[i];
        if (s.x == 0xFF || s.x >= 40 || s.y >= 40) return nullptr;
        return type[static_cast<std::size_t>(at(s.x, s.y))] == 0 ? &claims[static_cast<std::size_t>(at(s.x, s.y))] : nullptr;
    }
    std::uint32_t* claims_at(int c, int r, std::uint8_t& t) override {
        if (c < 0 || r < 0 || c >= 40 || r >= 40) return nullptr;
        t = type[static_cast<std::size_t>(at(c, r))];
        return &claims[static_cast<std::size_t>(at(c, r))];
    }
    std::uint32_t* cell_claims(int c, int r, std::uint8_t& t, std::uint32_t& w30) override {
        if (c < 0 || r < 0 || c >= 40 || r >= 40) return nullptr;
        t = type[static_cast<std::size_t>(at(c, r))];
        w30 = word30[static_cast<std::size_t>(at(c, r))];
        return &claims[static_cast<std::size_t>(at(c, r))];
    }
    int vertex_type(std::uint32_t i) override { return i < vtype.size() ? vtype[i] : -1; }
    void cell_objects(int c, int r, std::vector<goc::core::MoverCellObject>& out) override {
        out = objs[static_cast<std::size_t>(at(c, r))];
    }
    int rand(int id) override {
        EXPECT_EQ(id, 0x2F2);
        ++rand_calls;
        return 0x15;   // & 0xF = 5
    }
    void leave_vertex(std::int32_t v) override { left = v; }
};

MoverNode kind0(int col, int row, int sx, int sy, int dx, int dy) {
    MoverNode n;
    n.kind = 0;
    n.pos = {static_cast<std::uint16_t>(col), static_cast<std::uint16_t>(row), static_cast<std::int8_t>(sx),
             static_cast<std::int8_t>(sy)};
    n.dx = static_cast<std::uint8_t>(dx);
    n.dy = static_cast<std::uint8_t>(dy);
    return n;
}

}  // namespace

// 0x6145C0 on a straight leg: one slot per cell from the car to its kind-0 node (approach code
// 0x614100 = 10), the rest x = 0xFF; depth 5; the counters bumped (code 10 = bits 1 / 3 -> the
// 16-19 / 20-23 counters), the own nibble set; no leader -> rand(0x2F2) into +0x54 bits 3-6.
GOC_TEST(gaptraffic_lookahead_build_straight_0x6145C0) {
    VehicleMoverState m;
    LookWorld w;
    w.m = &m;
    m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
    const int leader = goc::core::mover_build_lookahead(m, w, 10, 10, 48, 72);
    EXPECT_EQ(leader, -1);
    EXPECT_EQ(static_cast<int>(m.b144), 5);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(static_cast<int>(m.slots[static_cast<std::size_t>(i)].x), 10 + i);
        EXPECT_EQ(static_cast<int>(m.slots[static_cast<std::size_t>(i)].y), 10);
        EXPECT_EQ(m.slots[static_cast<std::size_t>(i)].flags & 0x60Fu, 10u);
    }
    for (int i = 5; i < 12; ++i) EXPECT_EQ(static_cast<int>(m.slots[static_cast<std::size_t>(i)].x), 0xFF);
    EXPECT_EQ(w.claims[static_cast<std::size_t>(LookWorld::at(10, 10))], 0x11000Au);
    for (int c = 11; c <= 14; ++c) EXPECT_EQ(w.claims[static_cast<std::size_t>(LookWorld::at(c, 10))], 0x110000u);
    EXPECT_EQ(w.claims[static_cast<std::size_t>(LookWorld::at(15, 10))], 0u);
    EXPECT_EQ(w.rand_calls, 1);
    EXPECT_EQ((m.flags54 >> 3) & 0xFu, 5u);
    // A rebuild drops the old counts first (0x614400) and claims again: the same words.
    goc::core::mover_build_lookahead(m, w, 10, 10, 48, 72);
    EXPECT_EQ(w.claims[static_cast<std::size_t>(LookWorld::at(12, 10))], 0x110000u);
}

// A right-angle turn: the corner slot carries 0x614100's turn code (14) and turn class 1 in bits
// 9-10, the leg after it code 6 down to the second node.
GOC_TEST(gaptraffic_lookahead_build_turn_0x6145C0) {
    VehicleMoverState m;
    LookWorld w;
    w.m = &m;
    m.nodes = {kind0(14, 10, 48, 72, 1, 0), kind0(14, 6, 72, 30, 0, -1)};
    goc::core::mover_build_lookahead(m, w, 10, 10, 48, 72);
    for (int i = 0; i < 4; ++i) EXPECT_EQ(m.slots[static_cast<std::size_t>(i)].flags & 0x60Fu, 10u);
    EXPECT_EQ(static_cast<int>(m.slots[4].x), 14);
    EXPECT_EQ(static_cast<int>(m.slots[4].y), 10);
    EXPECT_EQ(m.slots[4].flags & 0x60Fu, 14u | 0x200u);
    for (int i = 5; i <= 8; ++i) {
        EXPECT_EQ(static_cast<int>(m.slots[static_cast<std::size_t>(i)].x), 14);
        EXPECT_EQ(static_cast<int>(m.slots[static_cast<std::size_t>(i)].y), 14 - i);
        EXPECT_EQ(m.slots[static_cast<std::size_t>(i)].flags & 0x60Fu, 6u);
    }
    EXPECT_EQ(static_cast<int>(m.slots[9].x), 0xFF);
}

// The leader: the first class 8 / 12 / 13 object with +79 on a claimed slot cell (cell nibble &
// slot nibble) in slots 1-2 (no rand draw then); a gated cell whose vertex type is 0..6 deepens
// the look to 9; a queued car whose new own cell is not gated leaves its vertex (+0x128 := -1).
GOC_TEST(gaptraffic_lookahead_build_leader_vertex_0x6145C0) {
    VehicleMoverState m;
    LookWorld w;
    w.m = &m;
    m.nodes = {kind0(20, 10, 48, 72, 1, 0)};
    w.claims[static_cast<std::size_t>(LookWorld::at(11, 10))] = 0x2;   // & slot code 10
    w.objs[static_cast<std::size_t>(LookWorld::at(11, 10))] = {{55, 13, 0}, {77, 12, 1}, {88, 8, 1}};
    w.claims[static_cast<std::size_t>(LookWorld::at(12, 10))] = 0x10;  // a gated junction cell
    w.word30[static_cast<std::size_t>(LookWorld::at(12, 10))] = 5u << 5;
    w.vtype[5] = 2;
    const int leader = goc::core::mover_build_lookahead(m, w, 10, 10, 48, 72);
    EXPECT_EQ(leader, 77);
    EXPECT_EQ(w.rand_calls, 0);
    EXPECT_EQ(static_cast<int>(m.b144), 9);
    EXPECT_EQ(w.claims[static_cast<std::size_t>(LookWorld::at(18, 10))], 0x110000u);   // slot 8 counted
    EXPECT_EQ(w.claims[static_cast<std::size_t>(LookWorld::at(19, 10))], 0u);          // slot 9 not
    // Slot 3 is too far for a leader.
    VehicleMoverState m2;
    LookWorld w2;
    w2.m = &m2;
    m2.nodes = {kind0(20, 10, 48, 72, 1, 0)};
    w2.claims[static_cast<std::size_t>(LookWorld::at(13, 10))] = 0x2;
    w2.objs[static_cast<std::size_t>(LookWorld::at(13, 10))] = {{66, 13, 1}};
    EXPECT_EQ(goc::core::mover_build_lookahead(m2, w2, 10, 10, 48, 72), -1);
    EXPECT_EQ(w2.rand_calls, 1);
    // The vertex leave: queued (+0x140 bit 6) on a gated own cell, rebuilt from an ungated one.
    VehicleMoverState m3;
    LookWorld w3;
    w3.m = &m3;
    m3.slots[0] = {10, 10, 0};
    w3.claims[static_cast<std::size_t>(LookWorld::at(10, 10))] = 0x10;
    m3.flags140 = 0x40;
    m3.vertex = 7;
    m3.nodes = {kind0(25, 20, 48, 72, 1, 0)};
    goc::core::mover_build_lookahead(m3, w3, 20, 20, 48, 72);
    EXPECT_EQ(w3.left, 7);
    EXPECT_EQ(m3.vertex, -1);
}

// A generated city: every junction cell 0x5382B0 pass 3 makes (vertex_gate) carries 0x6737A0's
// +0x2C bit 4 and 0x673970's +0x30 code / index for its own (x, y); the vertex it names exists, and
// each registered vertex holds the type its creating cell gives.
GOC_TEST(gaptraffic_generated_road_words_0x673970) {
    const fs::path root(GOC_GAME_ROOT);
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) { std::printf("  (no install - skip)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    const goc::core::CityGrid& g = r->grid;
    int gated = 0, bad = 0;
    for (const auto& c : g.cells()) {
        if (!c.vertex_gate) continue;
        ++gated;
        const auto a = goc::core::road_vertex_assign(c.fine_col, c.fine_row, r->avenue_cols, r->avenue_rows, 40, 32);
        const std::uint32_t idx = (c.word30 >> 5) & 0x7FFu;
        if ((c.claims & 0x10u) == 0 || ((c.word30 >> 2) & 7u) != a.code || idx != a.index ||
            idx >= g.road_vertices().size() || !g.road_vertices()[idx].present)
            ++bad;
    }
    int present = 0, typed_bad = 0;
    for (const auto& v : g.road_vertices()) {
        if (!v.present) continue;
        ++present;
        if (v.x == 0 && v.y == 0 && v.type == 0 && v.flags == 0) continue;   // created unregistered
        const auto a = goc::core::road_vertex_assign(v.x, v.y, r->avenue_cols, r->avenue_rows, 40, 32);
        if (a.type != v.type || goc::core::road_vertex_type_flags(a.type) != v.flags) ++typed_bad;
    }
    std::printf("  seed 7: %d junction cells, %d vertices\n", gated, present);
    EXPECT(gated > 0);
    EXPECT(present > 0);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(typed_bad, 0);
}

// ---- stage 4: the per-tick mover 0x611300 ----

namespace {

struct TickWorld : goc::core::MoverTickWorld {
    goc::core::VehicleMoverState* m = nullptr;
    std::vector<std::uint32_t> claims = std::vector<std::uint32_t>(1600, 0);
    std::vector<std::uint32_t> word30 = std::vector<std::uint32_t>(1600, 0);
    std::vector<goc::core::VertexQueue> verts = std::vector<goc::core::VertexQueue>(16);
    // Car 0 is this car: its +0x140 is the mover state's flags140 (one field in retail).
    struct Cars : goc::core::VertexCars {
        TickWorld* w = nullptr;
        std::vector<std::uint32_t> f = std::vector<std::uint32_t>(4, 0);
        std::vector<int> nx = std::vector<int>(4, -1), pv = std::vector<int>(4, -1);
        std::uint32_t& f140(int c) override { return c == 0 ? w->m->flags140 : f[static_cast<std::size_t>(c)]; }
        int& next(int c) override { return nx[static_cast<std::size_t>(c)]; }
        int& prev(int c) override { return pv[static_cast<std::size_t>(c)]; }
    } cars;
    TickWorld() { cars.w = this; }
    int rand_value = 1, rand_calls = 0, steps = 0, last_budget = -1, pruned = 0, leader_ts = 9;
    static std::size_t at(int c, int r) { return static_cast<std::size_t>(r * 40 + c); }
    std::uint32_t* slot_claims(std::size_t i) override {
        const auto& s = m->slots[i];
        return (s.x == 0xFF || s.x >= 40 || s.y >= 40) ? nullptr : &claims[at(s.x, s.y)];
    }
    std::uint32_t* claims_at(int c, int r, std::uint8_t& t) override { t = 0; return &claims[at(c, r)]; }
    std::uint32_t* cell_claims(int c, int r, std::uint8_t& t, std::uint32_t& w30) override {
        if (c < 0 || r < 0 || c >= 40 || r >= 40) return nullptr;
        t = 0;
        w30 = word30[at(c, r)];
        return &claims[at(c, r)];
    }
    int vertex_type(std::uint32_t i) override { return i < verts.size() ? verts[i].type : -1; }
    void cell_objects(int, int, std::vector<goc::core::MoverCellObject>& out) override { out.clear(); }
    int rand(int id) override {
        EXPECT_EQ(id, 0x2ED);
        ++rand_calls;
        return rand_value;
    }
    void leave_vertex(std::int32_t) override {}
    std::uint8_t scale() override { return 1; }
    void prune_followers() override { ++pruned; }
    void set_pos(const goc::core::MoverPos6&) override {}
    int seat_frame_count(std::int16_t, int, std::uint8_t) override { return 4; }
    int door_frame_count(int, int, std::uint8_t) override { return 3; }
    int leader_target_speed(int) override { return leader_ts; }
    goc::core::VertexQueue* vertex(std::int32_t i) override {
        return (i >= 0 && static_cast<std::size_t>(i) < verts.size()) ? &verts[static_cast<std::size_t>(i)] : nullptr;
    }
    goc::core::VertexCars& vertex_cars() override { return cars; }
    int self_car() override { return 0; }
    void step(int budget) override {
        ++steps;
        last_budget = budget;
    }
};

// An east-bound car on (10, 10) at sub_x `sx`, lookahead (10..12, 10), speed 3 of type record 0.
VehicleMoverState east_car(TickWorld& w, goc::core::MoverBody& b, std::int8_t sx) {
    VehicleMoverState m;
    m.heading = 4;
    m.speed = 3;
    m.speed_target = 3;
    goc::core::mover_build_vector(m, car_type());
    m.errand_present = true;
    for (int i = 0; i < 3; ++i) m.slots[static_cast<std::size_t>(i)] = {static_cast<std::uint8_t>(10 + i), 10, 10u};
    b.cls = 12;
    b.pos = {10, 10, sx, 72};
    (void)w;
    return m;
}

}  // namespace

// 0x611300 L309: the budget is +0x50 * scale plus one when rand(0x2ED) & 0x1F == 0 (one
// draw per moving car per tick), then 0x6121F0 runs with it; the K21 stop bit (+0x60 bit 7,
// unmounted), class 9 / 10, a seat frame not yet 0xFF, or no errand return before the draw.
GOC_TEST(gaptraffic_tick_budget_and_early_returns_0x611300) {
    TickWorld w;
    goc::core::MoverBody b;
    VehicleMoverState m = east_car(w, b, 20);
    w.m = &m;
    w.rand_value = 0x40;   // & 0x1F == 0
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(w.rand_calls, 1);
    EXPECT_EQ(w.steps, 1);
    EXPECT_EQ(w.last_budget, 3 + 1);
    EXPECT_EQ(w.pruned, 1);
    w.rand_value = 0x41;
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(w.last_budget, 3);
    const int draws = w.rand_calls;
    VehicleMoverState k = m;
    k.flags60 |= 0x80u;
    w.m = &k;
    goc::core::mover_tick_611300(k, b, w, car_type());
    k.flags60 = 0;
    k.errand_present = false;
    goc::core::mover_tick_611300(k, b, w, car_type());
    k.errand_present = true;
    goc::core::MoverBody seated = b;
    seated.seat_frame = {-1, 2};
    seated.seat_rate = {0, 0};
    goc::core::mover_tick_611300(k, seated, w, car_type());
    goc::core::MoverBody parked = b;
    parked.cls = 9;
    goc::core::mover_tick_611300(k, parked, w, car_type());
    EXPECT_EQ(w.rand_calls, draws);
    EXPECT_EQ(w.steps, 2);
    // Mounted (+0x54 bit 2), the stop bit does not hold the car.
    k.flags60 |= 0x80u;
    k.flags54 |= 4u;
    goc::core::mover_tick_611300(k, b, w, car_type());
    EXPECT_EQ(w.steps, 3);
}

// No claim ahead: the target speed is the type's byte 4 (+1 with +0x158 bit 2), the leader's
// +0x48 caps it, and the speed moves one step toward it; the rate is 2/3 on a diagonal.
GOC_TEST(gaptraffic_tick_speed_steps_0x611300) {
    TickWorld w;
    goc::core::MoverBody b;
    VehicleMoverState m = east_car(w, b, 20);
    w.m = &m;
    m.speed = 1;
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(static_cast<int>(m.speed_target), 3);
    EXPECT_EQ(static_cast<int>(m.speed), 2);
    EXPECT_EQ(static_cast<int>(m.rate), 2);
    m.flags158 |= 4u;   // only while mounted (clears it otherwise)
    m.flags54 |= 4u;
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(static_cast<int>(m.speed_target), 4);
    EXPECT_EQ(static_cast<int>(m.speed), 3);
    b.leader = 5;
    w.leader_ts = 2;
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(static_cast<int>(m.speed_target), 2);
    EXPECT_EQ(static_cast<int>(m.speed), 2);
    // A diagonal heading: the rate is (2 v + 2) / 3.
    b.leader = -1;
    m.flags54 = 0;
    m.heading = 2;
    goc::core::mover_build_vector(m, car_type());
    m.speed = 3;
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(static_cast<int>(m.speed), 3);
    EXPECT_EQ(static_cast<int>(m.rate), 2);
}

// A claimed next cell (slot nibble & cell nibble): 0x617540 decides. Inside the stopping distance
// it brakes (-1: the speed drops one); past the edge it clamps the sub and stops the car (0:
// speed and rate 0, no 0x6121F0).
GOC_TEST(gaptraffic_tick_claimed_cell_ahead_0x611300) {
    TickWorld w;
    goc::core::MoverBody b;
    VehicleMoverState m = east_car(w, b, 90);
    w.m = &m;
    w.claims[TickWorld::at(11, 10)] = 0x2;   // & slot code 10
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(static_cast<int>(m.speed), 2);   // 90 + 3 = 93 inside 95 - 9: brake
    EXPECT_EQ(w.steps, 1);
    m.speed = 3;
    m.rate = 3;
    b.pos.sx = 94;                             // 94 + 3 = 97 > 95: stop at the edge
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(static_cast<int>(b.pos.sx), 95);
    EXPECT_EQ(static_cast<int>(m.speed), 0);
    EXPECT_EQ(static_cast<int>(m.rate), 0);
    EXPECT_EQ(w.steps, 1);
}

// A placed car on the next cell (+0x2C bit 7) reached this tick (0x617490): a kind-1 node playing
// DRIVE_AROUND (script 5) is pushed at the car's own Pos6 with the head node's direction, and the
// step runs with the budget left after the edge.
GOC_TEST(gaptraffic_tick_drive_around_0x611300) {
    TickWorld w;
    goc::core::MoverBody b;
    VehicleMoverState m = east_car(w, b, 93);
    w.m = &m;
    w.claims[TickWorld::at(11, 10)] = 0x80;
    w.rand_value = 0x40;   // budget 4
    m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(m.nodes.size(), std::size_t{2});
    EXPECT_EQ(static_cast<int>(m.nodes[0].kind), 1);
    EXPECT_EQ(static_cast<int>(m.nodes[0].word8), 5);
    EXPECT(m.nodes[0].pos == (goc::core::MoverPos6{10, 10, 95, 72}));
    EXPECT_EQ(static_cast<int>(m.nodes[0].dx), 1);
    EXPECT_EQ(w.last_budget, 2);
}

// Approaching a gated junction cell: the request takes the next cell's approach code (+0x30 bits
// 2-3), turn class 0 -> turn 1, the lane by x % 5 / sub_x on a type-0 vertex, +0x128 the vertex;
// 0x47CB50 queues it and grants it, so no edge test holds the car.
GOC_TEST(gaptraffic_tick_junction_request_0x611300) {
    TickWorld w;
    goc::core::MoverBody b;
    VehicleMoverState m = east_car(w, b, 20);
    w.m = &m;
    b.pos = {11, 10, 20, 72};   // x % 5 = 1, sub_x < 48: lane 1
    w.claims[TickWorld::at(11, 10)] = 0x10;
    w.word30[TickWorld::at(11, 10)] = (3u << 5) | (0u << 2);
    w.verts[3].type = 0;
    goc::core::mover_tick_611300(m, b, w, car_type());
    EXPECT_EQ(m.vertex, 3);
    EXPECT_EQ(m.flags140 & 0x3Fu, 1u | (1u << 4));
    EXPECT_EQ(m.flags140 & 0xC0u, 0xC0u);   // queued and granted
    EXPECT_EQ(w.verts[3].head, 0);
    EXPECT_EQ(w.steps, 1);
    EXPECT_EQ(static_cast<int>(m.speed), 3);
}

// ---- stage 5a: node-list builders and the arrival routines ----

// 0x5F6410: U_TURN only when exactly one of col / row differs, then PARK, then the kind-2 arrival
// node carrying +8 = a3, +9 = a4; 0x5F62E0 appends PULL_OUT; 0x5F7E30 copies through 0x5F7DC0.
GOC_TEST(gaptraffic_node_builders_0x5F6410_0x5F62E0_0x5F7E30) {
    VehicleMoverState m;
    const goc::core::MoverPos6 tgt{10, 12, 72, 30};
    goc::core::mover_park_nodes(m, tgt, 1, 30, goc::core::MoverPos6{10, 10, 48, 48});
    EXPECT_EQ(m.nodes.size(), std::size_t{3});
    EXPECT_EQ(static_cast<int>(m.nodes[0].kind), 1);
    EXPECT_EQ(static_cast<int>(m.nodes[0].word8), 4);
    EXPECT_EQ(static_cast<int>(m.nodes[1].word8), 2);
    EXPECT_EQ(static_cast<int>(m.nodes[2].kind), 2);
    EXPECT_EQ(static_cast<int>(m.nodes[2].word8), 1 | (30 << 8));
    EXPECT(m.nodes[2].pos == tgt);
    VehicleMoverState d;
    goc::core::mover_park_nodes(d, tgt, 0, 0, goc::core::MoverPos6{11, 10, 48, 48});   // both differ
    EXPECT_EQ(d.nodes.size(), std::size_t{2});
    VehicleMoverState s;
    goc::core::mover_park_nodes(s, tgt, 0, 0, tgt);                                    // same cell
    EXPECT_EQ(s.nodes.size(), std::size_t{2});
    goc::core::mover_push_pull_out(s, goc::core::MoverPos6{3, 4, 5, 6});
    EXPECT_EQ(static_cast<int>(s.nodes.back().kind), 1);
    EXPECT_EQ(static_cast<int>(s.nodes.back().word8), 3);
    MoverNode k3;
    k3.kind = 3;
    k3.word8 = 0x1234;
    k3.d12 = 77;
    k3.dx = 1;
    MoverNode k1;
    k1.kind = 1;
    k1.word8 = 11;
    VehicleMoverState c;
    goc::core::mover_append_nodes(c, {k3, k1});
    EXPECT_EQ(c.nodes.size(), std::size_t{2});
    EXPECT_EQ(static_cast<int>(c.nodes[0].word8), 0);   // 0x5F7DC0 copies +8 only for kinds 0 / 1 / 2
    EXPECT_EQ(c.nodes[0].d12, 77u);
    EXPECT_EQ(static_cast<int>(c.nodes[0].dx), 1);
    EXPECT_EQ(static_cast<int>(c.nodes[1].word8), 11);
}

namespace {

struct RouteWorld : goc::core::MoverRouteWorld {
    std::vector<std::uint32_t> claims = std::vector<std::uint32_t>(1600, 0);
    int code = 0;
    std::vector<bool> flags;   // successive resolve flags
    std::size_t resolves = 0;
    int builds = 0;
    bool clear_on_build = false;
    goc::core::MoverPos6 found{20, 20, 24, 72};
    static std::size_t at(int c, int r) { return static_cast<std::size_t>(r * 40 + c); }
    std::uint32_t* slot_claims(std::size_t) override { return nullptr; }
    std::uint32_t* claims_at(int c, int r, std::uint8_t& t) override { t = 0; return &claims[at(c, r)]; }
    std::uint32_t* cell_claims(int c, int r, std::uint8_t& t, std::uint32_t& w30) override {
        if (c < 0 || r < 0 || c >= 40 || r >= 40) return nullptr;
        t = 0;
        w30 = 0;
        return &claims[at(c, r)];
    }
    int vertex_type(std::uint32_t) override { return -1; }
    void cell_objects(int, int, std::vector<goc::core::MoverCellObject>& out) override { out.clear(); }
    int rand(int) override { return 0; }
    void leave_vertex(std::int32_t) override {}
    int cell_code(int, int) override { return code; }
    bool resolve_6161E0(const goc::core::MoverPos6&, goc::core::MoverPos6& out, bool& flag, int) override {
        out = found;
        flag = resolves < flags.size() ? flags[resolves] : false;
        ++resolves;
        return true;
    }
    void build_route_618360(VehicleMoverState& m, const goc::core::MoverPos6&, goc::core::MoverPos6&) override {
        ++builds;
        if (clear_on_build) m.nodes.clear();
    }
};

}  // namespace

// 0x615730 (mounted): a found resolve moves +0x12C (old cell loses bits 5-7, the new one gains
// bit 6, bit 5 when mounted) and sets +0x158 bit 1; a lane-code cell clears +0x158 bit 0 first.
// 0x615970 (unmounted) moves the target only when the flag is still clear after the route build,
// and with an emptied list plays the park nodes (a3 = 1, a4 = 30) in state 6.
GOC_TEST(gaptraffic_arrival_0x615730_0x615970) {
    goc::core::MoverBody b;
    b.pos = {10, 10, 48, 48};
    {
        VehicleMoverState m;
        RouteWorld w;
        m.flags54 = 4;
        m.target = {5, 5, 0, 0};
        w.claims[RouteWorld::at(5, 5)] = 0xF0;
        m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
        w.flags = {true};
        goc::core::mover_arrive_mounted_615730(m, b, w);
        EXPECT(m.target == w.found);
        EXPECT_EQ(w.claims[RouteWorld::at(5, 5)], 0x10u);
        EXPECT_EQ(w.claims[RouteWorld::at(20, 20)], 0x60u);
        EXPECT_EQ(m.flags158 & 3u, 2u);
        EXPECT_EQ(w.builds, 0);
        // Already arrived (+0x158 bit 1): bit 0 is not set again, nothing else happens.
        const std::size_t before = w.resolves;
        goc::core::mover_arrive_mounted_615730(m, b, w);
        EXPECT_EQ(w.resolves, before);
    }
    {
        VehicleMoverState m;
        RouteWorld w;
        m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
        w.flags = {false, false};
        goc::core::mover_arrive_mounted_615730(m, b, w);   // neither resolve flags: two builds, no move
        EXPECT_EQ(w.builds, 2);
        EXPECT_EQ(static_cast<int>(m.target.col), 0xFFFF);
    }
    {
        VehicleMoverState m;
        RouteWorld w;
        m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
        w.flags = {true};
        goc::core::mover_arrive_615970(m, b, w);
        EXPECT_EQ(static_cast<int>(m.target.col), 0xFFFF);   // found at once: no move
        EXPECT_EQ(m.flags158 & 2u, 2u);
        VehicleMoverState m2;
        RouteWorld w2;
        m2.nodes = {kind0(14, 10, 48, 72, 1, 0)};
        w2.flags = {false, false};
        w2.clear_on_build = true;
        goc::core::mover_arrive_615970(m2, b, w2);
        EXPECT(m2.target == w2.found);
        EXPECT_EQ(w2.claims[RouteWorld::at(20, 20)], 0x40u);   // not mounted: no bit 5
        EXPECT_EQ(m2.nodes.size(), std::size_t{2});            // PARK + the arrival node
        EXPECT_EQ(static_cast<int>(m2.nodes[1].word8), 1 | (30 << 8));
        EXPECT_EQ(static_cast<int>(m2.state), 6);
    }
}

// ---- stage 5b: the step executor 0x6121F0 ----

namespace {

struct StepWorld : goc::core::MoverStepWorld {
    VehicleMoverState* m = nullptr;
    std::vector<std::uint32_t> claims = std::vector<std::uint32_t>(1600, 0);
    std::vector<int> codes = std::vector<int>(1600, 3);   // east lanes
    std::vector<goc::core::VertexQueue> verts = std::vector<goc::core::VertexQueue>(4);
    struct Cars : goc::core::VertexCars {
        std::uint32_t f = 0;
        int n = -1, p = -1;
        std::uint32_t& f140(int) override { return f; }
        int& next(int) override { return n; }
        int& prev(int) override { return p; }
    } cars;
    int rand_value = 0x85;
    std::vector<int> rand_ids;
    int set_pos_calls = 0, arrived = 0, notified = 0, builds = 0, plans = 0;
    bool arrival_result = true;
    std::vector<goc::core::MoverPos6> picks;   // pick_lane_point answers, in order
    std::size_t pick_i = 0;
    goc::core::MoverPos6 route_from, route_to, last_set_pos;
    std::uint16_t front_word_at_build = 0;
    static std::size_t at(int c, int r) { return static_cast<std::size_t>(r * 40 + c); }
    static bool in(int c, int r) { return c >= 0 && r >= 0 && c < 40 && r < 40; }
    std::uint32_t* slot_claims(std::size_t i) override {
        const auto& s = m->slots[i];
        return (s.x == 0xFF || !in(s.x, s.y)) ? nullptr : &claims[at(s.x, s.y)];
    }
    std::uint32_t* claims_at(int c, int r, std::uint8_t& t) override {
        t = 0;
        return in(c, r) ? &claims[at(c, r)] : nullptr;
    }
    std::uint32_t* cell_claims(int c, int r, std::uint8_t& t, std::uint32_t& w30) override {
        t = 0;
        w30 = 0;
        return in(c, r) ? &claims[at(c, r)] : nullptr;
    }
    int vertex_type(std::uint32_t) override { return -1; }
    void cell_objects(int, int, std::vector<goc::core::MoverCellObject>& out) override { out.clear(); }
    int rand(int id) override {
        rand_ids.push_back(id);
        return rand_value;
    }
    void leave_vertex(std::int32_t) override {}
    std::uint8_t scale() override { return 1; }
    void prune_followers() override {}
    void set_pos(const goc::core::MoverPos6& p) override {
        ++set_pos_calls;
        last_set_pos = p;
    }
    int seat_frame_count(std::int16_t, int, std::uint8_t) override { return 4; }
    int door_frame_count(int, int, std::uint8_t) override { return 3; }
    int leader_target_speed(int) override { return 9; }
    goc::core::VertexQueue* vertex(std::int32_t) override { return nullptr; }
    goc::core::VertexCars& vertex_cars() override { return cars; }
    int self_car() override { return 0; }
    void step(int) override {}
    int cell_code(int c, int r) override { return in(c, r) ? codes[at(c, r)] : -1; }
    bool resolve_6161E0(const goc::core::MoverPos6& from, goc::core::MoverPos6& out, bool& flag, int) override {
        out = from;
        flag = true;
        return true;
    }
    void build_route_618360(VehicleMoverState& mv, const goc::core::MoverPos6& from, goc::core::MoverPos6& to) override {
        ++builds;
        route_from = from;
        route_to = to;
        front_word_at_build = mv.nodes.empty() ? 0xFFFF : mv.nodes.front().word8;
        MoverNode hold;
        hold.kind = 3;
        mv.nodes.push_back(hold);
    }
    const VehicleScriptTable* table = nullptr;
    const VehicleScriptTable* scripts() override { return table; }
    void journey_617090(VehicleMoverState&) override {}
    bool arrival_5F5BE0(goc::core::MoverPos6& probe, const goc::core::MoverPos6& to) override {
        if (arrival_result) probe = to;
        return arrival_result;
    }
    goc::core::MoverPos6 pick_lane_point(const goc::core::MoverPos6&) override { return picks[pick_i++]; }
    void plan_5F2F60(VehicleMoverState&, const goc::core::MoverPos6&, goc::core::MoverPos6&, int, int, int) override { ++plans; }
    void notify_riders() override { ++notified; }
    void set_arrived() override { ++arrived; }
    std::uint32_t* errand_flags() override { return nullptr; }
    bool errand_line_609200() override { return true; }
    void errand_6177A0(VehicleMoverState&) override {}
    bool errand_vehicle(goc::core::MoverPos6&, int&, std::vector<MoverNode>&) override { return false; }
};

MoverNode node_of(std::uint8_t kind, int col, int row, std::uint16_t word8) {
    MoverNode n;
    n.kind = kind;
    n.pos = {static_cast<std::uint16_t>(col), static_cast<std::uint16_t>(row), 48, 72};
    n.word8 = word8;
    return n;
}

}  // namespace

// 0x6121F0 case 2: the first visit holds the own cell (+0x2C bit 7 on, bit 6 off), state
// 0; +8 == 1 counts +9 down by the scale and spends the budget; at +9 <= scale an unset slot 0 takes
// the own cell with the lane nibble (code 3 -> 10 = bits 3 / 1, counters 20-23 / 16-19), a non-zero
// counter waits, zero counters pull out (pop, bit 7 off, counters bumped, wait +0x5E = 32), and the
// next iteration's wait test returns with +0x5E counted down.
GOC_TEST(gaptraffic_step_park_wait_and_pull_out_0x6121F0) {
    StepWorld w;
    VehicleMoverState m;
    w.m = &m;
    goc::core::MoverBody b;
    b.pos = {10, 10, 48, 72};
    m.nodes = {node_of(2, 10, 10, static_cast<std::uint16_t>(1 | (5 << 8)))};
    w.claims[StepWorld::at(10, 10)] = 0x40u;
    EXPECT_EQ(goc::core::mover_step_6121F0(m, b, w, car_type(), 10), 0);
    EXPECT_EQ(w.claims[StepWorld::at(10, 10)] & 0xC0u, 0x80u);
    EXPECT_EQ(static_cast<int>(m.state), 0);
    EXPECT_EQ(static_cast<int>(m.nodes[0].word8), 1 | (4 << 8));
    EXPECT_EQ(w.notified, 0);   // not mounted
    // +9 = 0 now; a counter on the selected bits holds the car.
    m.nodes[0].word8 = 1;
    w.claims[StepWorld::at(10, 10)] |= 1u << 16;
    m.nodes.push_back(node_of(3, 10, 10, 0));
    EXPECT_EQ(goc::core::mover_step_6121F0(m, b, w, car_type(), 10), 0);
    EXPECT_EQ(static_cast<int>(m.slots[0].x), 10);
    EXPECT_EQ(m.slots[0].flags & 0xFu, 10u);
    EXPECT_EQ(m.nodes.size(), std::size_t{2});
    // Counters clear: pull out.
    w.claims[StepWorld::at(10, 10)] &= ~(1u << 16);
    EXPECT_EQ(goc::core::mover_step_6121F0(m, b, w, car_type(), 10), 0);
    EXPECT_EQ(m.nodes.size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(m.nodes[0].kind), 3);
    EXPECT_EQ(w.claims[StepWorld::at(10, 10)] & 0x80u, 0u);
    EXPECT_EQ(w.claims[StepWorld::at(10, 10)] & 0xFF0000u, 0x110000u);
    EXPECT_EQ(static_cast<int>(m.wait), 31);
    EXPECT(w.rand_ids.empty());
}

// 0x6121F0 errand 0, state 0 then LABEL_116: unmounted, PULL_OUT goes on at +0x12C and
// becomes PULL_OUT_2 (script 9) when the cell one step along the heading is a free type-0 lane
// (+0x2C & 0x8F == 0); the own cell drops bit 7; state 1; targets are drawn until both axes differ
// from the car's and the cell holds no bits 5-7; then 0x618360 from the car to that target.
GOC_TEST(gaptraffic_step_errand0_pull_out_and_resolve_0x6121F0) {
    StepWorld w;
    VehicleMoverState m;
    w.m = &m;
    goc::core::MoverBody b;
    b.pos = {10, 10, 48, 72};
    m.heading = 4;   // N / 4 of 16: east, so the step cell is (11, 10)
    m.errand_present = true;
    m.errand_tag = 0;
    m.state = 0;
    m.target = {10, 10, 48, 72};
    w.claims[StepWorld::at(10, 10)] = 0x80u;
    w.claims[StepWorld::at(15, 20)] = 0x40u;
    w.picks = {{10, 20, 24, 72}, {15, 10, 24, 72}, {15, 20, 24, 72}, {16, 21, 24, 72}};
    goc::core::mover_step_6121F0(m, b, w, car_type(), 10);
    EXPECT_EQ(w.pick_i, std::size_t{4});
    EXPECT_EQ(w.builds, 1);
    EXPECT(w.route_to == (goc::core::MoverPos6{16, 21, 24, 72}));
    EXPECT(w.route_from == b.pos);
    EXPECT_EQ(static_cast<int>(w.front_word_at_build), 9);
    EXPECT_EQ(w.claims[StepWorld::at(10, 10)] & 0x80u, 0u);
    EXPECT_EQ(static_cast<int>(m.state), 1);
    // The PULL_OUT played (no script table: it ends at once) and the hold node spent the budget.
    EXPECT_EQ(m.nodes.size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(m.nodes[0].kind), 3);
    // A claimed step cell keeps script 3.
    StepWorld w2;
    VehicleMoverState m2 = VehicleMoverState{};
    w2.m = &m2;
    m2.heading = 4;
    m2.errand_present = true;
    m2.target = {10, 10, 48, 72};
    w2.claims[StepWorld::at(11, 10)] = 0x01u;
    w2.picks = {{16, 21, 24, 72}};
    goc::core::MoverBody b2;
    b2.pos = {10, 10, 48, 72};
    goc::core::mover_step_6121F0(m2, b2, w2, car_type(), 10);
    EXPECT_EQ(static_cast<int>(w2.front_word_at_build), 3);
}

// 0x6121F0 errand 0, state 4: own cell free and 0x5F5BE0 true -> the park nodes at the
// target with a3 = 1 and a4 = (rand(0x2EF) & 0x7F) + 64 (unmounted), state 6; the loop then plays PARK
// and parks on the kind-2 node (state 0, +9 counted down by the scale).
GOC_TEST(gaptraffic_step_errand0_state4_parks_0x6121F0) {
    StepWorld w;
    VehicleMoverState m;
    w.m = &m;
    goc::core::MoverBody b;
    b.pos = {10, 10, 48, 72};
    m.errand_present = true;
    m.state = 4;
    m.target = {10, 10, 72, 72};
    goc::core::mover_step_6121F0(m, b, w, car_type(), 10);
    EXPECT_EQ(w.rand_ids.size(), std::size_t{1});
    EXPECT_EQ(w.rand_ids[0], 0x2EF);
    EXPECT_EQ(m.nodes.size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(m.nodes[0].kind), 2);
    EXPECT_EQ(static_cast<int>(m.nodes[0].word8), 1 | ((5 + 64 - 1) << 8));
    EXPECT_EQ(static_cast<int>(m.state), 0);
    EXPECT_EQ(w.claims[StepWorld::at(10, 10)] & 0x80u, 0x80u);
    // A held own cell (bit 7) sends state 4 back to 1; the next iteration routes (LABEL_116) and,
    // the cell still held, goes back to 4 with no park nodes and no draw.
    StepWorld w2;
    VehicleMoverState m2;
    w2.m = &m2;
    m2.errand_present = true;
    m2.state = 4;
    w2.claims[StepWorld::at(10, 10)] = 0x80u;
    w2.picks = {{16, 21, 24, 72}};
    goc::core::mover_step_6121F0(m2, b, w2, car_type(), 10);
    EXPECT_EQ(w2.builds, 1);
    EXPECT_EQ(static_cast<int>(m2.state), 4);
    EXPECT(w2.rand_ids.empty());
}

// 0x6121F0: a mounted car whose 0x5F5BE0 finds it at the target stops (budget
// 0), sets +0x44 and tells its riders; errand 0 stores the car's own Pos6 in +0x12C, errand 4 the
// probe (the target).
GOC_TEST(gaptraffic_step_mounted_arrival_target_0x6121F0) {
    for (int e = 0; e < 2; ++e) {
        StepWorld w;
        VehicleMoverState m;
        w.m = &m;
        goc::core::MoverBody b;
        b.pos = {10, 10, 48, 60};
        m.flags54 = 4;
        m.errand_present = true;
        m.errand_tag = static_cast<std::uint8_t>(e == 0 ? 0 : 4);
        m.target = {10, 10, 72, 72};
        EXPECT_EQ(goc::core::mover_step_6121F0(m, b, w, car_type(), 10), 0);
        EXPECT_EQ(w.arrived, 1);
        EXPECT_EQ(w.notified, 1);
        EXPECT(m.target == (e == 0 ? b.pos : goc::core::MoverPos6{10, 10, 72, 72}));
        EXPECT(m.nodes.empty());
    }
}

// 0x6121F0: leaving the cell clears the nibble, moves the car (vt+4), rebuilds the lookahead
// and, unmounted and not class 8, draws rand(0x2F1); staying in the cell only writes the subs.
GOC_TEST(gaptraffic_step_cell_change_L214_0x6121F0) {
    for (int k = 0; k < 3; ++k) {
        StepWorld w;
        VehicleMoverState m;
        w.m = &m;
        goc::core::MoverBody b;
        b.cls = k == 1 ? 8 : 12;
        if (k == 2) m.flags54 = 4;
        b.pos = {10, 10, 90, 72};
        m.heading = 4;
        goc::core::mover_build_vector(m, car_type());
        m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
        goc::core::mover_step_6121F0(m, b, w, car_type(), 10);
        EXPECT_EQ(static_cast<int>(b.pos.col), 11);
        EXPECT_EQ(w.set_pos_calls, 1);
        EXPECT(w.last_set_pos == b.pos);
        EXPECT_EQ(static_cast<int>(m.slots[0].x), 11);   // the lookahead rebuilt from the new cell
        // 0x6145C0 draws rand(0x2F2) (no leader: a new gap), then L885 rand(0x2F1).
        EXPECT_EQ(w.rand_ids.size(), std::size_t{k == 0 ? 2u : 1u});
        EXPECT_EQ(w.rand_ids[0], 0x2F2);
        if (k == 0) EXPECT_EQ(w.rand_ids[1], 0x2F1);
    }
    StepWorld w;
    VehicleMoverState m;
    w.m = &m;
    goc::core::MoverBody b;
    b.pos = {10, 10, 40, 72};
    m.heading = 4;
    goc::core::mover_build_vector(m, car_type());
    m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
    goc::core::mover_step_6121F0(m, b, w, car_type(), 10);
    EXPECT_EQ(static_cast<int>(b.pos.col), 10);
    EXPECT_EQ(static_cast<int>(b.pos.sx), 50);
    EXPECT_EQ(w.set_pos_calls, 0);
    EXPECT(w.rand_ids.empty());
}

// 0x6121F0 case 1: at the cell edge with the slot-1 cell parked on (+0x2C
// bit 7), a DRIVE_AROUND (script 5) goes in front of the kind-0 head, and 0x6138A0 plays it from
// VehicleScript.vs (city+0x2590, always loaded in retail): the script spends the budget and is
// still running. Round 10's Scene1 spin was this edge with no table (the script ended at once,
// returned the budget unspent, and the next pass pushed it again); without a table the pass cap
// (kMoverPassCap) now ends the loop instead of hanging.
GOC_TEST(gaptraffic_step_drive_around_spends_budget_0x6121F0) {
    const auto scripts = VehicleScriptTable::load(GOC_GAME_ROOT);
    if (!scripts) { std::printf("  (skipped: no install)\n"); return; }
    const auto run = [&](const VehicleScriptTable* table, int& left) {
        StepWorld w;
        w.table = table;
        VehicleMoverState m;
        w.m = &m;
        m.heading = 4;   // east
        m.speed = m.rate = 3;
        goc::core::mover_build_vector(m, car_type());
        m.state = 4;
        m.errand_present = true;
        for (int i = 0; i < 3; ++i) m.slots[static_cast<std::size_t>(i)] = {static_cast<std::uint8_t>(10 + i), 10, 10u};
        w.claims[StepWorld::at(11, 10)] = 0x80u;   // the cell ahead holds a parked car
        goc::core::MoverBody b;
        b.cls = 12;
        b.pos = {10, 10, 95, 72};
        m.nodes = {kind0(14, 10, 48, 72, 1, 0)};
        left = goc::core::mover_step_6121F0(m, b, w, car_type(), 4);
        return m;
    };
    int left = -1;
    const VehicleMoverState m = run(&*scripts, left);
    EXPECT_EQ(left, 0);
    EXPECT_EQ(m.nodes.size(), std::size_t{2});
    EXPECT_EQ(static_cast<int>(m.nodes[0].kind), 1);
    EXPECT_EQ(static_cast<int>(m.nodes[0].word8), static_cast<int>(goc::data::kScriptDriveAround));
    EXPECT((m.flags54 & 2u) != 0);   // +0x54 bit 1: the script runs on
    // No table: the pass cap ends the loop (not fatal here) with the pushed script popped again.
    goc::core::mover_spin_fatal() = false;
    int left0 = -1;
    const VehicleMoverState m0 = run(nullptr, left0);
    goc::core::mover_spin_fatal() = true;
    EXPECT_EQ(left0, 0);
    EXPECT_EQ(m0.nodes.size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(m0.nodes[0].kind), 0);
    // West-bound, the round-9 Scene1 car (on the west edge, sx 0, the node three cells on).
    StepWorld ww;
    ww.table = &*scripts;
    VehicleMoverState mw;
    ww.m = &mw;
    mw.heading = 12;
    mw.speed = mw.rate = 3;
    goc::core::mover_build_vector(mw, car_type());
    mw.state = 4;
    mw.errand_present = true;
    for (int i = 0; i < 3; ++i) mw.slots[static_cast<std::size_t>(i)] = {static_cast<std::uint8_t>(12 - i), 10, 10u};
    ww.claims[StepWorld::at(11, 10)] = 0x80u;
    goc::core::MoverBody bw;
    bw.cls = 12;
    bw.pos = {12, 10, 0, 72};
    mw.nodes = {kind0(9, 10, 72, 72, -1, 0)};
    goc::core::mover_spin_fatal() = false;
    const int leftw = goc::core::mover_step_6121F0(mw, bw, ww, car_type(), 1);
    goc::core::mover_spin_fatal() = true;
    std::printf("  west: left %d nodes %zu head kind %d running %d pos (%d,%d,%d,%d) script %d step %d\n", leftw,
                mw.nodes.size(), mw.nodes.empty() ? -1 : static_cast<int>(mw.nodes[0].kind),
                static_cast<int>((mw.flags54 & 2u) != 0), static_cast<int>(bw.pos.col), static_cast<int>(bw.pos.row),
                static_cast<int>(bw.pos.sx), static_cast<int>(bw.pos.sy), static_cast<int>(mw.script_id),
                static_cast<int>(mw.script_step));
    EXPECT_EQ(leftw, 0);
    EXPECT_EQ(mw.nodes.size(), std::size_t{2});
}

// ---- wiring (round 6): TrafficSystem::set_retail_mover ----

namespace {

std::unique_ptr<goc::core::World> load_scene_world(const char* scene) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) return nullptr;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat"), std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

}  // namespace

// Scene1 with the retail mover on (0x611300 -> 0x6121F0 per ambient car over TrafficMoverWorld):
// every car carries the kind-0 errand (0x610F50 / the PCORE), the cars drive, every car stays on a
// type-0 cell, and no car that is neither stopped (K21, +0x60 bit 7) nor mounted (+0x54 bit 2: it
// holds at its target for its driver, 0x6121F0) stands still from tick 2,000 to 3,000.
GOC_TEST(gaptraffic_retail_mover_drives_scene1) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto scripts = VehicleScriptTable::load(GOC_GAME_ROOT);
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    ts.set_retail_mover(true, w->entities_mutable(), scripts ? &*scripts : nullptr);
    EXPECT(ts.retail_mover());
    const std::size_t n = ts.vehicle_count();
    std::vector<std::vector<std::uint32_t>> seen(n);
    std::vector<goc::core::MoverPos6> at2000(n);
    std::size_t errands = 0, off_road = 0;
    // r19 re-stage: an ambient car's errand only (a gang car gets one when a driver boards it, 0x617090
    // a police car likewise).
    std::size_t ambient = 0;
    for (std::size_t k = 0; k < n; ++k)
        if (!ts.car_is_gang(k) && !ts.car_is_police(k)) {
            ++ambient;
            errands += ts.car_mover(k).errand_present ? 1u : 0u;
        }
    for (int t = 0; t < 3000; t += 25) {
        w->debug_run_ticks(25);
        for (std::size_t k = 0; k < n; ++k) {
            const auto& e = w->entities().all()[ts.car_entity(k)];
            const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
            if (!c || c->type != 0) ++off_road;
            const std::uint32_t key = (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
            if (std::find(seen[k].begin(), seen[k].end(), key) == seen[k].end()) seen[k].push_back(key);
            if (t + 25 == 2000) at2000[k] = {e.fine_col, e.fine_row, e.sub_x, e.sub_y};
        }
    }
    std::size_t moved = 0, cells = 0, stalled = 0, stopped = 0, mounted = 0;
    for (std::size_t k = 0; k < n; ++k) {
        moved += seen[k].size() > 1 ? 1u : 0u;
        cells += seen[k].size();
        const auto& e = w->entities().all()[ts.car_entity(k)];
        const auto& m = ts.car_mover(k);
        if (m.flags60 & 0x80u) {
            ++stopped;
            continue;
        }
        if (m.flags54 & 4u) {   // mounted: at its target it holds for its driver (0x6121F0)
            ++mounted;
            continue;
        }
        if (at2000[k] == goc::core::MoverPos6{e.fine_col, e.fine_row, e.sub_x, e.sub_y}) {
            ++stalled;
            std::printf("  stalled car %zu at (%d, %d) state %d nodes %zu head %d speed %d\n", k, e.fine_col,
                        e.fine_row, m.state, m.nodes.size(), m.nodes.empty() ? -1 : m.nodes.front().kind, m.speed);
        }
    }
    std::printf("  cars %zu, errands %zu, moved %zu, distinct cells %zu, off-road samples %zu, plans %d, stopped %zu, "
                "mounted %zu, stalled %zu\n",
                n, errands, moved, cells, off_road, ts.plans_made(), stopped, mounted, stalled);
    EXPECT(n > 0);
    // r18 re-stage: the gang cars are on the mover too (0x663EF0) and carry no errand
    // (the ctor's +0x13C := 0, 0x60FCA0 L106; 0x614E10 sets none): every ambient car has one.
    EXPECT_EQ(errands, ambient);
    EXPECT(moved > 0);
    EXPECT_EQ(off_road, std::size_t{0});
    EXPECT_EQ(stalled, std::size_t{0});
}

// A generated city (seed 7, 40 x 32) with the retail mover on: its spawned cars carry no PCORE, so
// the switch seeds them as 0x610F50 does (errand 0, parked on their cell, +0x2C bit 7); they drive,
// stay on type-0 cells, and none that is neither stopped nor mounted stands still from tick 2,000
// to tick 3,000.
GOC_TEST(gaptraffic_retail_mover_drives_generated_city) {
    const fs::path root(GOC_GAME_ROOT);
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) { std::printf("  (no install - skip)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs), std::move(r->entities),
                             r->victory));
    const auto scripts = VehicleScriptTable::load(GOC_GAME_ROOT);
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    ts.set_retail_mover(true, w->entities_mutable(), scripts ? &*scripts : nullptr);
    const std::size_t n = ts.vehicle_count();
    std::size_t errands = 0, held = 0, ambient = 0;
    for (std::size_t k = 0; k < n; ++k) {
        // r19 re-stage: the ambient cars' errands only (a boarded gang / police car gets one, 0x617090).
        if (!ts.car_is_gang(k) && !ts.car_is_police(k)) {
            ++ambient;
            errands += ts.car_mover(k).errand_present && ts.car_mover(k).errand_tag == 0 ? 1u : 0u;
        }
        const auto& e = w->entities().all()[ts.car_entity(k)];
        held += (ts.retail_mover_world()->claims_at_cell(e.fine_col, e.fine_row) & 0x80u) ? 1u : 0u;
    }
    std::vector<goc::core::MoverPos6> at2000(n);
    std::vector<std::uint32_t> first(n);
    std::size_t off_road = 0;
    for (std::size_t k = 0; k < n; ++k) {
        const auto& e = w->entities().all()[ts.car_entity(k)];
        first[k] = (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
    }
    std::vector<std::uint8_t> moved(n, 0);
    for (int t = 0; t < 3000; t += 25) {
        w->debug_run_ticks(25);
        for (std::size_t k = 0; k < n; ++k) {
            const auto& e = w->entities().all()[ts.car_entity(k)];
            const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
            if (!c || c->type != 0) ++off_road;
            if (((static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col) != first[k]) moved[k] = 1;
            if (t + 25 == 2000) at2000[k] = {e.fine_col, e.fine_row, e.sub_x, e.sub_y};
        }
    }
    std::size_t nmoved = 0, stalled = 0, stopped = 0, mounted = 0;
    for (std::size_t k = 0; k < n; ++k) {
        nmoved += moved[k];
        const auto& e = w->entities().all()[ts.car_entity(k)];
        const auto& m = ts.car_mover(k);
        if (m.flags60 & 0x80u) { ++stopped; continue; }
        if (m.flags54 & 4u) { ++mounted; continue; }
        if (at2000[k] == goc::core::MoverPos6{e.fine_col, e.fine_row, e.sub_x, e.sub_y}) {
            ++stalled;
            std::printf("  stalled car %zu at (%d, %d) state %d nodes %zu head %d speed %d wait %d\n", k, e.fine_col,
                        e.fine_row, m.state, m.nodes.size(), m.nodes.empty() ? -1 : m.nodes.front().kind, m.speed,
                        m.wait);
        }
    }
    std::printf("  cars %zu, errand-0 %zu, held cells %zu, moved %zu, off-road %zu, stopped %zu, mounted %zu, "
                "stalled %zu\n",
                n, errands, held, nmoved, off_road, stopped, mounted, stalled);
    EXPECT(n > 0);
    // r18 re-stage: the gang cars on the mover carry no errand (0x60FCA0 L106; 0x614E10 sets none)
    // until a driver boards (r19: 0x617090); every ambient car has its kind-0 errand.
    EXPECT_EQ(errands, ambient);
    EXPECT(nmoved > 0);
    EXPECT_EQ(off_road, std::size_t{0});
    EXPECT_EQ(stalled, std::size_t{0});
}

// ---- Round 8: 0x618360 / 0x6161E0 and 0x5F2F60's post-passes 0x5F3560 / 0x5F31E0 ----

// 0x5F31E0: from the first kind-0 node, a kind-1 corner node (Pos6 {-1, -1, 48, 48}, +8 = 0 when an
// x step turns onto a y step of the same sign, 1 otherwise; for a y step turning onto x the other
// way round) goes between each pair whose steps change axis, and the first node of the pair is
// pulled back 48 px against its own step (0x609A00 normalised across the cell edge). A leading
// kind-1 node is skipped; a list under two nodes or without a kind-0 node returns 0.
GOC_TEST(gaptraffic_route_corner_nodes_0x5F31E0) {
    using goc::core::MoverNode;
    using goc::core::MoverPos6;
    auto node = [](std::uint8_t kind, std::uint16_t c, std::uint16_t r, std::int8_t sx, std::int8_t sy, int dx,
                   int dy, std::uint16_t w8 = 0) {
        MoverNode n;
        n.kind = kind;
        n.pos = MoverPos6{c, r, sx, sy};
        n.dx = static_cast<std::uint8_t>(dx);
        n.dy = static_cast<std::uint8_t>(dy);
        n.word8 = w8;
        return n;
    };
    std::vector<MoverNode> l{node(1, 9, 20, 48, 48, 0, 0, 3), node(0, 10, 20, 24, 48, 1, 0), node(0, 10, 25, 72, 48, 0, 1),
                             node(0, 15, 25, 72, 24, 1, 0), node(0, 18, 25, 72, 24, 1, 0)};
    EXPECT(goc::core::route_corner_nodes_5F31E0(l, MoverPos6{9, 20, 48, 48}));
    EXPECT_EQ(l.size(), std::size_t{7});
    EXPECT(l[0] == node(1, 9, 20, 48, 48, 0, 0, 3));
    EXPECT(l[1].pos == (MoverPos6{9, 20, 72, 48}));        // 24 - 48 = -24 -> col 9, sub 72
    EXPECT(l[2] == node(1, 0xFFFF, 0xFFFF, 48, 48, 0, 0, 0));   // +x onto +y: 0
    EXPECT(l[3].pos == (MoverPos6{10, 25, 72, 0}));        // 48 - 48 = 0, same row
    EXPECT(l[4] == node(1, 0xFFFF, 0xFFFF, 48, 48, 0, 0, 1));   // +y onto +x: 1
    EXPECT(l[5] == node(0, 15, 25, 72, 24, 1, 0));         // no turn: untouched
    EXPECT(l[6] == node(0, 18, 25, 72, 24, 1, 0));
    std::vector<MoverNode> neg{node(0, 10, 20, 72, 48, -1, 0), node(0, 10, 15, 72, 48, 0, -1)};
    EXPECT(goc::core::route_corner_nodes_5F31E0(neg, MoverPos6{}));
    EXPECT_EQ(neg.size(), std::size_t{3});
    EXPECT(neg[0].pos == (MoverPos6{11, 20, 24, 48}));     // 72 + 48 = 120 -> col 11, sub 24
    EXPECT_EQ(neg[1].word8, std::uint16_t{0});              // -x onto -y: 0
    std::vector<MoverNode> one{node(0, 10, 20, 48, 48, 1, 0)};
    EXPECT(!goc::core::route_corner_nodes_5F31E0(one, MoverPos6{}));
    std::vector<MoverNode> no0{node(1, 1, 1, 48, 48, 0, 0), node(2, 1, 1, 48, 48, 0, 0)};
    EXPECT(!goc::core::route_corner_nodes_5F31E0(no0, MoverPos6{}));
    EXPECT_EQ(no0.size(), std::size_t{2});
}

// 0x5F3560: a node that does not turn carries the previous node's subs (the first takes `from`'s);
// the tail takes the carried cross sub and 24 / 72 by its own step's sign; an x step turning onto a
// +y step on a code-0 cell sets sub_x 72; a missing / non-road cell or a code the turn refuses (code
// 1 for -x onto +y) stops the pass with 0 and leaves the rest unwritten.
GOC_TEST(gaptraffic_route_lane_subs_0x5F3560) {
    auto g = scene_grid("Scene1");
    if (!g) { std::printf("  (skipped: no install)\n"); return; }
    using goc::core::MoverNode;
    using goc::core::MoverPos6;
    int c0x = -1, c0y = -1, c1x = -1, c1y = -1, bx = -1, by = -1;
    for (std::uint32_t y = 5; y + 5 < g->fine_height(); ++y)
        for (std::uint32_t x = 5; x + 5 < g->fine_width(); ++x) {
            const goc::core::Cell* c = g->at(x, y);
            if (!c) continue;
            if (c->type == 0 && c->shape == 0 && c0x < 0) { c0x = static_cast<int>(x); c0y = static_cast<int>(y); }
            if (c->type == 0 && c->shape == 1 && c1x < 0) { c1x = static_cast<int>(x); c1y = static_cast<int>(y); }
            if (c->type != 0 && bx < 0) { bx = static_cast<int>(x); by = static_cast<int>(y); }
        }
    EXPECT(c0x >= 0 && c1x >= 0 && bx >= 0);
    if (c0x < 0 || c1x < 0 || bx < 0) return;
    auto node = [](int c, int r, int dx, int dy) {
        MoverNode n;
        n.pos = MoverPos6{static_cast<std::uint16_t>(c), static_cast<std::uint16_t>(r), 1, 2};
        n.dx = static_cast<std::uint8_t>(dx);
        n.dy = static_cast<std::uint8_t>(dy);
        return n;
    };
    goc::core::DefaultRng rng(5);
    const MoverPos6 from{0, 0, 30, 60};
    std::vector<MoverNode> straight{node(c0x, c0y, 1, 0), node(c0x + 3, c0y, 1, 0)};
    EXPECT(goc::core::route_lane_subs_5F3560(straight, from, *g, rng));
    EXPECT_EQ(int{straight[0].pos.sx}, 30);   // carried from `from`
    EXPECT_EQ(int{straight[0].pos.sy}, 60);
    EXPECT_EQ(int{straight[1].pos.sx}, 24);   // tail, +x: 24
    EXPECT_EQ(int{straight[1].pos.sy}, 60);   // the carried cross sub
    std::vector<MoverNode> turn{node(c0x, c0y, -1, 0), node(c0x, c0y + 3, 0, 1)};
    EXPECT(goc::core::route_lane_subs_5F3560(turn, from, *g, rng));
    EXPECT_EQ(int{turn[0].pos.sx}, 72);       // -x onto +y on code 0: 72
    EXPECT_EQ(int{turn[0].pos.sy}, 60);
    EXPECT_EQ(int{turn[1].pos.sx}, 72);       // tail, a y step: the carried sub_x, sub_y 24 for +y
    EXPECT_EQ(int{turn[1].pos.sy}, 24);
    std::vector<MoverNode> refused{node(c1x, c1y, -1, 0), node(c1x, c1y + 3, 0, 1)};
    EXPECT(!goc::core::route_lane_subs_5F3560(refused, from, *g, rng));
    EXPECT_EQ(int{refused[1].pos.sx}, 1);     // the pass stopped before the tail
    EXPECT_EQ(int{refused[1].pos.sy}, 2);
    std::vector<MoverNode> off{node(bx, by, 1, 0), node(bx + 3, by, 1, 0)};
    EXPECT(!goc::core::route_lane_subs_5F3560(off, from, *g, rng));
    EXPECT_EQ(int{off[0].pos.sx}, 1);
}

// 0x618360 on Scene1 (the retail mover on, car 0 selected): a leading kind-1 node survives and the
// rest of the old list goes; the new nodes come from 0x5F2F60 with its corner nodes (kind 1, Pos6
// {-1, -1, 48, 48}, +8 0 / 1, each between a pair of kind-0 nodes whose steps change axis); a park
// split leaves the copy of the tail last with +9 bit 0 and the tail one cell back along the step;
// +0x12C := to with +0x2C bit 6 moved from the old target's cell to the new one; a target on the
// car's own cell changes nothing.
GOC_TEST(gaptraffic_route_build_0x618360) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto scripts = VehicleScriptTable::load(GOC_GAME_ROOT);
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    ts.set_retail_mover(true, w->entities_mutable(), scripts ? &*scripts : nullptr);
    goc::core::TrafficMoverWorld& rw = *ts.retail_mover_world_mutable();
    goc::core::DefaultRng rng(11);
    std::size_t checked = 0, splits = 0, corners = 0;
    const std::size_t n = ts.vehicle_count();
    for (std::size_t k = 0; k + 1 < n && checked < 12; ++k) {
        rw.select_car(ts, w->entities_mutable(), rng, k);
        goc::core::VehicleMoverState& m = ts.car_mover_mutable(k);
        const goc::core::MoverPos6 car = rw.body().pos;
        const auto& far = w->entities().all()[ts.car_entity(n - 1 - k)];
        goc::core::MoverPos6 to{far.fine_col, far.fine_row, 48, 48};
        if (std::abs(int{to.col} - int{car.col}) + std::abs(int{to.row} - int{car.row}) < 10) continue;
        goc::core::MoverNode pull;
        pull.kind = 1;
        pull.pos = car;
        pull.word8 = 3;
        goc::core::MoverNode junk;
        junk.kind = 0;
        junk.pos = goc::core::MoverPos6{1, 1, 48, 48};
        m.nodes = {pull, junk, junk};
        m.target = car;
        // Same cell: nothing changes.
        goc::core::MoverPos6 same{car.col, car.row, 10, 10};
        rw.build_route_618360(m, car, same);
        EXPECT_EQ(m.nodes.size(), std::size_t{3});
        rw.build_route_618360(m, car, to);
        ++checked;
        // The kept head (its subs change only when the planner added nothing and it is the tail the
        // terminal fix reads, 0x5F2F60).
        EXPECT(!m.nodes.empty() && m.nodes[0].kind == 1 && m.nodes[0].word8 == 3 && m.nodes[0].pos.col == car.col &&
               m.nodes[0].pos.row == car.row);
        if (m.nodes.size() > 1) EXPECT(m.nodes[0] == pull);
        else std::printf("  car %zu: no planner nodes (kept head only)\n", k);
        for (std::size_t i = 1; i < m.nodes.size(); ++i) {
            const auto& nd = m.nodes[i];
            EXPECT(!(nd.pos == junk.pos && nd.kind == 0));
            if (nd.kind != 1) continue;
            ++corners;
            EXPECT(nd.pos == (goc::core::MoverPos6{0xFFFF, 0xFFFF, 48, 48}));
            EXPECT(nd.word8 <= 1);
            EXPECT(i + 1 < m.nodes.size());
            if (i + 1 >= m.nodes.size()) continue;
            const auto& a = m.nodes[i - 1];
            const auto& b = m.nodes[i + 1];
            EXPECT(a.kind == 0 && b.kind == 0);
            EXPECT((a.dx != 0 && b.dy != 0) || (a.dy != 0 && b.dx != 0));
        }
        if (m.nodes.size() >= 2 && (m.nodes.back().word8 & 0x100u) != 0) {
            ++splits;
            const auto& t = m.nodes.back();
            const auto& b = m.nodes[m.nodes.size() - 2];
            EXPECT(b.kind == 0 && b.dx == t.dx && b.dy == t.dy && (b.word8 & 0x100u) == 0);
            const int sdx = static_cast<std::int8_t>(t.dx), sdy = static_cast<std::int8_t>(t.dy);
            if (sdx != 0) EXPECT(b.pos.col == static_cast<std::uint16_t>(t.pos.col - sdx) && b.pos.row == t.pos.row);
            else EXPECT(b.pos.row == static_cast<std::uint16_t>(t.pos.row - sdy) && b.pos.col == t.pos.col);
        }
        EXPECT(m.target == to);
        EXPECT((rw.claims_at_cell(to.col, to.row) & 0x40u) != 0);
        if (!(to.col == car.col && to.row == car.row)) EXPECT((rw.claims_at_cell(car.col, car.row) & 0x40u) == 0);
    }
    std::printf("  routes %zu, corner nodes %zu, park splits %zu\n", checked, corners, splits);
    EXPECT(checked > 0);
    EXPECT(corners > 0);
}

// 0x6161E0 on Scene1: with a route, the walk's hit (flag stays 1) is a lane cell (code 0-3 / 8-B)
// free of +0x2C bits 5-7 whose partner cell is free or not a road; the list is cut after the node
// the hit lay before, that node takes the hit Pos6 and its +9 byte is cleared. With no kind-0 node
// it is the LABEL_109 spiral: flag 0, the list untouched.
GOC_TEST(gaptraffic_route_resolve_0x6161E0) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto scripts = VehicleScriptTable::load(GOC_GAME_ROOT);
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    ts.set_retail_mover(true, w->entities_mutable(), scripts ? &*scripts : nullptr);
    goc::core::TrafficMoverWorld& rw = *ts.retail_mover_world_mutable();
    const goc::core::CityGrid& g = *w->grid();
    goc::core::DefaultRng rng(13);
    std::size_t walks = 0, spirals = 0;
    const std::size_t n = ts.vehicle_count();
    auto lane_ok = [&](const goc::core::MoverPos6& p) {
        const goc::core::Cell* c = g.at(p.col, p.row);
        if (!c || c->type != 0) return false;
        if ((rw.claims_at_cell(p.col, p.row) & 0xE0u) != 0) return false;
        int px = p.col, py = p.row;
        switch (c->shape) {
        case 0: case 8: ++px; break;
        case 1: case 9: --px; break;
        case 2: case 0xA: ++py; break;
        case 3: case 0xB: --py; break;
        default: return false;
        }
        const goc::core::Cell* pc = g.at(static_cast<std::uint32_t>(px), static_cast<std::uint32_t>(py));
        return !pc || pc->type != 0 || (rw.claims_at_cell(px, py) & 0xE0u) == 0;
    };
    for (std::size_t k = 0; k + 1 < n && walks < 8; ++k) {
        rw.select_car(ts, w->entities_mutable(), rng, k);
        goc::core::VehicleMoverState& m = ts.car_mover_mutable(k);
        const goc::core::MoverPos6 car = rw.body().pos;
        // The empty list: the spiral.
        m.nodes.clear();
        goc::core::MoverPos6 out;
        bool flag = true;
        (void)rw.resolve_6161E0(car, out, flag, 1);
        EXPECT(!flag);
        EXPECT(m.nodes.empty());
        ++spirals;
        const auto& far = w->entities().all()[ts.car_entity(n - 1 - k)];
        goc::core::MoverPos6 to{far.fine_col, far.fine_row, 48, 48};
        rw.build_route_618360(m, car, to);
        const auto before = m.nodes;
        bool has0 = false;
        for (const auto& nd : before) has0 = has0 || nd.kind == 0;
        if (!has0) continue;
        flag = false;
        const bool r = rw.resolve_6161E0(car, out, flag, 0);
        if (!flag) {
            EXPECT(m.nodes == before);
            continue;
        }
        ++walks;
        EXPECT(r);
        EXPECT(lane_ok(out));
        EXPECT(!m.nodes.empty() && m.nodes.size() <= before.size());
        if (m.nodes.empty()) continue;
        EXPECT(m.nodes.back().pos == out);
        EXPECT((m.nodes.back().word8 & 0xFF00u) == 0);
        EXPECT(m.nodes.back().kind == 0);
        for (std::size_t i = 0; i + 1 < m.nodes.size(); ++i) EXPECT(m.nodes[i] == before[i]);
    }
    std::printf("  walk hits %zu, spirals %zu\n", walks, spirals);
    EXPECT(walks > 0);
}

// ---- round 11: the crossing scan, the weekly re-seat, the v239 save, the deep copy ----

namespace {

// Scene1 with the retail mover forced on through the default (bound inside World::load, as the
// game does), restored on scope exit.
struct RetailDefault {
    bool was = goc::core::TrafficSystem::retail_mover_default();
    RetailDefault() { goc::core::TrafficSystem::retail_mover_default() = true; }
    ~RetailDefault() { goc::core::TrafficSystem::retail_mover_default() = was; }
    RetailDefault(const RetailDefault&) = delete;
    RetailDefault& operator=(const RetailDefault&) = delete;
};

}  // namespace

// 0x5DC8C0 (05D/005DC8C0.txt) reads the cells' +0x2C claim counters: a north / south scan tests
// 0xF0F000 when the walker's sx <= 47, else 0xF0F00; an east / west scan byte 1 (0xFF00) when his
// sy <= 47, else 0xFF0000; the own cell first, then the cells ahead.
GOC_TEST(gaptraffic_crossing_scan_reads_claims_0x5DC8C0) {
    RetailDefault on;
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    EXPECT(ts.retail_mover());
    if (!ts.retail_mover()) return;
    auto& cw = ts.retail_mover_world_mutable()->claims_mutable();
    const auto* g = w->grid();
    const auto road = [&](int c, int r) {
        const goc::core::Cell* x = g->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return x && x->type == 0;
    };
    // A road cell with road to its north and its east.
    int col = -1, row = -1;
    for (int r = 10; r < static_cast<int>(g->fine_height()) - 10 && col < 0; ++r)
        for (int c = 10; c < static_cast<int>(g->fine_width()) - 10; ++c)
            if (road(c, r) && road(c, r - 1) && road(c + 1, r)) { col = c; row = r; break; }
    EXPECT(col >= 0);
    if (col < 0) return;
    const std::size_t fw = g->fine_width();
    const auto at = [&](int c, int r) -> std::uint32_t& { return cw[static_cast<std::size_t>(r) * fw + static_cast<std::size_t>(c)]; };
    const auto& mv = w->movement();
    std::fill(cw.begin(), cw.end(), 0u);
    EXPECT(!mv.debug_crossing_scan(col, row, 30, 50, 0, -1));
    // North scan, sx 30: 0xF0F000 counts, 0xF0F00 does not.
    at(col, row - 1) = 0x1000u;
    EXPECT(mv.debug_crossing_scan(col, row, 30, 50, 0, -1));
    EXPECT(!mv.debug_crossing_scan(col, row, 60, 50, 0, -1));
    at(col, row - 1) = 0x100000u;
    EXPECT(mv.debug_crossing_scan(col, row, 30, 50, 0, -1));
    at(col, row - 1) = 0x100u;
    EXPECT(!mv.debug_crossing_scan(col, row, 30, 50, 0, -1));
    EXPECT(mv.debug_crossing_scan(col, row, 60, 50, 0, -1));
    at(col, row - 1) = 0x10000u;
    EXPECT(mv.debug_crossing_scan(col, row, 60, 50, 0, -1));
    at(col, row - 1) = 0u;
    // East scan, sy 30: byte 1; sy 60: 0xFF0000.
    at(col + 1, row) = 0x100u;
    EXPECT(mv.debug_crossing_scan(col, row, 50, 30, 1, 0));
    EXPECT(!mv.debug_crossing_scan(col, row, 50, 60, 1, 0));
    at(col + 1, row) = 0x200000u;
    EXPECT(!mv.debug_crossing_scan(col, row, 50, 30, 1, 0));
    EXPECT(mv.debug_crossing_scan(col, row, 50, 60, 1, 0));
    at(col + 1, row) = 0u;
    // The own cell is tested first; the low byte (the nibble and the parked / target claims) never.
    at(col, row) = 0x1000u;
    EXPECT(mv.debug_crossing_scan(col, row, 30, 50, 0, -1));
    at(col, row) = 0xFFu;
    EXPECT(!mv.debug_crossing_scan(col, row, 30, 50, 0, -1));
    EXPECT(!mv.debug_crossing_scan(col, row, 50, 30, 1, 0));
}

// The weekly rollover on the retail mover (0x65FA00 @0x6603E2: 0x47F150 on every vertex; then
// 0x615B90 on the vans and the cars): every queue empty; every car's list freed, vertex -1, +0x140
// low byte 0, depth 12, links none, +0x4F / +0x4B / +0x4E 0, speeds typeRec[4] (+ +0x158 bit 2);
// a car with a lane-coded target stands on it at the code's seat and heading, the target cell
// holding +0x2C bit 7 and not bits 5 / 6; a mounted car never stops.
GOC_TEST(gaptraffic_weekly_reseat_0x615B90) {
    RetailDefault on;
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    EXPECT(ts.retail_mover());
    if (!ts.retail_mover()) return;
    w->debug_run_ticks(300);
    // Before: some car holds a list, a queue or a target claim (the walk has something to undo).
    std::size_t with_nodes = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) with_nodes += ts.car_mover(k).nodes.empty() ? 0u : 1u;
    EXPECT(with_nodes > 0);
    std::vector<goc::core::MoverPos6> before_target(ts.vehicle_count());
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) before_target[k] = ts.car_mover(k).target;
    goc::core::DefaultRng rng(0x615B90u);
    ts.weekly_reseat_walk(w->entities_mutable(), rng, nullptr);
    const auto* rw = ts.retail_mover_world();
    for (const auto& q : rw->vertex_queues()) {
        EXPECT_EQ(q.head, -1);
        EXPECT_EQ(q.tail, -1);
    }
    const auto& bank = goc::data::stock_traffic_type_records();
    std::size_t seated = 0, mounted_stopped = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        // r18 re-stage: 0x65FA00 runs vt+0x34 on the city's lists +0x23C / +0x25C (@0x660408 /
        // @0x660487), not on a gang's cars, which are on the mover's list since round 18, nor on the
        // police cars (0x56CD30 / 0x4F3C80's lists, round 19).
        if (ts.car_is_gang(k) || ts.car_is_police(k)) continue;
        const auto& m = ts.car_mover(k);
        const auto& e = w->entities().all()[ts.car_entity(k)];
        EXPECT(m.nodes.empty());
        EXPECT_EQ(m.vertex, -1);
        EXPECT_EQ(m.flags140 & 0xFFu, 0u);
        EXPECT_EQ(static_cast<int>(m.b144), 12);
        EXPECT_EQ(static_cast<int>(m.state), 0);
        EXPECT_EQ(static_cast<int>(m.bias), 0);
        EXPECT_EQ(static_cast<int>(m.b4e), 0);
        EXPECT_EQ(m.flags158 & 7u, 0u);
        EXPECT_EQ(m.flags60 & 0x40u, 0u);
        EXPECT_EQ(rw->next_links()[k], -1);
        EXPECT_EQ(rw->prev_links()[k], -1);
        const auto& t = bank[e.raw_tag == 12 ? 3u : std::min<std::size_t>(e.type_index, 2u)];
        EXPECT_EQ(static_cast<int>(m.speed), static_cast<int>(t.b[4]));
        EXPECT_EQ(static_cast<int>(m.speed_target), static_cast<int>(m.rate));
        if ((m.flags54 & 4u) != 0 && (m.flags60 & 0x80u) != 0) ++mounted_stopped;
        if (before_target[k].col == 0xFFFF || before_target[k].row == 0xFFFF) continue;
        const goc::core::Cell* c = w->grid()->at(m.target.col, m.target.row);
        if (!c || c->type != 0) continue;
        int sx = -1, sy = -1, hd = -1;
        const int n = t.b[0];
        switch (c->shape) {
            case 0: case 8: sx = 52; sy = 48; hd = n >> 1; break;
            case 1: case 9: sx = 44; sy = 48; hd = 0; break;
            case 2: case 10: sx = 48; sy = 52; hd = (3 * n) >> 2; break;
            case 3: case 11: sx = 48; sy = 44; hd = n >> 2; break;
            default: break;
        }
        if (hd < 0) continue;
        ++seated;
        EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(m.target.col));
        EXPECT_EQ(static_cast<int>(e.fine_row), static_cast<int>(m.target.row));
        EXPECT_EQ(static_cast<int>(e.sub_x), sx);
        EXPECT_EQ(static_cast<int>(e.sub_y), sy);
        EXPECT_EQ(static_cast<int>(m.heading), hd);
        EXPECT_EQ(static_cast<int>(e.facing), hd);
        const std::uint32_t cl = rw->claims_at_cell(m.target.col, m.target.row);
        EXPECT((cl & 0x80u) != 0);
    }
    std::printf("  cars %zu, with a list before %zu, seated on a lane target %zu\n", ts.vehicle_count(), with_nodes, seated);
    EXPECT(seated > 0);
    EXPECT_EQ(mounted_stopped, std::size_t{0});
}

// GOCS v239: a save holds the retail world (the claim words, the vertex queues, the links); a load
// binds it without re-seeding the cars and lays them over, so save -> load -> save is byte-stable
// and the loaded game runs the same ticks as the saved one. A copied TrafficSystem owns its own
// world (a deep copy, not an alias).
GOC_TEST(gaptraffic_retail_world_save_v239_and_copy) {
    RetailDefault on;
    EXPECT_EQ(goc::core::current_save_version(), 304u);   // simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(w->traffic().retail_mover());
    if (!w->traffic().retail_mover()) return;
    w->debug_run_ticks(400);
    const std::string a = goctest::temp_fixture("goc_gaptraffic_v239_a");
    const std::string b = goctest::temp_fixture("goc_gaptraffic_v239_b");
    EXPECT(goc::core::save_world_state(*w, "Scene1", a));
    auto w2 = load_scene_world("Scene1");
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", a));
    const auto* r1 = w->traffic().retail_mover_world();
    const auto* r2 = w2->traffic().retail_mover_world();
    EXPECT(r2 != nullptr);
    if (!r2) return;
    EXPECT(r1->claims() == r2->claims());
    EXPECT(r1->next_links() == r2->next_links());
    EXPECT(r1->prev_links() == r2->prev_links());
    EXPECT(r1->leaders() == r2->leaders());
    std::size_t queued = 0;
    for (std::size_t i = 0; i < r1->vertex_queues().size(); ++i) {
        const auto& q1 = r1->vertex_queues()[i];
        const auto& q2 = r2->vertex_queues()[i];
        EXPECT(q1.head == q2.head && q1.tail == q2.tail && q1.flags == q2.flags && q1.mask == q2.mask);
        queued += q1.head >= 0 ? 1u : 0u;
    }
    for (std::size_t k = 0; k < w->traffic().vehicle_count(); ++k)
        EXPECT(w->traffic().car_mover(k) == w2->traffic().car_mover(k));
    EXPECT(goc::core::save_world_state(*w2, "Scene1", b));
    {
        std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
        std::vector<char> ba{std::istreambuf_iterator<char>(fa), std::istreambuf_iterator<char>()};
        std::vector<char> bb{std::istreambuf_iterator<char>(fb), std::istreambuf_iterator<char>()};
        EXPECT(!ba.empty() && ba == bb);
    }
    // The loaded game replays the saved one.
    w->debug_run_ticks(300);
    w2->debug_run_ticks(300);
    std::size_t diff = 0;
    for (std::size_t k = 0; k < w->traffic().vehicle_count(); ++k) {
        const auto& e1 = w->entities().all()[w->traffic().car_entity(k)];
        const auto& e2 = w2->entities().all()[w2->traffic().car_entity(k)];
        if (e1.fine_col != e2.fine_col || e1.fine_row != e2.fine_row || e1.sub_x != e2.sub_x || e1.sub_y != e2.sub_y) ++diff;
    }
    std::printf("  queued vertices at the save %zu, cars apart after 300 ticks %zu\n", queued, diff);
    EXPECT_EQ(diff, std::size_t{0});
    // The deep copy.
    goc::core::TrafficSystem copy = w->traffic();
    EXPECT(copy.retail_mover_world() != nullptr);
    EXPECT(copy.retail_mover_world() != w->traffic().retail_mover_world());
    EXPECT(copy.retail_mover_world()->claims() == w->traffic().retail_mover_world()->claims());
    copy.retail_mover_world_mutable()->claims_mutable()[0] ^= 0x100u;
    EXPECT(copy.retail_mover_world()->claims()[0] != w->traffic().retail_mover_world()->claims()[0]);
    std::error_code ec;
    fs::remove(a, ec);
    fs::remove(b, ec);
}

// ---- gaptraffic round 14 ----

// 0x53B0A0 -> vt+0x30: the van's wrapper 0x605FE0 runs 0x610F50, then sets +0x50 / +0x49 := 3; the
// car's vt+0x30 is 0x610F50 itself (+0x50 / +0x49 := 4). A generated city's spawned fleet before
// its first tick: every van at 3 / 3, every car at 4 / 4, both with the typeRec[4] target.
GOC_TEST(gaptraffic_spawned_van_seeds_speed_3_0x605FE0) {
    const fs::path root(GOC_GAME_ROOT);
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) { std::printf("  (no install - skip)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs), std::move(r->entities),
                             r->victory));
    const goc::core::TrafficSystem& ts = w->traffic();
    EXPECT(ts.retail_mover());
    std::size_t vans = 0, cars = 0, bad = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        const auto& e = w->entities().all()[ts.car_entity(k)];
        if (e.source_section != goc::core::TrafficSystem::kAmbientSource) continue;
        const auto& m = ts.car_mover(k);
        const int want = e.raw_tag == 12 ? 3 : 4;
        (e.raw_tag == 12 ? vans : cars)++;
        if (m.speed != want || m.rate != want) ++bad;
    }
    std::printf("  spawned vans %zu cars %zu, wrong seed speeds %zu\n", vans, cars, bad);
    EXPECT(vans > 0u);
    EXPECT(cars > 0u);
    EXPECT_EQ(bad, std::size_t{0});
}

// 0x611300 on the retail mover: the parts (+0x18 / +0x1C / +0x20) are the
// entity's aux count / phases / directions; each tick a part steps by its direction up to the
// city+0x940 count - 1, and a car with any part not closed (0xFF) does not move. Closing the part
// (direction -1) lets it go again. World's own part stepper leaves these cars alone.
GOC_TEST(gaptraffic_open_part_holds_the_car_0x611300) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    EXPECT(ts.retail_mover());
    w->debug_run_ticks(200);
    // A moving, unstopped, unmounted car.
    std::size_t k = ts.vehicle_count();
    for (std::size_t i = 0; i < ts.vehicle_count() && k == ts.vehicle_count(); ++i) {
        const auto& m = ts.car_mover(i);
        if ((m.flags60 & 0x80u) == 0 && (m.flags54 & 4u) == 0 && m.speed > 0 && !m.nodes.empty()) k = i;
    }
    EXPECT(k < ts.vehicle_count());
    if (k >= ts.vehicle_count()) return;
    auto& e = w->entities_mutable().all_mutable()[ts.car_entity(k)];
    goc::core::VehicleAuxTable tab;
    tab.max.assign(64, {});
    for (auto& row : tab.max) row.assign(2, std::vector<std::uint8_t>(16, 3));   // 2 parts, 3 frames
    w->set_vehicle_aux_table(tab);
    goc::core::aux_init(e, w->vehicle_aux_table());
    w->debug_run_ticks(1);
    e.aux_dir[1] = 1;   // open part 1 (0x615240)
    const auto at = [&] { return std::make_pair(e.fine_col * 96 + e.sub_x, e.fine_row * 96 + e.sub_y); };
    w->debug_run_ticks(1);
    const auto held_at = at();
    EXPECT_EQ(static_cast<int>(e.aux_phase[1]), 0);   // -1 + 1 (one step per tick, not two)
    w->debug_run_ticks(10);
    EXPECT_EQ(static_cast<int>(e.aux_phase[1]), 2);   // stops at count - 1
    EXPECT_EQ(static_cast<int>(e.aux_dir[1]), 0);
    EXPECT(at() == held_at);                           // a part not closed holds the car
    e.aux_dir[1] = -1;   // close it (0x615260)
    w->debug_run_ticks(4);
    EXPECT_EQ(static_cast<int>(e.aux_phase[1]), -1);
    w->debug_run_ticks(60);
    EXPECT(at() != held_at);                           // closed: it drives on
}

// ---- Round 16, 0x53B0A0's per-car chain and 0x610F50's 0x6161E0 ----

namespace {

std::optional<goc::core::CityGenResult> r16_city(std::uint32_t seed) {
    const fs::path root(GOC_GAME_ROOT);
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
    if (!r) return std::nullopt;
    return r;
}

// 0x610F50: the seat subs and +0x4A by the seat's lane code (any other code: a2's subs, +0x4A 0).
bool r16_seat_pose(std::uint8_t code, int& sx, int& sy, int& facing) {
    switch (code) {
        case 0: case 8: sx = 52; sy = 48; facing = 8; return true;     // +0x4A = n >> 1 (south)
        case 1: case 9: sx = 44; sy = 48; facing = 0; return true;     // 0 (north)
        case 2: case 0xA: sx = 48; sy = 52; facing = 12; return true;  // 3n / 4 (west)
        case 3: case 0xB: sx = 48; sy = 44; facing = 4; return true;   // n / 4 (east)
        default: return false;
    }
}

}  // namespace

// 0x53B0A0, per car: rand(0x124) % 2; on a Pos6 (0x606340: -1, -1, 48, 48) 0x606AF0(0) (a
// destination building, no source), 0x6071E0 (its door onto pavement), 0x607B10 (the lane point); the
// constructor's draws (the base ctor 0x60FCA0 rand(0x2EB), then the van 0x605EB0
// rand(0x21F) % 4, the car 0x5FA280 rand(0x180) % 10); then vt+0x30 =
// 0x610F50: 0x6161E0 (mode 1; an empty route and +0x4A 0, so the spiral's first step is north, no draw)
// to a free seat, posed by its code, the cell held (+0x2C 0x80, which the next car's spiral reads), and
// rand(0x2EC) % 7 the stop roll. The chain is replayed on a twin stream car by car.
GOC_TEST(gaptraffic_spawn_chain_in_retail_draw_order_0x53B0A0_0x610F50) {
    auto r = r16_city(7);
    if (!r) { std::printf("  (no install - skip)\n"); return; }
    const goc::core::CityGrid& g = r->grid;
    goc::core::MovementSystem mv;
    mv.set_grid(&g);
    goc::core::CivilianDirector civ;
    civ.set_grid(&g);
    goc::core::TrafficSystem ts;
    ts.set_grid(&g);
    ts.set_movement(&mv);
    const auto door = [&](int& c, int& rr, int& sx, int& sy, goc::core::IRng& rng) {
        (void)civ.pos_door_exit(c, rr, sx, sy, mv, rng);
    };
    goc::core::EntityStore es;
    goc::core::Msvc1998Rng a(0x5EA7u), b(0x5EA7u);
    const std::size_t n = ts.spawn_ambient(es, a, door);
    EXPECT_EQ(n, goc::core::TrafficSystem::stock_traffic_target(g));
    EXPECT_EQ(es.size(), n);
    EXPECT(n > 20);
    const int w = static_cast<int>(g.fine_width());
    std::vector<std::uint8_t> held(static_cast<std::size_t>(w) * g.fine_height(), 0);
    const auto claimed = [&](int c, int rr) { return held[static_cast<std::size_t>(rr) * w + c] != 0; };
    std::size_t wrong = 0, hits = 0;
    for (std::size_t k = 0; k < n && k < es.size(); ++k) {
        const bool van = b.next_u32() % 2u == 0;   // rand(0x124)
        int bc = 0, br = 0;
        EXPECT(ts.pick_destination(nullptr, nullptr, b, bc, br));   // 0x606AF0(0)
        int c = bc, rr = br, sx = 48, sy = 48;
        door(c, rr, sx, sy, b);                                     // 0x6071E0
        goc::core::CarPos p;
        p.x = c;
        p.y = rr;
        p.sub_x = static_cast<std::uint8_t>(sx);
        p.sub_y = static_cast<std::uint8_t>(sy);
        goc::core::lane_point_607b10(g, p, b);                      // 0x607B10
        const std::uint32_t gap = b.next_u32();                     // 0x60FCA0 rand(0x2EB) (round 22)
        const std::uint32_t ctor = b.next_u32();                    // rand(0x21F) / rand(0x180)
        int fc = 0, fr = 0, lc = p.x, lr = p.y;
        const bool hit = goc::core::parking_spiral(g, p.x, p.y, 0, -1, claimed, fc, fr, lc, lr);
        if (!hit) { fc = lc; fr = lr; }   // 0x610F50 L49 ignores the return
        hits += hit ? 1u : 0u;
        held[static_cast<std::size_t>(fr) * w + fc] = 1;
        const bool stop = b.next_u32() % 7u == 0;                   // rand(0x2EC)
        int ex = p.sub_x, ey = p.sub_y, ef = 0;
        (void)r16_seat_pose(g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr))->shape, ex, ey, ef);
        const goc::core::Entity& e = es.all()[k];
        const bool ok = e.raw_tag == (van ? 12 : 13) && e.fine_col == fc && e.fine_row == fr && e.sub_x == ex &&
                        e.sub_y == ey && e.facing == ef && e.pcore_suppressed == stop &&
                        e.ctor_gap54 == goc::core::ctor_gap54_of(gap) &&
                        (van ? e.sprite_row == std::array<int, 4>{8, 16, 17, 18}[ctor % 4u]
                             : e.type_index == (ctor % 10u == 0 ? 1 : 0));
        if (!ok) ++wrong;
    }
    std::printf("  cars %zu, spiral hits %zu, wrong %zu\n", n, hits, wrong);
    EXPECT_EQ(wrong, std::size_t{0});
    EXPECT_EQ(hits, n);
}

// A generated city's ambient cars stand PARKED at load (before the binds): each on its own seat, a lane
// cell of code 0..3 / 8..B inside the 5-cell margin whose partner lane is a street, at the seat subs and
// facing of 0x610F50 (the cross axis 52 / 44 and the travel axis 48, where a driving car runs at
// 72 / 24), and the bind holds each seat (+0x2C 0x80). After the first ticks they pull out (0x6121F0).
GOC_TEST(gaptraffic_generated_cars_start_parked_at_the_seat_0x610F50) {
    auto r = r16_city(7);
    if (!r) { std::printf("  (no install - skip)\n"); return; }
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs), std::move(r->entities),
                             r->victory));
    const goc::core::CityGrid& g = *w->grid();
    const goc::core::TrafficSystem& ts = w->traffic();
    std::size_t n = 0, seated = 0, shared = 0, held = 0;
    std::vector<std::uint32_t> cells;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        const goc::core::Entity& e = w->entities().all()[ts.car_entity(k)];
        if (e.source_section != goc::core::TrafficSystem::kAmbientSource) continue;
        ++n;
        const goc::core::Cell* c = g.at(e.fine_col, e.fine_row);
        int sx = 0, sy = 0, f = 0;
        const bool lane = c && r16_seat_pose(c->shape, sx, sy, f);
        int px = e.fine_col, py = e.fine_row;
        if (lane) {
            if (c->shape == 0 || c->shape == 8) ++px;
            else if (c->shape == 1 || c->shape == 9) --px;
            else if (c->shape == 2 || c->shape == 0xA) ++py;
            else --py;
        }
        const goc::core::Cell* partner =
            lane ? g.at(static_cast<std::uint32_t>(px), static_cast<std::uint32_t>(py)) : nullptr;
        if (lane && partner && partner->type == 0 && e.sub_x == sx && e.sub_y == sy && e.facing == f &&
            e.fine_col >= 5 && e.fine_row >= 5 && static_cast<std::size_t>(e.fine_col) + 5 < g.fine_width() &&
            static_cast<std::size_t>(e.fine_row) + 5 < g.fine_height())
            ++seated;
        const std::uint32_t key = (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
        if (std::find(cells.begin(), cells.end(), key) != cells.end()) ++shared;
        cells.push_back(key);
        if (ts.retail_mover_world() &&
            (ts.retail_mover_world()->claims_at_cell(e.fine_col, e.fine_row) & 0x80u) != 0)
            ++held;
    }
    std::printf("  ambient %zu, seated %zu, shared %zu, held %zu\n", n, seated, shared, held);
    EXPECT(n > 20);
    EXPECT_EQ(seated, n);
    EXPECT_EQ(shared, std::size_t{0});
    EXPECT_EQ(held, n);
}

// ---- Round 18 (step 1): the gang cars on the retail mover ------------------------------------
namespace {

// A live person of gang g with raw_tag 28 on the gang page's +0xFC list (command_tabs), or SIZE_MAX.
std::size_t r18_fc_lieutenant(const goc::core::World& w, int g) {
    const auto tabs = goc::core::command_tabs(w, g, SIZE_MAX);
    for (const std::size_t i : tabs)
        if (w.entities().all()[i].alive) return i;
    return SIZE_MAX;
}

std::size_t r18_car_of(const goc::core::TrafficSystem& ts, std::size_t entity) {
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k)
        if (ts.car_entity(k) == entity) return k;
    return SIZE_MAX;
}

bool r18_listed_gang_car(const goc::core::Entity& e) {
    return e.kind == goc::core::EntityKind::Vehicle && (e.raw_tag == 12 || e.raw_tag == 13) &&
           e.gang >= 0 && e.alive && e.car_holder1 != goc::core::Entity::kCarNoList &&
           e.source_section != goc::core::TrafficSystem::kPoliceSource;
}

}  // namespace

// 0x663EF0 calls 0x6D7AD0 per gang (city+0x1FC .. +0x208) before the city lists, and
// 0x6D7AD0 steps the gang's cars with vt+0x38 (0x5FA320 -> 0x611300); every gang car's creator sets
// +0x54 bit 2 after vt+0x3C = 0x614E10 (0x6CC190). So on Scene1 every listed gang car is
// on the mover: mounted, no errand (the ctor's +0x13C := 0, 0x60FCA0 L106), its +0x12C at its own
// cell (0x614E10), that cell held (+0x2C bit 7); and the step order is the gang
// cars (gang by gang), then every van (+0x23C), then every car (+0x25C).
GOC_TEST(gaptraffic_r18_gang_cars_on_the_mover_in_0x663EF0_order) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::TrafficSystem& ts = w->traffic();
    EXPECT(ts.retail_mover());
    if (!ts.retail_mover()) return;
    const auto& all = w->entities().all();
    std::size_t listed = 0;
    for (const auto& e : all) listed += r18_listed_gang_car(e) ? 1u : 0u;
    EXPECT(listed > 0);
    EXPECT_EQ(ts.gang_car_count(), listed);
    std::size_t bad = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        if (!ts.car_is_gang(k)) continue;
        const auto& e = all[ts.car_entity(k)];
        const auto& m = ts.car_mover(k);
        const bool ok = r18_listed_gang_car(e) && (m.flags54 & 4u) != 0 && !m.errand_present &&
                        m.target.col == e.fine_col && m.target.row == e.fine_row &&
                        (ts.retail_mover_world()->claims_at_cell(e.fine_col, e.fine_row) & 0x80u) != 0;
        bad += ok ? 0u : 1u;
    }
    EXPECT_EQ(bad, std::size_t{0});
    w->debug_run_ticks(1);
    const auto& order = ts.step_order();
    std::size_t gang_head = 0;
    while (gang_head < order.size() && ts.car_is_gang(order[gang_head])) ++gang_head;
    // Round 19: then the police cars (0x663EF0), then the vans and the cars.
    std::size_t police_end = gang_head;
    while (police_end < order.size() && ts.car_is_police(order[police_end])) ++police_end;
    int last_gang = -1, last_tag = 12;
    std::size_t out_of_order = 0;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto& e = all[ts.car_entity(order[i])];
        if (i < gang_head) {
            if (e.gang < last_gang) ++out_of_order;
            last_gang = e.gang;
        } else if (i >= police_end) {
            if (ts.car_is_gang(order[i]) || ts.car_is_police(order[i]) || e.raw_tag < last_tag) ++out_of_order;
            last_tag = e.raw_tag;
        }
    }
    std::printf("  gang cars %zu (stepped first %zu), police %zu, cars on the mover %zu\n", listed, gang_head,
                police_end - gang_head, ts.vehicle_count());
    EXPECT_EQ(police_end - gang_head, ts.police_car_count());
    EXPECT_EQ(out_of_order, std::size_t{0});
    EXPECT(gang_head > 0 && gang_head <= listed);
}

// 0x6D7AD0's lists: the accountant's +0xAC car, the lawyer's +0xEC car, the garage +0x19C (by
// car_seq: 0x42C4B0 appends at the tail), then each +0xFC man's +0x220 list (0x495B60). A car minted
// on a lieutenant (0x684660, res 33) joins the mover seated by 0x614E10 and mounted (L95), after
// the garage; the weekly re-park (0x48FF60 L1264 -> 0x614E10) moves its +0x12C and clears the old
// target's +0x2C bits 7 / 6 / 5; the sale (0x685CC0 -> vt+8 = 0x618CD0) takes it off the
// list and clears its target's bits.
GOC_TEST(gaptraffic_r18_gang_car_list_follows_mint_repark_and_sale) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::TrafficSystem& ts = w->traffic_mutable();
    if (!ts.retail_mover()) { EXPECT(false); return; }
    const std::size_t li = r18_fc_lieutenant(*w, 0);
    EXPECT(li != SIZE_MAX);
    if (li == SIZE_MAX) return;
    const std::size_t n0 = ts.gang_car_count();
    const std::size_t store0 = w->entities().size();
    EXPECT(w->res_apply(33, static_cast<std::uint32_t>(li + 1), 0, 0));
    EXPECT_EQ(w->entities().size(), store0 + 1);
    EXPECT_EQ(ts.gang_car_count(), n0 + 1);
    const std::size_t ci = store0;
    std::size_t k = r18_car_of(ts, ci);
    EXPECT(k != SIZE_MAX);
    if (k == SIZE_MAX) return;
    {
        const auto& e = w->entities().all()[ci];
        const auto& m = ts.car_mover(k);
        EXPECT(ts.car_is_gang(k));
        EXPECT((m.flags54 & 4u) != 0 && !m.errand_present);
        EXPECT(m.target.col == e.fine_col && m.target.row == e.fine_row);
        EXPECT((ts.retail_mover_world()->claims_at_cell(e.fine_col, e.fine_row) & 0x80u) != 0);
    }
    // The walk: gang 0's garage cars, then the lieutenant's list (the new car), then gang 1.
    std::vector<std::uint32_t> order;
    w->gang_car_step_order(order, /*full=*/true);
    const auto pos = std::find(order.begin(), order.end(), static_cast<std::uint32_t>(ci));
    EXPECT(pos != order.end());
    std::size_t misplaced = 0;
    for (auto it = order.begin(); it != order.end(); ++it) {
        const auto& e = w->entities().all()[*it];
        if (it < pos && !(e.gang == 0)) ++misplaced;
        if (it < pos && e.gang == 0 && e.car_holder1 != 0 &&
            e.car_holder1 != static_cast<std::uint32_t>(li + 1))
            ++misplaced;   // only the specialists' cars and the garage come first
        if (it > pos && e.gang == 0 && e.car_holder1 == 0) ++misplaced;
    }
    EXPECT_EQ(misplaced, std::size_t{0});
    // The re-park from the lieutenant's place: a new seat (the old one is held by this car).
    const auto old_t = ts.car_mover(k).target;
    goc::core::TeamSchedule sched;
    sched.gang = 0;
    sched.head1 = static_cast<std::uint32_t>(li + 1);
    w->repark_team_cars(sched, w->entities().all()[li].fine_col, w->entities().all()[li].fine_row);
    k = r18_car_of(ts, ci);
    const auto& e2 = w->entities().all()[ci];
    const auto new_t = ts.car_mover(k).target;
    EXPECT(new_t.col == e2.fine_col && new_t.row == e2.fine_row);
    if (!(old_t.col == new_t.col && old_t.row == new_t.row))
        EXPECT_EQ(ts.retail_mover_world()->claims_at_cell(old_t.col, old_t.row) & 0xE0u, 0u);
    EXPECT((ts.retail_mover_world()->claims_at_cell(new_t.col, new_t.row) & 0x80u) != 0);
    // The sale: off the list, the target's bits cleared, the links renumbered.
    EXPECT(w->res_apply(34, static_cast<std::uint32_t>(li + 1), 0, 0));
    EXPECT_EQ(ts.gang_car_count(), n0);
    EXPECT_EQ(r18_car_of(ts, ci), SIZE_MAX);
    EXPECT_EQ(ts.retail_mover_world()->claims_at_cell(new_t.col, new_t.row) & 0xE0u, 0u);
    EXPECT_EQ(ts.retail_mover_world()->next_links().size(), ts.vehicle_count());
    EXPECT_EQ(ts.retail_mover_world()->leaders().size(), ts.vehicle_count());
    w->debug_run_ticks(50);
    EXPECT_EQ(ts.step_order().size() >= ts.vehicle_count() - ts.gang_car_count(), true);
}

// 0x611300: a car with no errand record (+0x13C) returns after its parts and door timers.
// A gang car on the mover that no driver has handed a trip (0x617010 -> 0x617090 makes the
// errand, round 19) stands where it was seated, tick after tick.
GOC_TEST(gaptraffic_r18_gang_cars_stand_with_no_errand_0x611300_L245) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::TrafficSystem& ts = w->traffic();
    if (!ts.retail_mover()) { EXPECT(false); return; }
    std::vector<std::uint32_t> ents;
    std::vector<goc::core::MoverPos6> at0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        if (!ts.car_is_gang(k)) continue;
        const auto& e = w->entities().all()[ts.car_entity(k)];
        ents.push_back(ts.car_entity(k));
        at0.push_back({e.fine_col, e.fine_row, e.sub_x, e.sub_y});
    }
    std::vector<char> driven(ents.size(), 0);
    for (int t = 0; t < 600; t += 10) {
        w->debug_run_ticks(10);
        for (std::size_t j = 0; j < ents.size(); ++j) {
            const auto& e = w->entities().all()[ents[j]];
            const std::size_t k = r18_car_of(ts, ents[j]);
            if (e.driver_index1 != 0 || k == SIZE_MAX || ts.car_mover(k).errand_present) driven[j] = 1;
        }
    }
    std::size_t still = 0, moved = 0;
    for (std::size_t j = 0; j < ents.size(); ++j) {
        if (driven[j]) continue;
        const auto& e = w->entities().all()[ents[j]];
        const goc::core::MoverPos6 p{e.fine_col, e.fine_row, e.sub_x, e.sub_y};
        if (p == at0[j]) ++still;
        else ++moved;
    }
    std::printf("  gang cars %zu: undriven and still %zu, undriven and moved %zu\n", ents.size(), still, moved);
    EXPECT(still > 0);
    EXPECT_EQ(moved, std::size_t{0});
}

// GOCS v255 / v256: the gang and police cars ride the car blocks (the v13 list, the v202 mover
// states, the v239 links, the v256 +0x15C); a load restores the same list and the same step order.
GOC_TEST(gaptraffic_r18_gang_cars_ride_the_save_v256) {
    EXPECT_EQ(goc::core::current_save_version(), 304u);   // bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->traffic().retail_mover()) { EXPECT(false); return; }
    w->debug_run_ticks(400);
    const std::string a = goctest::temp_fixture("goc_gaptraffic_r18_a");
    EXPECT(goc::core::save_world_state(*w, "Scene1", a));
    auto w2 = load_scene_world("Scene1");
    if (!w2) { EXPECT(false); return; }
    EXPECT(goc::core::load_world_state(*w2, "Scene1", a));
    const auto& t1 = w->traffic();
    const auto& t2 = w2->traffic();
    EXPECT_EQ(t1.vehicle_count(), t2.vehicle_count());
    EXPECT(t1.gang_car_count() > 0);
    EXPECT_EQ(t1.gang_car_count(), t2.gang_car_count());
    std::size_t diff = 0;
    for (std::size_t k = 0; k < t1.vehicle_count() && k < t2.vehicle_count(); ++k)
        if (t1.car_entity(k) != t2.car_entity(k) || t1.car_is_gang(k) != t2.car_is_gang(k) ||
            t1.car_is_police(k) != t2.car_is_police(k) || !(t1.car_mover(k) == t2.car_mover(k)))
            ++diff;
    EXPECT_EQ(diff, std::size_t{0});
    w->debug_run_ticks(1);
    w2->debug_run_ticks(1);
    EXPECT(t1.step_order() == t2.step_order());
}

// gaptraffic r20 step 3: the door-slot API (vehicle_aux.h) as a car goal 10 drives it, and the
// +0x14C / +0x150 units that no retail routine arms.
// - 0x615240 (open) / 0x615260 (close) do nothing past the count +0x18; 0x615360 reads true past
//   it; 0x6152B0 sets every direction to -1; 0x615140 at or past the count is the car's own Pos6,
//   below it the Pos6 plus the part offset at the facing, normalised (0x609170).
// - The units: the arming routine 0x617840 (thunk 0x403274) and its helpers 0x617910 / 0x617970 /
//   0x617B00 are unreferenced (no call, no thunk call, no pointer in any section;).
//   The ctor / init /
//   re-seat zero them (0x610F50 @0x61121E, 0x614E10 @0x614FD9, 0x615B90 @0x615D98) and 0x611300
//   skips an inactive unit, so no car ever carries an armed unit, boarded or not.
GOC_TEST(gaptraffic_r20_door_slot_api_and_the_units_no_routine_arms) {
    goc::core::VehicleAuxTable tab;
    tab.max.assign(1, std::vector<std::vector<std::uint8_t>>(2, std::vector<std::uint8_t>(16, 3)));
    tab.off.assign(1, std::vector<std::vector<goc::core::VehicleAuxTable::Off>>(
                          2, std::vector<goc::core::VehicleAuxTable::Off>(16)));
    tab.off[0][0][4] = {-40, 10};
    tab.off[0][1][4] = {40, -10};
    goc::core::Entity car;
    car.kind = goc::core::EntityKind::Vehicle;
    car.raw_tag = 13;
    car.sprite_row = 0;
    car.facing = 4;
    car.fine_col = 50;
    car.fine_row = 60;
    car.sub_x = 20;
    car.sub_y = 90;
    goc::core::aux_init(car, tab);
    EXPECT_EQ(static_cast<int>(car.aux_n), 2);
    goc::core::aux_open(car, 2);   // past the count: nothing
    EXPECT_EQ(static_cast<int>(car.aux_dir[2]), 0);
    EXPECT(goc::core::aux_fully_open(car, 2, tab));   // past the count: no wait
    EXPECT(!goc::core::aux_fully_open(car, 0, tab));
    goc::core::aux_open(car, 0);
    for (int i = 0; i < 3; ++i) goc::core::aux_step(car, tab);
    EXPECT_EQ(static_cast<int>(car.aux_phase[0]), 2);   // count - 1
    EXPECT(goc::core::aux_fully_open(car, 0, tab));
    goc::core::aux_close_all(car);
    EXPECT_EQ(static_cast<int>(car.aux_dir[0]), -1);
    EXPECT_EQ(static_cast<int>(car.aux_dir[1]), -1);
    EXPECT_EQ(static_cast<int>(car.aux_dir[2]), 0);   // only the +0x18 parts
    const auto p2 = goc::core::door_point_615140(car, 2, tab);
    EXPECT(p2.col == 50 && p2.row == 60 && p2.sub_x == 20 && p2.sub_y == 90);
    const auto p0 = goc::core::door_point_615140(car, 0, tab);   // x 20 - 40 = -20, y 90 + 10 = 100
    EXPECT(p0.col == 49 && p0.sub_x == 76 && p0.row == 61 && p0.sub_y == 4);

    // A boarded journey on the mover (the m3b rig): a gang-0 class-28 man boards his car, which
    // drives to (120, 70) and parks. No unit of any car is ever armed on the way.
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    auto& all = es.all_mutable();
    std::size_t cari = SIZE_MAX, person = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cari == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].gang == 0 &&
            all[i].driver_index1 == 0)
            cari = i;
    for (std::size_t i = 0; i < all.size() && person == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map() && all[i].gang == 0 &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 29 || all[i].raw_tag == 31))
            person = i;
    EXPECT(cari != SIZE_MAX && person != SIZE_MAX);
    if (cari == SIZE_MAX || person == SIZE_MAX) return;
    all[cari].car_holder1 = static_cast<std::uint32_t>(person) + 1;   // 0x4C5810 boards his +0x154
    all[person].car_slot1 = static_cast<std::uint32_t>(cari) + 1;
    if (all[person].raw_tag == 29) {
        all[person].raw_tag = 28;
        all[person].type_index = 28;
    }
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != cari && all[i].kind == goc::core::EntityKind::Vehicle && all[i].gang == 0) all[i].alive = false;
    goc::core::MovementSystem ms;
    ms.set_grid(&g);
    ms.bind(es);
    bool placed = false;
    for (int dy = -1; dy <= 1 && !placed; ++dy)
        for (int dx = -1; dx <= 1 && !placed; ++dx)
            if ((dx || dy) && ms.walkable(all[cari].fine_col + dx, all[cari].fine_row + dy)) {
                all[person].fine_col = static_cast<std::uint16_t>(all[cari].fine_col + dx);
                all[person].fine_row = static_cast<std::uint16_t>(all[cari].fine_row + dy);
                placed = true;
            }
    EXPECT(placed);
    if (!placed) return;
    ms.bind(es);
    goc::core::TrafficSystem ts;
    ts.bind(es, g);
    ts.set_movement(&ms);
    ts.set_gang_step_order({static_cast<std::uint32_t>(cari)});
    goc::core::DrivingSystem ds;
    ds.bind(es, g);
    ds.set_traffic(&ts);
    goc::core::DefaultRng rng(7u);
    EXPECT(ds.maybe_start_journey(es, person, 120, 70, ms));
    std::size_t armed = 0, units = 0;
    bool boarded = false;
    for (int tick = 0; tick < 30000 && ds.riding(person); ++tick) {
        ts.tick(es, rng, 1);
        ds.tick(es, ms, 1, nullptr, &rng);
        if (es.all()[person].aboard) boarded = true;
        for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
            const auto& m = ts.car_mover(k);
            for (const auto* d : {&m.door_a, &m.door_b})
                for (const auto& u : *d) {
                    ++units;
                    if (u.b0 != 0) ++armed;
                }
        }
    }
    std::printf("  boarded %d, riding at the end %d, unit samples %zu, armed %zu\n", boarded ? 1 : 0,
                ds.riding(person) ? 1 : 0, units, armed);
    EXPECT(boarded);
    EXPECT(!ds.riding(person));
    EXPECT(units > 0);
    EXPECT_EQ(armed, std::size_t{0});
}

// ---- gaptraffic round 21, the goods ledger's trucks on the mover ----
namespace {
// A still (premises 8) and a speakeasy (premises 12) of gang `g`, as test_lane_b20's flow fixture.
struct R21Flow {
    goc::core::Cell* still = nullptr;
    goc::core::Cell* spk = nullptr;
};
R21Flow r21_flow(goc::core::World& w, int g, int stock) {
    R21Flow f;
    auto& grid = *const_cast<goc::core::CityGrid*>(w.grid());
    for (auto& c : grid.cells_mutable())
        if (c.premises && c.premises->owner_gang == g) c.premises->status = 1;
    for (auto& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.is_business()) continue;
        if (c.premises || c.fine_col < 20 || c.fine_row < 20) continue;
        if (!f.still) f.still = &c;
        else if (!f.spk && c.fine_col > f.still->fine_col + 8) f.spk = &c;
    }
    if (!f.still || !f.spk) return f;
    goc::core::CellPremises a;
    a.ill_type = 8;
    a.owner_gang = static_cast<std::int8_t>(g);
    a.liquor = static_cast<std::uint16_t>(stock);
    f.still->premises = a;
    f.still->runner_entity = 1;
    goc::core::CellPremises b;
    b.ill_type = 12;
    b.owner_gang = static_cast<std::int8_t>(g);
    f.spk->premises = b;
    f.spk->runner_entity = 1;
    return f;
}
}  // namespace

// 0x41DB30 takes the van at the head of the van list +0x23C for each item (LABEL_45 makes
// new vans once it is empty); 0x41A1D0's tail 0x41FA80 -> 0x618A20 sends each truck: re-seated at the
// stop near `from` (vt+0x34 = 0x615B90), errand 4 (+0x13C), +0x12C the stop near `to` with its cell
// +0x2C |= 0x40, the stop bit cleared, and no kind-2 wait node (a supply item: a6 = 0). 0x663EF0
// then steps the truck by 0x41DFA0 on the gang's ledger, not by the list walk; on its
// arrival (a kind-3 head, 0x6121F0 case 2) the goods are counted (0x41E140) and the van goes back
// to the tail of +0x23C (0x422100) with errand tag 0 and no route.
GOC_TEST(gaptraffic_r21_ledger_truck_is_a_van_sent_by_0x618A20_and_stepped_by_0x41DFA0) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->traffic().retail_mover() || !w->econ_state()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    const int g = 1;
    R21Flow f = r21_flow(*w, g, 3000);
    EXPECT(f.still && f.spk);
    if (!f.still || !f.spk) return;
    auto& tr = const_cast<goc::core::TrafficSystem&>(w->traffic());
    const std::vector<std::uint32_t> vans0 = tr.van_list();
    EXPECT(!vans0.empty());
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    gd.depot.contracts.clear();
    w->debug_run_supply_flows();
    EXPECT(!gd.depot.contracts.empty());
    if (gd.depot.contracts.empty()) return;
    const goc::core::SupplyContract it = gd.depot.contracts[0];
    EXPECT(!it.to_sale);
    EXPECT_EQ(it.truck1, vans0[0] + 1);
    const std::size_t t = it.truck1 - 1;
    EXPECT(std::find(tr.van_list().begin(), tr.van_list().end(), static_cast<std::uint32_t>(t)) ==
           tr.van_list().end());
    const goc::core::VehicleMoverState* m = tr.truck_mover(t);
    EXPECT(m != nullptr);
    if (!m) return;
    EXPECT(m->errand_present && m->errand_tag == 4);
    EXPECT((m->flags60 & 0x80u) == 0);
    EXPECT(m->nodes.empty() || m->nodes.front().kind != 2 || m->nodes.front().word8 != 0);
    const auto* rw = tr.retail_mover_world();
    EXPECT((rw->claims_at_cell(m->target.col, m->target.row) & 0x40u) != 0);
    const int dto = std::abs(static_cast<int>(m->target.col) - it.col) +
                    std::abs(static_cast<int>(m->target.row) - it.row);
    std::printf("  truck %zu target (%u,%u), item to (%u,%u), %d cells\n", t, m->target.col,
                m->target.row, it.col, it.row, dto);
    // Not on the step order of the lists (0x41DFA0 steps it).
    std::size_t k = SIZE_MAX;
    for (std::size_t q = 0; q < tr.vehicle_count(); ++q)
        if (tr.car_entity(q) == t) k = q;
    EXPECT(k != SIZE_MAX);
    w->debug_run_ticks(1);
    EXPECT(std::find(tr.step_order().begin(), tr.step_order().end(), static_cast<std::uint32_t>(k)) ==
           tr.step_order().end());
    // It drives there and is delivered (the speakeasy is open: 0x41E140 books it).
    const auto ent0 = w->entities().all()[t];
    int moved = 0, ticks = 0;
    for (; ticks < 30000 && !gd.depot.contracts.empty() && !gd.depot.contracts[0].released; ++ticks) {
        const auto before = w->entities().all()[t];
        w->debug_run_ticks(1);
        const auto& after = w->entities().all()[t];
        if (after.fine_col != before.fine_col || after.fine_row != before.fine_row) ++moved;
    }
    std::printf("  from (%u,%u): released after %d ticks, %d cell moves\n", ent0.fine_col,
                ent0.fine_row, ticks, moved);
    EXPECT(!gd.depot.contracts.empty() && gd.depot.contracts[0].released);
    EXPECT(moved > 0);
    EXPECT(!tr.van_list().empty() && tr.van_list().back() == t);
    if (const goc::core::VehicleMoverState* m2 = tr.truck_mover(t)) {
        EXPECT(m2->errand_present && m2->errand_tag == 0);
    }
}

// 0x41DFA0's refused arm: the speakeasy closed under the truck (0x41E140 -> 0 with the 0x10 flag),
// the route freed, from / to swapped and +0x12C := the stop near the new `to` (0x6161E0, mode 1).
// Back at the still, the second count books the load into the pool (flag 0x10) and the van is
// released.
GOC_TEST(gaptraffic_r21_refused_truck_turns_back_0x41DFA0) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->traffic().retail_mover() || !w->econ_state()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    const int g = 1;
    R21Flow f = r21_flow(*w, g, 3000);
    if (!f.still || !f.spk) { EXPECT(false); return; }
    auto& tr = const_cast<goc::core::TrafficSystem&>(w->traffic());
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    gd.depot.contracts.clear();
    w->debug_run_supply_flows();
    if (gd.depot.contracts.empty()) { EXPECT(false); return; }
    const goc::core::SupplyContract it = gd.depot.contracts[0];
    f.spk->premises->status = 1;   // shut: the per-good update refuses the load
    const auto fresh0 = gd.depot.fresh;
    int ticks = 0;
    for (; ticks < 30000 && !gd.depot.contracts[0].turned; ++ticks) w->debug_run_ticks(1);
    const goc::core::SupplyContract& tb = gd.depot.contracts[0];
    std::printf("  turned after %d ticks\n", ticks);
    EXPECT(tb.turned);
    EXPECT(!tb.released);
    EXPECT_EQ(tb.col, it.from_col);
    EXPECT_EQ(tb.row, it.from_row);
    EXPECT_EQ(tb.from_col, it.col);
    EXPECT_EQ(tb.from_row, it.row);
    const goc::core::VehicleMoverState* m = tr.truck_mover(it.truck1 - 1);
    EXPECT(m != nullptr);
    if (!m) return;
    EXPECT(m->nodes.empty());
    const int d = std::abs(static_cast<int>(m->target.col) - it.from_col) +
                  std::abs(static_cast<int>(m->target.row) - it.from_row);
    std::printf("  new target (%u,%u), %d cells from the still (%u,%u)\n", m->target.col,
                m->target.row, d, it.from_col, it.from_row);
    EXPECT(d <= 12);
    for (ticks = 0; ticks < 30000 && !gd.depot.contracts[0].released; ++ticks) w->debug_run_ticks(1);
    std::printf("  released after %d more ticks\n", ticks);
    EXPECT(gd.depot.contracts[0].released);
    // 0x41E140 this[16] (+0x40, fresh); the recode's pools hold units (100 a crate, gang_finance.cpp).
    EXPECT_EQ(gd.depot.fresh[0] - fresh0[0], 100 * static_cast<int>(it.cases));
}

// 0x41E260 LABEL_311 (041/0041E260.txt): at the rollover every item is freed and a truck
// still bound to one gets vt+8 = 0x618CD0 (removeFromWorld): in limbo, on no list, never back on
// +0x23C. GOCS v260: the van list and the trucks ride the save.
GOC_TEST(gaptraffic_r21_bound_truck_goes_to_limbo_at_the_rollover_and_the_save_v260) {
    EXPECT_EQ(goc::core::current_save_version(), 304u);   // fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->traffic().retail_mover() || !w->econ_state()) { EXPECT(false); return; }
    w->debug_run_ticks(1);
    const int g = 1;
    R21Flow f = r21_flow(*w, g, 3000);
    if (!f.still || !f.spk) { EXPECT(false); return; }
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    gd.depot.contracts.clear();
    w->debug_run_supply_flows();
    if (gd.depot.contracts.empty()) { EXPECT(false); return; }
    const std::size_t t = gd.depot.contracts[0].truck1 - 1;
    w->debug_run_ticks(50);
    // The save round trip (v260): the van list, the trucks, the step order.
    const std::string a = goctest::temp_fixture("goc_gaptraffic_r21_a");
    EXPECT(goc::core::save_world_state(*w, "Scene1", a));
    auto w2 = load_scene_world("Scene1");
    if (!w2) { EXPECT(false); return; }
    EXPECT(goc::core::load_world_state(*w2, "Scene1", a));
    EXPECT(w2->traffic().van_list() == w->traffic().van_list());
    EXPECT_EQ(w2->traffic().truck_count(), w->traffic().truck_count());
    w->debug_run_ticks(1);
    w2->debug_run_ticks(1);
    EXPECT(w->traffic().step_order() == w2->traffic().step_order());
    EXPECT(w->entities().all()[t].fine_col == w2->entities().all()[t].fine_col &&
           w->entities().all()[t].fine_row == w2->entities().all()[t].fine_row);
    // The rollover with the item still bound.
    EXPECT(!gd.depot.contracts[0].released);
    w->set_ticks_per_week(400);
    const std::uint32_t wk0 = w->week();
    for (int i = 0; i < 4000 && w->week() == wk0; ++i) w->advance(0.05);
    EXPECT(w->week() > wk0);
    const auto& e = w->entities().all()[t];
    auto& tr = const_cast<goc::core::TrafficSystem&>(w->traffic());
    EXPECT(e.kind == goc::core::EntityKind::Unknown);
    EXPECT(tr.truck_mover(t) == nullptr);
    EXPECT(std::find(tr.van_list().begin(), tr.van_list().end(), static_cast<std::uint32_t>(t)) ==
           tr.van_list().end());
}

// ---- gaptraffic round 22 ----

// 0x60FCA0 puts rand(0x2EB) in +0x54 bits 3-6 of every car it makes.
// A generated city's ambient fleet (0x53B0A0: ctor, then the 0x21F / 0x180 draws) carries it onto the
// mover; the gap values spread over 0..15 (a drawn nibble, not a constant).
GOC_TEST(gaptraffic_r22_ambient_cars_carry_the_ctor_gap_0x60FCA0) {
    const fs::path root(GOC_GAME_ROOT);
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) { std::printf("  (no install - skip)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs), std::move(r->entities),
                             r->victory));
    const goc::core::TrafficSystem& ts = w->traffic();
    std::array<std::size_t, 16> seen{};
    std::size_t ambient = 0, mounted = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        const auto& e = w->entities().all()[ts.car_entity(k)];
        if (e.source_section != goc::core::TrafficSystem::kAmbientSource) continue;
        const auto& m = ts.car_mover(k);
        ++ambient;
        ++seen[(m.flags54 & 0x78u) >> 3];
        if ((m.flags54 & 4u) != 0) ++mounted;
    }
    std::size_t kinds = 0;
    for (std::size_t n : seen) kinds += n != 0;
    std::printf("  ambient cars %zu, distinct gap values %zu, bit 2 set %zu\n", ambient, kinds, mounted);
    EXPECT(ambient >= 16u);
    EXPECT(kinds >= 8u);
    EXPECT_EQ(static_cast<int>(goc::core::ctor_gap54_of(0x2Bu)), 0x58);   // low nibble 0xB, << 3
    EXPECT_EQ(static_cast<int>(goc::core::ctor_gap54_of(0xF7u)), 0x38);
}

// (the van's speed): a gang van is on the mover with its own type record 3
// (city+9479; TrafficSystem / TrafficMoverWorld::type_of), not car type 0's: the seat's target speed
// is typeRec[3][4] (0x610F50 L100 / 0x614E10 L84). The stock bank's [4] is 3 on both records, so the
// pixels per tick agree; the read is the van's own (the stale "car type 0's speed" reduction is gone).
GOC_TEST(gaptraffic_r22_gang_van_runs_at_type_record_3_speed) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& bank = goc::data::stock_traffic_type_records();
    const goc::core::TrafficSystem& ts = w->traffic();
    std::size_t vans = 0, wrong = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        const auto& e = w->entities().all()[ts.car_entity(k)];
        if (e.raw_tag != 12 || e.gang < 0) continue;
        const auto& m = ts.car_mover(k);
        ++vans;
        if (m.speed_target != bank[3].b[4] + ((m.flags158 & 4u) ? 1 : 0)) ++wrong;
    }
    std::printf("  gang vans %zu, speed target off record 3: %zu (record 3 [4] = %d, car 0 [4] = %d)\n", vans,
                wrong, static_cast<int>(bank[3].b[4]), static_cast<int>(bank[0].b[4]));
    EXPECT(vans > 0u);
    EXPECT_EQ(wrong, std::size_t{0});
}

// (c) the police cohort: the investigation former's car (0x576B30,
// and 0x5737D0's escort car) is `new 0x168` (0x403B9D -> 0x5FA0D0 -> 0x60FCA0: rand(0x2EB)
// into +0x54 bits 3-6) then vt+0x3C (0x5FA380 -> 0x614E10 L170: rand(0x2F3)): two draws, the first
// the car's stop-short gap, and nothing else on the stream.
GOC_TEST(gaptraffic_r23_investigation_car_draws_2eb_then_2f3_0x576B30) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t man = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].raw_tag == 17 && all[i].alive &&
            w->police_squads().find(static_cast<std::uint32_t>(i) + 1) == nullptr)
            man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    EXPECT(goc::core::promote_to_squad_head(ents, w->police_squads(), man,
                                            goc::core::SquadList::Investigation));
    const std::uint64_t before = w->debug_rng_state();
    EXPECT(before != 0u);
    goc::core::DefaultRng ref;
    EXPECT(ref.restore_state(before));
    const std::uint32_t r1 = ref.next_u32();
    (void)ref.next_u32();
    std::uint64_t expect_state = 0;
    EXPECT(ref.capture_state(expect_state));
    w->debug_issue_investigation_car(static_cast<std::uint32_t>(man) + 1);
    EXPECT_EQ(w->debug_rng_state(), expect_state);
    const auto* sq = w->police_squads().find(static_cast<std::uint32_t>(man) + 1);
    EXPECT(sq != nullptr && sq->car_index1 != 0u);
    if (!sq || sq->car_index1 == 0) return;
    const std::size_t car = sq->car_index1 - 1;
    EXPECT_EQ(static_cast<int>(all[car].type_index), 2);
    EXPECT_EQ(static_cast<int>(all[car].sprite_row), 13);
    const goc::core::TrafficSystem& ts = w->traffic();
    bool found = false;
    for (std::size_t k = 0; k < ts.vehicle_count() && !found; ++k) {
        if (ts.car_entity(k) != car) continue;
        found = true;
        EXPECT_EQ(static_cast<int>(ts.car_mover(k).flags54 & 0x78u),
                  static_cast<int>(goc::core::ctor_gap54_of(r1)));
        EXPECT((ts.car_mover(k).flags54 & 4u) != 0u);   // 0x576B30 L120's |= 4
    }
    EXPECT(found);
}

// (c): the backup former (0x576F50) news a car per squad it makes: after
// the weekly former the cars carry made gaps (they were all 0 before the draws), and the same weekly
// run twice on one build agrees.
GOC_TEST(gaptraffic_r23_backup_cars_carry_the_ctor_gap_0x576F50) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets assets;
    static const bool assets_ok = assets.load(vfs);
    if (!assets_ok || !assets.econ) { std::printf("  (skipped: no economics table)\n"); return; }
    w->set_economics_table(&*assets.econ);
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && (e.id >> 24) == 0xFBu)
            EXPECT(!e.alive);   // the former has not run
    w->debug_run_police_upkeep();
    const goc::core::TrafficSystem& ts = w->traffic();
    std::array<std::size_t, 16> seen{};
    std::size_t cars = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        const auto& e = w->entities().all()[ts.car_entity(k)];
        if (e.kind != goc::core::EntityKind::Vehicle || (e.id >> 24) != 0xFBu) continue;   // the backup cohort
        EXPECT(e.alive);
        EXPECT_EQ(static_cast<int>(e.type_index), 2);
        EXPECT_EQ(static_cast<int>(e.sprite_row), 13);
        ++cars;
        ++seen[(ts.car_mover(k).flags54 & 0x78u) >> 3];
    }
    std::size_t kinds = 0;
    for (std::size_t n : seen) kinds += n != 0;
    std::printf("  backup cars on the mover %zu, distinct gap values %zu\n", cars, kinds);
    EXPECT(cars >= 8u);
    EXPECT(kinds >= 4u);
}

// 0x4474A0 L1064 loads each list car between construction and parking. Car
// 0x5FA1D0 L18 and van 0x606030 L13 both unpack +0x54 via 0x610430.
GOC_TEST(gaptraffic_r23_scenario_list_cars_restore_each_pcore_gap_0x4474A0) {
    auto w = load_scene_world("Scene1");
    auto w2 = load_scene_world("Scene1");
    if (!w || !w2) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::TrafficSystem& ts = w->traffic();
    const goc::core::TrafficSystem& ts2 = w2->traffic();
    const auto& lists = w->scenario_extras().gang_detail.gangs;
    std::array<std::size_t, 4> next{};
    std::size_t gang_cars = 0;
    for (std::size_t k = 0; k < ts.vehicle_count(); ++k) {
        const auto& e = w->entities().all()[ts.car_entity(k)];
        if (e.gang < 0 || e.source_section != goc::core::DrivingSystem::kSeedSource) continue;
        ++gang_cars;
        const auto g = static_cast<std::size_t>(e.gang);
        EXPECT(g < next.size());
        if (g >= next.size()) continue;
        const auto& records = lists[g].vehicles;
        EXPECT(next[g] < records.size());
        if (next[g] >= records.size()) continue;
        const auto& src = records[next[g]++];
        EXPECT_EQ(e.raw_tag, src.tag);
        EXPECT(src.mover != nullptr);
        if (src.mover) EXPECT_EQ(ts.car_mover(k).flags54 & 0x78u, src.mover->flags54 & 0x78u);
        EXPECT_EQ(ts.car_mover(k).flags54, ts2.car_mover(k).flags54);
    }
    for (std::size_t g = 0; g < next.size(); ++g)
        EXPECT_EQ(next[g], lists[g].vehicles.size());
    EXPECT(gang_cars >= 12u);
    EXPECT_EQ(w->debug_rng_state(), w2->debug_rng_state());
}

// ---- gaptraffic round 24 ----

// (i): retail's gangster travel 0x4C5810 tests only the slot, the distance
// and the river; 0x4C5940 builds the type-10 goal on this[85] whatever the car is doing, and
// 0x4C3DD0 case 10 sub-state 1 (the boarding) adds him to the car's rider list +0x28 and calls
// 0x617010 with HIS destination, which replaces the car's trip. A man whose slot car another man
// drives boards it as a second rider: the car drives to the second man's destination, both are set
// down at their own doors at the arrival, and each walks on to his own destination.
GOC_TEST(gaptraffic_r24_a_man_whose_slot_car_is_driven_boards_it_as_a_second_rider) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    auto& all = es.all_mutable();
    std::size_t cari = SIZE_MAX, a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cari == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].gang == 0 &&
            all[i].driver_index1 == 0)
            cari = i;
    for (std::size_t i = 0; i < all.size() && b == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map() && all[i].gang == 0 &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 29 || all[i].raw_tag == 31)) {
            if (a == SIZE_MAX) a = i;
            else b = i;
        }
    EXPECT(cari != SIZE_MAX && a != SIZE_MAX && b != SIZE_MAX);
    if (cari == SIZE_MAX || a == SIZE_MAX || b == SIZE_MAX) return;
    for (const std::size_t m : {a, b}) {
        all[m].raw_tag = 28;
        all[m].type_index = 28;
        all[m].car_slot1 = static_cast<std::uint32_t>(cari) + 1;   // both name the one car (+0x154)
    }
    all[cari].car_holder1 = static_cast<std::uint32_t>(a) + 1;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != cari && all[i].kind == goc::core::EntityKind::Vehicle && all[i].gang == 0) all[i].alive = false;
    goc::core::MovementSystem ms;
    ms.set_grid(&g);
    ms.bind(es);
    const auto stand_by_car = [&](std::size_t m) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx || dy) && ms.walkable(all[cari].fine_col + dx, all[cari].fine_row + dy)) {
                    all[m].fine_col = static_cast<std::uint16_t>(all[cari].fine_col + dx);
                    all[m].fine_row = static_cast<std::uint16_t>(all[cari].fine_row + dy);
                    return true;
                }
        return false;
    };
    EXPECT(stand_by_car(a) && stand_by_car(b));
    ms.bind(es);
    goc::core::TrafficSystem ts;
    ts.bind(es, g);
    ts.set_movement(&ms);
    ts.set_gang_step_order({static_cast<std::uint32_t>(cari)});
    goc::core::DrivingSystem ds;
    ds.bind(es, g);
    ds.set_traffic(&ts);
    goc::core::DefaultRng rng(7u);
    const std::uint16_t d1c = 120, d1r = 70, d2c = 24, d2r = 40;
    EXPECT(ds.maybe_start_journey(es, a, d1c, d1r, ms));
    EXPECT_EQ(all[cari].driver_index1, static_cast<std::uint32_t>(a) + 1);
    // Before 0x4C5940's second caller the old guard refused him; retail has none.
    int t = 0;
    for (; t < 30000 && ds.car_goal_sub_state(a) != 2; ++t) {
        ts.tick(es, rng, 1);
        ds.tick(es, ms, 1, nullptr, &rng);
    }
    EXPECT_EQ(ds.car_goal_sub_state(a), 2);   // he drives
    EXPECT(stand_by_car(b));
    ms.bind(es);   // re-read the walkers
    EXPECT(ds.maybe_start_journey(es, b, d2c, d2r, ms));   // the car is driven: retail takes it all the same
    EXPECT(ds.riding(b));
    EXPECT_EQ(all[cari].driver_index1, static_cast<std::uint32_t>(a) + 1);   // he reserves nothing
    EXPECT_EQ(ds.co_rider_count(), std::size_t{1});
    bool b_aboard = false, b_drove = false;
    std::vector<goc::core::DrivingSystem::EndedRide> ended;
    for (int k = 0; k < 30000 && (ds.riding(a) || ds.riding(b)); ++k) {
        ts.tick(es, rng, 1);
        ds.tick(es, ms, 1, nullptr, &rng);
        for (const auto& e : ds.take_ended_rides()) ended.push_back(e);
        if (all[b].aboard) b_aboard = true;
        if (ds.car_goal_sub_state(b) == 2) b_drove = true;
    }
    std::printf("  b aboard %d, b in sub-state 2 %d, ended rides %zu, a riding %d, b riding %d\n",
                b_aboard ? 1 : 0, b_drove ? 1 : 0, ended.size(), ds.riding(a) ? 1 : 0,
                ds.riding(b) ? 1 : 0);
    EXPECT(b_aboard && b_drove);
    EXPECT(!ds.riding(a) && !ds.riding(b));
    EXPECT(!all[a].aboard && !all[b].aboard);
    EXPECT_EQ(all[cari].driver_index1, 0u);
    // 0x617010 -> 0x617090 re-aims only a car with no running head node: A's car is mid-trip
    // (a running head), so B's call changes nothing and the car parks at A's destination, B set
    // down there (and then walks to his own, the ended ride below).
    const auto cheb = [&](std::uint16_t c, std::uint16_t r) {
        return std::max(std::abs(static_cast<int>(all[cari].fine_col) - c),
                        std::abs(static_cast<int>(all[cari].fine_row) - r));
    };
    std::printf("  car at (%u,%u): %d cells from B's point, %d from A's\n", all[cari].fine_col,
                all[cari].fine_row, cheb(d2c, d2r), cheb(d1c, d1r));
    EXPECT(cheb(d1c, d1r) < cheb(d2c, d2r));
    // Each man's own ended ride carries his own destination (0x4C3DD0: the walk on).
    bool ea = false, eb = false;
    for (const auto& e : ended) {
        if (e.person1 == a + 1 && e.dest_col == d1c && e.dest_row == d1r) ea = true;
        if (e.person1 == b + 1 && e.dest_col == d2c && e.dest_row == d2r) eb = true;
    }
    EXPECT(ea && eb);
}

// The other order of the same read: B boards the PARKED car first (A holds the reservation and has not
// got there), so 0x617010 finds no running head node (0x617090) and the car drives to B's
// destination. The second rider reserves nothing and frees nothing: A's slot is as it was.
GOC_TEST(gaptraffic_r24_a_second_rider_boards_a_parked_reserved_car_and_drives_it) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    auto& all = es.all_mutable();
    std::size_t cari = SIZE_MAX, a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cari == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].gang == 0 &&
            all[i].driver_index1 == 0)
            cari = i;
    for (std::size_t i = 0; i < all.size() && b == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map() && all[i].gang == 0 &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 29 || all[i].raw_tag == 31)) {
            if (a == SIZE_MAX) a = i;
            else b = i;
        }
    EXPECT(cari != SIZE_MAX && a != SIZE_MAX && b != SIZE_MAX);
    if (cari == SIZE_MAX || a == SIZE_MAX || b == SIZE_MAX) return;
    all[b].raw_tag = 28;
    all[b].type_index = 28;
    all[b].car_slot1 = static_cast<std::uint32_t>(cari) + 1;
    all[cari].car_holder1 = static_cast<std::uint32_t>(a) + 1;
    all[cari].driver_index1 = static_cast<std::uint32_t>(a) + 1;   // A's reservation: he is still on his way
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != cari && all[i].kind == goc::core::EntityKind::Vehicle && all[i].gang == 0) all[i].alive = false;
    goc::core::MovementSystem ms;
    ms.set_grid(&g);
    ms.bind(es);
    bool placed = false;
    for (int dy = -1; dy <= 1 && !placed; ++dy)
        for (int dx = -1; dx <= 1 && !placed; ++dx)
            if ((dx || dy) && ms.walkable(all[cari].fine_col + dx, all[cari].fine_row + dy)) {
                all[b].fine_col = static_cast<std::uint16_t>(all[cari].fine_col + dx);
                all[b].fine_row = static_cast<std::uint16_t>(all[cari].fine_row + dy);
                placed = true;
            }
    EXPECT(placed);
    if (!placed) return;
    ms.bind(es);
    all[cari].driver_index1 = static_cast<std::uint32_t>(a) + 1;   // bind() clears the bindings
    goc::core::TrafficSystem ts;
    ts.bind(es, g);
    ts.set_movement(&ms);
    ts.set_gang_step_order({static_cast<std::uint32_t>(cari)});
    goc::core::DrivingSystem ds;
    ds.bind(es, g);
    ds.set_traffic(&ts);
    all[cari].driver_index1 = static_cast<std::uint32_t>(a) + 1;
    goc::core::DefaultRng rng(7u);
    const std::uint16_t d2c = 24, d2r = 40;
    EXPECT(ds.maybe_start_journey(es, b, d2c, d2r, ms));
    EXPECT_EQ(ds.co_rider_count(), std::size_t{1});
    EXPECT_EQ(all[cari].driver_index1, static_cast<std::uint32_t>(a) + 1);
    std::vector<goc::core::DrivingSystem::EndedRide> ended;
    bool drove = false;
    for (int k = 0; k < 30000 && ds.riding(b); ++k) {
        ts.tick(es, rng, 1);
        ds.tick(es, ms, 1, nullptr, &rng);
        for (const auto& e : ds.take_ended_rides()) ended.push_back(e);
        if (ds.car_goal_sub_state(b) == 2) drove = true;
    }
    const int cheb = std::max(std::abs(static_cast<int>(all[cari].fine_col) - d2c),
                              std::abs(static_cast<int>(all[cari].fine_row) - d2r));
    std::printf("  drove %d, car at (%u,%u), %d cells from B's point, ended %zu\n", drove ? 1 : 0,
                all[cari].fine_col, all[cari].fine_row, cheb, ended.size());
    EXPECT(drove);
    EXPECT(!ds.riding(b) && !all[b].aboard);
    EXPECT(cheb <= 12);
    EXPECT_EQ(all[cari].driver_index1, static_cast<std::uint32_t>(a) + 1);   // he frees nothing of A's
    EXPECT_EQ(ended.size(), std::size_t{1});
    if (!ended.empty()) EXPECT(ended[0].person1 == b + 1 && ended[0].dest_col == d2c && ended[0].dest_row == d2r);
}

// . Before merge 198, board_passengers gave a nearby gang man
// a seat but no journey. Both representations occur in v285. The seated man
// must receive the car's arrival even if the crew has since been unlinked.
GOC_TEST(resave_pre198_seated_gang_man_gets_out_after_reload) {
    using namespace goc::core;
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\\n"); return; }
    auto& es = w->entities_mutable();
    auto& all = es.all_mutable();
    const auto heads = command_tabs(*w, 0);
    EXPECT(!heads.empty());
    if (heads.empty()) return;
    const auto h = heads.front();
    std::size_t m = SIZE_MAX, car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.gang != 0) continue;
        if (m == SIZE_MAX && e.kind == EntityKind::Person && e.raw_tag == 29 &&
            e.on_map() && !e.vehicle_index1 && i != h) m = i;
        if (car == SIZE_MAX && e.kind == EntityKind::Vehicle && e.raw_tag == 13 &&
            !e.driver_index1) car = i;
    }
    EXPECT(m != SIZE_MAX && car != SIZE_MAX);
    if (m == SIZE_MAX || car == SIZE_MAX) return;
    const auto car1 = static_cast<std::uint32_t>(car + 1);
    all[h].car_slot1 = car1;
    all[car].car_holder1 = static_cast<std::uint32_t>(h + 1);
    all[h].fine_col = all[car].fine_col;
    all[h].fine_row = all[car].fine_row;
    all[h].sub_x = all[h].sub_y = 48;
    EXPECT(w->driving().maybe_start_journey(es, h, 20, 40, w->movement()));
    for (int n = 0; n < 200 && !all[h].aboard; ++n) w->driving().tick(es, w->movement());
    EXPECT_EQ(w->driving().car_goal_sub_state(h), 2);
    EXPECT(!w->driving().riding(m));
    all[m].squad_leader1 = 0;
    all[m].aboard = true;
    all[m].vehicle_index1 = car1;
    const auto file = goctest::temp_fixture("goc_crew_ride_285");
    EXPECT(save_world_state(*w, "Scene1", file));
    const auto stamp_285 = [&]() {
        std::ifstream in(file, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        in.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 285));
        std::ofstream f(file, std::ios::binary);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    // The first read upgrades the pre-198 seat. A second v285 read must
    // keep the existing journey. Finish on a native-format re-save.
    for (int pass = 0; pass < 3; ++pass) {
        if (pass < 2) stamp_285();
        w = load_scene_world("Scene1");
        EXPECT(w != nullptr);
        if (!w) return;
        EXPECT(load_world_state(*w, "Scene1", file));
        EXPECT_EQ(w->driving().car_goal_sub_state(m), 2);
        EXPECT_EQ(w->driving().active_journeys(), std::size_t{2});
        EXPECT_EQ(w->entities().all()[m].vehicle_index1, car1);
        if (pass < 2) EXPECT(save_world_state(*w, "Scene1", file));
    }
    w->traffic_mutable().push_rider_call(car);
    for (int n = 0; n < 100 && w->driving().active_journeys(); ++n)
        w->driving().tick(w->entities_mutable(), w->movement());
    EXPECT_EQ(w->driving().active_journeys(), std::size_t{0});
    for (const auto i : {h, m}) {
        EXPECT(!w->entities().all()[i].aboard);
        EXPECT_EQ(w->entities().all()[i].vehicle_index1, 0u);
    }
    std::filesystem::remove(file);
}

// The second rider's flag rides the save (GOCS v291 tail): a world saved with him aboard a car
// another man drives loads with the same ride.
GOC_TEST(gaptraffic_r24_second_rider_flag_rides_the_save_v291) {
    EXPECT_EQ(goc::core::current_save_version(), 304u);
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& es = w->entities_mutable();
    auto& all = es.all_mutable();
    std::size_t cari = SIZE_MAX, a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cari == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].gang == 0 &&
            all[i].driver_index1 == 0)
            cari = i;
    for (std::size_t i = 0; i < all.size() && b == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map() && all[i].gang == 0 &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 29 || all[i].raw_tag == 31)) {
            if (a == SIZE_MAX) a = i;
            else b = i;
        }
    EXPECT(cari != SIZE_MAX && a != SIZE_MAX && b != SIZE_MAX);
    if (cari == SIZE_MAX || a == SIZE_MAX || b == SIZE_MAX) return;
    for (const std::size_t m : {a, b}) {
        all[m].raw_tag = 28;
        all[m].type_index = 28;
        all[m].car_slot1 = static_cast<std::uint32_t>(cari) + 1;
        all[m].fine_col = all[cari].fine_col;
        all[m].fine_row = all[cari].fine_row;
        all[m].sub_x = 48;
        all[m].sub_y = 48;
    }
    all[cari].car_holder1 = static_cast<std::uint32_t>(a) + 1;
    auto& ds = w->driving();
    bool started_a = false, started_b = false;
    for (std::uint16_t dc : {static_cast<std::uint16_t>(100), static_cast<std::uint16_t>(20)}) {
        if (!started_a) started_a = ds.maybe_start_journey(es, a, dc, 40, w->movement());
        else if (!started_b) started_b = ds.maybe_start_journey(es, b, dc, 90, w->movement());
        if (started_a && started_b) break;
    }
    if (!started_a || !started_b) { std::printf("  (skipped: no ride staged)\n"); return; }
    EXPECT_EQ(ds.co_rider_count(), std::size_t{1});
    const std::string p = goctest::temp_fixture("goc_gaptraffic_r24_a");
    EXPECT(goc::core::save_world_state(*w, "Scene1", p));
    auto w2 = load_scene_world("Scene1");
    if (!w2) { EXPECT(false); return; }
    EXPECT(goc::core::load_world_state(*w2, "Scene1", p));
    EXPECT_EQ(w2->driving().co_rider_count(), std::size_t{1});
    EXPECT(w2->driving().riding(a) && w2->driving().riding(b));
    EXPECT_EQ(w2->entities().all()[cari].driver_index1, static_cast<std::uint32_t>(a) + 1);
}

// (c) reduction, the read half: the department's Pos6 +3816 (+0xEE8), the point
// vt+0x3C (0x5FA380 -> 0x614E10 -> 0x6161E0's spiral) sets the formers' cars down from. A stock scene's is
// read from the police record (0x44D4F0, right after the embedded chief actor): Scene1's is
// (96,52), the 76-man station, not the 301-man stack at (101,72) the recode's ring is centred on.
GOC_TEST(gaptraffic_r24_department_pos6_is_the_police_records_0x44D4F0) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    int hc = -1, hr = -1;
    EXPECT(w->debug_police_dept_pos6(hc, hr));
    std::printf("  department Pos6 (%d,%d)\n", hc, hr);
    EXPECT(hc == 96 && hr == 52);
}

// ---- Round 25 ----------------------------------------------------------------------------------

namespace {

enum class R25Arm { Lawyer, Squad, Export };

// Held-car guards: A drives the slot car; B is the lawyer (0x75ED20), the squad head
// (0x744B60) or the Export man (0x4C5940). None of the three tests a driver, so B boards the
// car A holds as a second rider: nothing reserved on the car, set down at his own door, his own ended ride.
void r25_second_rider_arm(R25Arm arm) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    auto& all = es.all_mutable();
    std::size_t cari = SIZE_MAX, a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cari == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].gang == 0 &&
            all[i].driver_index1 == 0)
            cari = i;
    for (std::size_t i = 0; i < all.size() && b == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map() && all[i].gang == 0 &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 29 || all[i].raw_tag == 31)) {
            if (a == SIZE_MAX) a = i;
            else b = i;
        }
    EXPECT(cari != SIZE_MAX && a != SIZE_MAX && b != SIZE_MAX);
    if (cari == SIZE_MAX || a == SIZE_MAX || b == SIZE_MAX) return;
    all[a].raw_tag = 28;
    all[a].type_index = 28;
    all[a].car_slot1 = static_cast<std::uint32_t>(cari) + 1;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != cari && all[i].kind == goc::core::EntityKind::Vehicle && all[i].gang == 0) all[i].alive = false;
    goc::core::MovementSystem ms;
    ms.set_grid(&g);
    ms.bind(es);
    const auto stand_by_car = [&](std::size_t m) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx || dy) && ms.walkable(all[cari].fine_col + dx, all[cari].fine_row + dy)) {
                    all[m].fine_col = static_cast<std::uint16_t>(all[cari].fine_col + dx);
                    all[m].fine_row = static_cast<std::uint16_t>(all[cari].fine_row + dy);
                    return true;
                }
        return false;
    };
    EXPECT(stand_by_car(a) && stand_by_car(b));
    ms.bind(es);
    goc::core::TrafficSystem ts;
    ts.bind(es, g);
    ts.set_movement(&ms);
    ts.set_gang_step_order({static_cast<std::uint32_t>(cari)});
    goc::core::DrivingSystem ds;
    ds.bind(es, g);
    ds.set_traffic(&ts);
    goc::core::DefaultRng rng(7u);
    const std::uint16_t d1c = 120, d1r = 70, d2c = 24, d2r = 40;
    EXPECT(ds.maybe_start_journey(es, a, d1c, d1r, ms));
    int t = 0;
    for (; t < 30000 && ds.car_goal_sub_state(a) != 2; ++t) {
        ts.tick(es, rng, 1);
        ds.tick(es, ms, 1, nullptr, &rng);
    }
    EXPECT_EQ(ds.car_goal_sub_state(a), 2);   // he drives
    EXPECT(stand_by_car(b));
    ms.bind(es);
    const std::uint32_t a1 = static_cast<std::uint32_t>(a) + 1;
    bool started = false;
    if (arm == R25Arm::Lawyer) {
        all[cari].car_holder1 = static_cast<std::uint32_t>(b) + 1;   // his +0xEC slot names it
        started = ds.maybe_start_own_car_journey(es, b, d2c, d2r, ms);
    } else if (arm == R25Arm::Squad) {
        started = ds.start_squad_ride(es, b, cari, d2c, d2r, ms);
    } else {
        started = ds.start_export_ride(es, b, cari, d2c, d2r, ms);
    }
    EXPECT(started);   // the old guards refused a held car; retail tests no driver
    EXPECT(ds.riding(b));
    EXPECT_EQ(all[cari].driver_index1, a1);   // he reserves nothing
    EXPECT_EQ(ds.co_rider_count(), std::size_t{1});
    bool b_aboard = false;
    std::vector<goc::core::DrivingSystem::EndedRide> ended;
    for (int k = 0; k < 30000 && (ds.riding(a) || ds.riding(b)); ++k) {
        ts.tick(es, rng, 1);
        ds.tick(es, ms, 1, nullptr, &rng);
        for (const auto& e : ds.take_ended_rides()) ended.push_back(e);
        if (all[b].aboard) b_aboard = true;
    }
    EXPECT(b_aboard);
    EXPECT(!ds.riding(a) && !ds.riding(b));
    EXPECT(!all[a].aboard && !all[b].aboard);
    EXPECT_EQ(all[cari].driver_index1, 0u);
    bool ea = false;
    for (const auto& e : ended)
        if (e.person1 == a1 && e.dest_col == d1c && e.dest_row == d1r) ea = true;
    EXPECT(ea);
}

}  // namespace

// (held-car guards): the lawyer's own-car travel 0x75ED20 builds the type-10 goal on his
// slot car (+8 := this[59]) and tests no driver, so a car another man drives is boarded as a second rider.
GOC_TEST(gaptraffic_r25_the_lawyers_own_car_travel_boards_a_car_another_man_drives_75ED20) {
    r25_second_rider_arm(R25Arm::Lawyer);
}

// 0x744B60: the squad's car goal (L47: +8 := this[46], the squad's +0xB8) tests no driver either.
GOC_TEST(gaptraffic_r25_the_police_squad_ride_boards_a_car_another_man_drives_744B60) {
    r25_second_rider_arm(R25Arm::Squad);
}

// 0x4C5940 (read in r24): the Export man's goal on this[85] tests no driver.
GOC_TEST(gaptraffic_r25_the_export_van_ride_boards_a_van_another_man_drives_4C5940) {
    r25_second_rider_arm(R25Arm::Export);
}

// 0x4467F0 (the F.B.I. record's Pos6 +0x158, the point 0x4F6ED0 sets the raid detail's van down
// from): col, row, two sub bytes, read right after the embedded chief actor. Scene1's is recorded here.
GOC_TEST(gaptraffic_r25_fbi_department_pos6_is_the_fbi_records_0x4467F0) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    int hc = -1, hr = -1;
    EXPECT(w->debug_fbi_dept_pos6(hc, hr));
    std::printf("  F.B.I. Pos6 (%d,%d)\n", hc, hr);
    EXPECT(hc == 126 && hr == 62);
}

// 0x56CD30: squad list order, even when an earlier slot was issued second.
GOC_TEST(gaptraffic_ext_g_investigation_car_list_order_56CD30) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& squads = w->police_squads();
    const auto type = goc::core::SquadList::Investigation;
    std::vector<std::uint32_t> heads;
    for (std::size_t i = 0; i < ents.size() && heads.size() < 2; ++i) {
        const auto& e = ents.all()[i];
        const auto h = static_cast<std::uint32_t>(i) + 1;
        if (e.raw_tag == 17 && e.alive && !squads.find(h) &&
            goc::core::promote_to_squad_head(ents, squads, i, type)) heads.push_back(h);
    }
    EXPECT_EQ(heads.size(), std::size_t{2});
    if (heads.size() != 2) return;
    w->debug_issue_investigation_car(heads[1]);
    w->debug_issue_investigation_car(heads[0]);
    const auto first = squads.find(heads[0])->car_index1;
    const auto second = squads.find(heads[1])->car_index1;
    EXPECT(first > second && second > 0);
    w->debug_run_ticks(1);
    const auto& ts = w->traffic();
    std::vector<std::uint32_t> visited;
    for (const auto k : ts.step_order()) {
        const auto i = ts.car_entity(k) + 1;
        if (i == first || i == second) visited.push_back(i);
    }
    const std::vector<std::uint32_t> expected{first, second};
    EXPECT(visited == expected);
}

// 0x5737D0 creates a car independently of the forty-squad
// investigation budget. Exercise the same branch as a cohortless save.
GOC_TEST(gaptraffic_ext_g_escort_has_no_forty_car_limit_5737D0) {
    auto w = load_scene_world("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& ents = w->entities_mutable();
    auto& squads = w->police_squads();
    std::size_t who = SIZE_MAX;
    for (std::size_t i = 0; i < ents.size(); ++i) {
        auto& m = ents.all_mutable()[i];
        if (m.kind == goc::core::EntityKind::Vehicle && (m.id >> 24) == 0xFAu) m.alive = true;
        if (who == SIZE_MAX && m.raw_tag == 17 && m.alive &&
            !squads.find(static_cast<std::uint32_t>(i) + 1)) who = i;
    }
    EXPECT(who != SIZE_MAX);
    if (who == SIZE_MAX) return;
    const auto head1 = static_cast<std::uint32_t>(who) + 1;
    EXPECT(goc::core::promote_to_squad_head(ents, squads, who, goc::core::SquadList::Guard));
    const auto n = ents.size();
    w->debug_issue_investigation_car(head1);
    EXPECT_EQ(ents.size(), n + 1);
    EXPECT(squads.find(head1) && squads.find(head1)->car_index1 == n + 1);
    if (ents.size() <= n) return;
    const auto& car = ents.all()[n];
    EXPECT(goc::core::TrafficSystem::police_vehicle(car) && car.alive);
    EXPECT_EQ(static_cast<int>(car.type_index), 2);
    EXPECT_EQ(static_cast<int>(car.sprite_row), 13);
}

// Generated stores without civic doors still have the precinct stacks.
// 0x576B30, 0x614E10 L53: two issues get two lane seats.
GOC_TEST(gaptraffic_ext_g_park_without_civic_doors_614E10) {
    auto r = r16_city(7);
    if (!r) { std::printf("  (no install - skip)\n"); return; }
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                             std::move(r->entities), r->victory));
    int col = 0, row = 0;
    EXPECT(!w->debug_police_dept_pos6(col, row));
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& squads = w->police_squads();
    std::vector<std::uint32_t> seats;
    for (std::size_t i = 0; i < ents.size() && seats.size() < 2; ++i) {
        const auto& e = ents.all()[i];
        if (e.raw_tag != 17 || !e.alive ||
            !goc::core::promote_to_squad_head(ents, squads, i, goc::core::SquadList::Investigation))
            continue;
        const auto h = static_cast<std::uint32_t>(i + 1);
        w->debug_issue_investigation_car(h);
        const auto car1 = squads.find(h)->car_index1;
        EXPECT(car1 && car1 <= ents.size());
        if (!car1 || car1 > ents.size()) return;
        const auto& car = ents.all()[car1 - 1];
        const auto* cell = w->grid()->at(car.fine_col, car.fine_row);
        int sx = 0, sy = 0, face = 0;
        EXPECT(cell && cell->type == 0 && r16_seat_pose(cell->shape, sx, sy, face));
        EXPECT(car.sub_x == sx && car.sub_y == sy && car.facing == face);
        seats.push_back((static_cast<std::uint32_t>(car.fine_row) << 16) | car.fine_col);
    }
    EXPECT(seats.size() == 2 && seats[0] != seats[1]);
}
