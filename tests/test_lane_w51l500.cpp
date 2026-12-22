// W51L500 pins: (the VehicleMover port). S1 data: VehicleScript.vs (0x6A5150), the tan16
// table (0x6AF560), the seven section-14 type records. S2 state: see the tests below it.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "data/xtx/vehicle_script.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<std::vector<goc::data::Section>> sections_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    auto secs = sections_of(scene);
    if (!secs) return std::nullopt;
    goc::core::World w;
    if (!w.load(*secs)) return std::nullopt;
    return w;
}

}  // namespace

// 0x6A5150 over the stock Graphics\VehicleScript.vs: 14 scripts, ids 0..13 in the order,
// 71 steps, the 2,003 bytes consumed exactly (a re-serialised file has the same length).
GOC_TEST(w51_vehicle_script_stock_parse) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::VehicleScriptTable::load(GOC_GAME_ROOT);
    EXPECT(t.has_value());
    if (!t) return;
    EXPECT_EQ(t->scripts.size(), std::size_t{14});
    static const char* names[14] = {"TURN_RIGHT_SLOW", "TURN_LEFT_SLOW", "PARK", "PULL_OUT", "U_TURN",
        "DRIVE_AROUND", "SKID_RIGHT_1", "SKID_LEFT_1", "PULL_IN_2", "PULL_OUT_2", "CHANGE_TO_LEFT_LANE",
        "CHANGE_TO_RIGHT_LANE", "PULL_OUT_FROM_PARKED", "PULL_IN_FROM_PARKED"};
    static const std::size_t steps[14] = {5, 5, 6, 5, 13, 5, 7, 7, 3, 3, 3, 3, 3, 3};
    std::size_t total_steps = 0, bytes = 2;
    for (std::size_t i = 0; i < 14; ++i) {
        EXPECT(t->scripts[i].name == names[i]);
        EXPECT_EQ(t->scripts[i].steps.size(), steps[i]);
        total_steps += t->scripts[i].steps.size();
        bytes += 59 + 2 + 50;
        for (const auto& st : t->scripts[i].steps) bytes += 5 + 4 * st.subs.size();
    }
    EXPECT_EQ(total_steps, std::size_t{71});
    EXPECT_EQ(bytes, std::size_t{2003});
    // TURN_RIGHT_SLOW: turn 0 len 24, then four +1 steps (12, 8, 10, 25); TURN_LEFT_SLOW: -1 (15).
    const auto& r = t->scripts[goc::data::kScriptTurnRightSlow];
    EXPECT_EQ(static_cast<int>(r.steps[0].turn), 0);
    EXPECT_EQ(static_cast<int>(r.steps[0].len), 24);
    EXPECT_EQ(static_cast<int>(r.steps[1].turn), 1);
    EXPECT_EQ(static_cast<int>(r.steps[4].len), 25);
    const auto& l = t->scripts[goc::data::kScriptTurnLeftSlow];
    EXPECT_EQ(static_cast<int>(l.steps[1].turn), 15);
    EXPECT_EQ(static_cast<int>(l.steps[1].len), 18);
    EXPECT(t->script(14) == nullptr);
    EXPECT(t->script(-1) == nullptr);
}

// A short file is a failed load (retail ANDs every read), not a partial table.
GOC_TEST(w51_vehicle_script_short_read_fails) {
    std::vector<std::uint8_t> one = {1, 0};          // one script, nothing after the count
    EXPECT(!goc::data::VehicleScriptTable::parse(one).has_value());
    std::vector<std::uint8_t> zero = {0, 0};
    auto t = goc::data::VehicleScriptTable::parse(zero);
    EXPECT(t.has_value() && t->scripts.empty());
    EXPECT(!goc::data::VehicleScriptTable::parse({}).has_value());
}

// dword_8FCD70 (0x6AF560 @0x6AF667-0x6AF69E): tan(q * pi / 128) * 65536 truncated; [32] = 0x10000.
GOC_TEST(w51_vehicle_tan16_table) {
    const auto& t = goc::data::vehicle_tan16();
    EXPECT_EQ(t[0], 0);
    EXPECT_EQ(t[32], 0x10000);
    EXPECT_EQ(t[16], 27145);   // tan(pi/8) * 65536 = 27145.9 -> truncated
    EXPECT_EQ(t[1], 1608);     // tan(pi/128) * 65536 = 1608.6 -> truncated
    for (int q = 1; q < 33; ++q) EXPECT(t[static_cast<std::size_t>(q)] > t[static_cast<std::size_t>(q - 1)]);
}

// The seven 11-byte type records: the stock bank equals section 14's u8[77] in every scene present.
GOC_TEST(w51_traffic_type_records_match_scenes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int checked = 0;
    for (int n = 1; n <= 10; ++n) {
        auto secs = sections_of("Scene" + std::to_string(n));
        if (!secs) continue;
        for (const auto& s : *secs) {
            if (s.id != 14) continue;
            auto tr = goc::data::parse_section14(s.data, false);
            auto rec = goc::data::traffic_type_records_from(tr.type_records);
            const auto& stock = goc::data::stock_traffic_type_records();
            for (std::size_t i = 0; i < goc::data::kTrafficTypeRecords; ++i) EXPECT(rec[i].b == stock[i].b);
            ++checked;
        }
    }
    EXPECT(checked > 0);
    const auto& stock = goc::data::stock_traffic_type_records();
    EXPECT_EQ(static_cast<int>(stock[4].seat_units()), 0);       // el-train: no seats
    EXPECT_EQ(static_cast<int>(stock[0].seat_units()), 2);       // cars: 12 * 2 door-timer bytes
    EXPECT_EQ(static_cast<int>(stock[0].heading_shift()), 4);    // 16 headings -> 256 circle
}


// ---------------------------------------------------------------- S2: the mover state ----------

// 0x610430's unpacks against the literal retail expressions, for every byte value.
GOC_TEST(w51_mover_unpacks_match_retail_expressions) {
    using namespace goc::core;
    for (int i = 0; i < 256; ++i) {
        const std::uint32_t v = static_cast<std::uint32_t>(i);
        auto x = [](std::uint32_t c, std::uint32_t val, std::uint32_t mask) { return c ^ ((c ^ val) & mask); };
        std::uint32_t c = 0;
        c = x(c, v >> 7, 1);
        c = x(c, (2 * (v >> 6)) & 0xFF, 2);
        c = x(c, (4 * (v >> 5)) & 0xFF, 4);
        c = x(c, (8 * (v >> 1)) & 0xFF, 0x78);
        c = x(c, (v << 7) & 0xFF, 0x80);
        EXPECT_EQ(mover_unpack54(0, static_cast<std::uint8_t>(v)), c);
        std::uint32_t d = x(0, v >> 2, 0x3F);
        d = x(d, ((v >> 1) << 6) & 0xFF, 0x40);
        d = x(d, (v << 7) & 0xFF, 0x80);
        EXPECT_EQ(mover_unpack60(static_cast<std::uint8_t>(v)), d);
        std::uint32_t e = x(0, v >> 6, 3);
        e = x(e, (4 * (v >> 4)) & 0xFF, 0xC);
        e = x(e, (16 * (v >> 2)) & 0xFF, 0x30);
        e = x(e, ((v >> 1) << 6) & 0xFF, 0x40);
        e = x(e, (v << 7) & 0xFF, 0x80);
        EXPECT_EQ(mover_unpack140(static_cast<std::uint8_t>(v)), e);
        std::uint32_t f = x(0, v >> 7, 1);
        f = x(f, (2 * (v >> 6)) & 0xFF, 2);
        f = x(f, (4 * (v >> 5)) & 0xFF, 4);
        f = x(f, v, 0x18);
        f = x(f, (16 * v) & 0xFF, 0x60);
        f = x(f, (v << 7) & 0xFF, 0x80);
        EXPECT_EQ(mover_unpack158(static_cast<std::uint8_t>(v)), f);
        // slot: *B = (*B ^ (v ^ *B) & 0xF) then the high nibble, then bit 8 and bits 11-15 of byte 2.
        const std::uint32_t b2 = static_cast<std::uint32_t>((i * 7) & 0xFF);
        std::uint32_t sl = x(0, v, 0xF);
        sl = x(sl, (16 * (v >> 4)) & 0xFF, 0xF0);
        sl = x(sl, (b2 << 8) & 0xFFFF, 0x100);
        sl = x(sl, ((b2 >> 1) << 11) & 0xFFFF, 0xF800);
        EXPECT_EQ(mover_unpack_slot(static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(b2)), sl);
    }
}

namespace {
struct MoverAgg {
    std::size_t n = 0;
    std::int64_t sp_t = 0, sp = 0, rate = 0, head = 0, bias = 0, state = 0, nodes = 0, vertex = 0, vec = 0;
    std::int64_t errand = 0, b144 = 0, f54 = 0, f60 = 0, f140 = 0, f158 = 0, slots_used = 0, script = 0;
};
MoverAgg agg_of(const std::vector<goc::data::MobileRecord>& v) {
    MoverAgg a;
    for (const auto& r : v) {
        EXPECT(r.mover != nullptr);
        if (!r.mover) continue;
        const auto& m = *r.mover;
        ++a.n;
        a.sp_t += m.speed_target; a.sp += m.speed; a.rate += m.rate; a.head += m.heading; a.bias += m.bias;
        a.state += m.state; a.nodes += static_cast<std::int64_t>(m.nodes.size()); a.vertex += m.vertex;
        for (auto x : m.vec) a.vec += x;
        a.errand += m.errand_present ? 1 : 0; a.b144 += m.b144;
        a.f54 += m.flags54; a.f60 += m.flags60; a.f140 += m.flags140; a.f158 += m.flags158;
        for (const auto& s : m.slots) a.slots_used += s.x != 0xFF ? 1 : 0;
        a.script += m.script_id + m.script_step + m.script_sub + m.wait;
    }
    return a;
}
}  // namespace

// The PCORE mover image of every section-14 van / car (Scene1, Scene5) against an independent walk of the
// stream (a python re-parse of 0x610430's field order, the literal unpack expressions): the totals pin
// every stored field. Stock vehicles stand with no node list, no lookahead (slots x = 0xFF), state 0,
// vertex -1, an errand record present with tag 0, the lookahead depth +0x144 = 12.
GOC_TEST(w51_pcore_mover_image_census) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    struct Want { const char* scene; MoverAgg civ, car; };
    // n, sp_t, sp, rate, head, bias, state, nodes, vertex, vec, errand, b144, f54, f60, f140, f158, slots, script
    const Want wants[2] = {
        {"Scene1", {80, 240, 240, 240, 516, 0, 0, 0, -80, 5242860, 80, 960, 5123, 1408, 0, 4598, 0, 0},
                   {70, 219, 280, 280, 420, 0, 0, 0, -70, 4587488, 70, 840, 4034, 1408, 0, 4661, 0, 0}},
        {"Scene5", {74, 222, 222, 222, 460, 0, 0, 0, -74, 4849660, 74, 888, 4328, 1280, 0, 4297, 0, 0},
                   {76, 235, 304, 304, 376, 0, 0, 0, -76, 4980716, 76, 912, 4316, 1664, 0, 5552, 0, 0}},
    };
    auto same = [](const MoverAgg& g, const MoverAgg& w) {
        EXPECT_EQ(g.n, w.n); EXPECT_EQ(g.sp_t, w.sp_t); EXPECT_EQ(g.sp, w.sp); EXPECT_EQ(g.rate, w.rate);
        EXPECT_EQ(g.head, w.head); EXPECT_EQ(g.bias, w.bias); EXPECT_EQ(g.state, w.state);
        EXPECT_EQ(g.nodes, w.nodes); EXPECT_EQ(g.vertex, w.vertex); EXPECT_EQ(g.vec, w.vec);
        EXPECT_EQ(g.errand, w.errand); EXPECT_EQ(g.b144, w.b144); EXPECT_EQ(g.f54, w.f54);
        EXPECT_EQ(g.f60, w.f60); EXPECT_EQ(g.f140, w.f140); EXPECT_EQ(g.f158, w.f158);
        EXPECT_EQ(g.slots_used, w.slots_used); EXPECT_EQ(g.script, w.script);
    };
    for (const Want& w : wants) {
        auto secs = sections_of(w.scene);
        EXPECT(secs.has_value());
        if (!secs) continue;
        for (const auto& s : *secs) {
            if (s.id != 14) continue;
            const auto tr = goc::data::parse_section14(s.data, false);
            same(agg_of(tr.civilians), w.civ);
            same(agg_of(tr.vehicles), w.car);
        }
    }
}

// Bind seeds each ambient car's mover from the record's PCORE image; the seat / door-timer arrays hold
// typeRec[10] units (the van's type record 3: 1 unit; the cars' typeIdx 0..2: 2 units).
GOC_TEST(w51_mover_bound_on_cars) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& t = w->traffic();
    EXPECT(t.vehicle_count() > 100);
    std::size_t vans = 0, cars = 0;
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) {
        const auto& e = w->entities().all()[t.car_entity(k)];
        const auto& m = t.car_mover(k);
        if (e.source_section == 14) EXPECT(e.pcore_mover != nullptr);
        EXPECT_EQ(m.vertex, -1);
        EXPECT(m.nodes.empty());
        EXPECT_EQ(m.door_a.size(), e.raw_tag == 12 ? std::size_t{1} : std::size_t{2});
        EXPECT_EQ(m.door_b.size(), m.door_a.size());
        // r18 re-stage: a gang car is seated by 0x614E10 (+0x12C := its seat, +0x60 bit 7 not held),
        // not from a PCORE image.
        if (!(t.car_is_gang(k) || t.car_is_police(k))) {
            EXPECT_EQ(static_cast<int>(m.target.col), static_cast<int>(e.target_col));
            EXPECT_EQ(((m.flags60 & 0x80u) != 0), e.pcore_suppressed);
        }
        (e.raw_tag == 12 ? vans : cars) += 1;
    }
    EXPECT(vans > 0 && cars > 0);
}

// GOCS v202 (the lane's v198 renumbered): the tail carries every car's mover; a save -> load -> save is byte-stable; the fields the
// agent mover never writes (script cursor, nodes, slots, timers) survive a changed value.
GOC_TEST(w51_mover_state_survives_save_v202) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT_EQ(goc::core::current_save_version(), 301u);   // people2 v215; civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(40);
    auto& t = w->traffic_mutable();
    auto& m = t.car_mover_mutable(2);
    m.script_id = 7; m.script_step = 3; m.script_sub = 1; m.wait = 9;
    m.slots[3].x = 12; m.slots[3].y = 34; m.slots[3].flags = 0xF9AB;
    m.vertex = 1234;
    m.errand_present = true; m.errand_tag = 2; m.errand_pos = {5, 6, -3, 4}; m.errand_b0 = 7; m.errand_b1 = 8;
    m.flags140 = 0xC5; m.flags158 = 0x1A5; m.b144 = 5;
    m.nodes.clear();   // the retail mover (on since gaptraffic r12) keeps the car's own route here
    goc::core::MoverNode nd;
    nd.kind = 1; nd.pos = {100, 200, 7, -8}; nd.word8 = 5; nd.dx = 1; nd.dy = 255; nd.d12 = 0xDEADBEEF;
    m.nodes.push_back(nd);
    nd.kind = 0; nd.word8 = 0x0301;
    m.nodes.push_back(nd);
    m.door_b.back().b0 = 3; m.door_b.back().d8 = 77;
    const std::string a = goctest::temp_fixture("goc_w51l500_a");
    const std::string b = goctest::temp_fixture("goc_w51l500_b");
    EXPECT(goc::core::save_world_state(*w, "Scene1", a));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", a));
    const auto& t2 = w2->traffic();
    EXPECT_EQ(t2.vehicle_count(), w->traffic().vehicle_count());
    for (std::size_t k = 0; k < t2.vehicle_count(); ++k)
        EXPECT(t2.car_mover(k) == w->traffic().car_mover_image(k, w->entities()));
    const auto& g = t2.car_mover(2);
    EXPECT_EQ(static_cast<int>(g.script_id), 7);
    EXPECT_EQ(g.nodes.size(), std::size_t{2});
    EXPECT_EQ(static_cast<int>(g.nodes[0].kind), 1);
    EXPECT_EQ(g.nodes[0].d12, 0xDEADBEEFu);
    EXPECT_EQ(static_cast<int>(g.nodes[1].word8), 0x0301);
    EXPECT_EQ(g.vertex, 1234);
    EXPECT_EQ(static_cast<int>(g.slots[3].x), 12);
    EXPECT_EQ(g.slots[3].flags, 0xF9ABu);
    EXPECT_EQ(static_cast<int>(g.errand_pos.sx), -3);
    EXPECT_EQ(g.door_b.back().d8, 77u);
    EXPECT(goc::core::save_world_state(*w2, "Scene1", b));
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    std::vector<char> ba{std::istreambuf_iterator<char>(fa), std::istreambuf_iterator<char>()};
    std::vector<char> bb{std::istreambuf_iterator<char>(fb), std::istreambuf_iterator<char>()};
    EXPECT(!ba.empty() && ba == bb);
    std::error_code ec;
    fs::remove(a, ec);
    fs::remove(b, ec);
}

// A pre-v202 file (restamped v186: the tail is ignored) rebuilds every mover from the record's PCORE
// image and the agent state. The agent mover touches none of the unmirrored fields, so for a stock
// scene the rebuild is exact for them: no nodes, no lookahead, state 0, seat timers zero.
GOC_TEST(w51_mover_pre_v202_rebuild) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(40);
    const std::string a = goctest::temp_fixture("goc_w51l500_old");
    EXPECT(goc::core::save_world_state(*w, "Scene1", a));
    {
        std::ifstream in(a, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        in.close();
        EXPECT(goctest::downgrade_gocs_image(b, 186));
        std::ofstream o(a, std::ios::binary);
        o.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    auto w3 = world_of("Scene1");
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", a));
    const auto& t = w3->traffic();
    EXPECT_EQ(t.vehicle_count(), w->traffic().vehicle_count());
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) {
        const auto& m = t.car_mover(k);
        EXPECT(m.nodes.empty());
        EXPECT_EQ(static_cast<int>(m.slots[0].x), 0xFF);
        EXPECT_EQ(static_cast<int>(m.state), 0);
        EXPECT_EQ(m.vertex, -1);
        EXPECT(m == t.car_mover_image(k, w3->entities()));
        // Re-pinned at the flip (gaptraffic r12): the saving world's movers hold the retail mover's
        // lists and lookahead, which a pre-v202 file never carried; the load re-seeds each car as
        // 0x610F50 does at scene start (the kind-0 errand) wherever its errand was.
        EXPECT_EQ(m.errand_present, w->traffic().car_mover(k).errand_present);
    }
    std::error_code ec;
    fs::remove(a, ec);
}
