// Lane civilians (1.4): the civilian ambient act 0x5DDDC0 through the act goal (0x5D2740
// case 0xE, started by 0x5D7110 case 0xE). See
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/birds.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::CivilianDirector;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::MovementSystem;
using goc::core::World;

struct ScriptRng : goc::core::IRng {
    goc::core::Msvc1998Rng inner;
    std::deque<std::uint32_t> script;
    std::uint64_t draws = 0;
    explicit ScriptRng(std::uint32_t seed) : inner(seed) {}
    std::uint32_t next_u32() override {
        ++draws;
        if (!script.empty()) {
            const std::uint32_t v = script.front();
            script.pop_front();
            return v;
        }
        return inner.next_u32();
    }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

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
            cells.push_back(c);
        }
    }
    return CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
}

// One civilian on the west pavement column of block (2, 3), cell (10, 17), sub (40, 48).
struct ActFixture {
    CityGrid g = town(8, 8);
    MovementSystem mv;
    EntityStore es;
    CivilianDirector cd;
    ActFixture() {
        Cell* b = g.at_mutable(11, 16);
        b->type = 3;
        b->shape = 0xFF;
        b->attr = 0;
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 16;
        e.fine_col = 10;
        e.fine_row = 17;
        e.sub_x = 40;
        e.sub_y = 48;
        e.look_tick = 64;
        es.add(e);
        mv.set_grid(&g);
        mv.bind(es);
        cd.bind(es, g, mv);
    }
    Entity& man() { return es.all_mutable()[0]; }
};

}  // namespace

// 0x5DDDC0: only every 32nd update of +0x44, only with +0x64 bit 7 clear, one
// rand(0x2AE) & 7 that must be 0; nothing is drawn otherwise.
GOC_TEST(civilians_act_roll_gate_5DDDC0) {
    ActFixture f;
    ScriptRng r(1);
    f.man().look_tick = 65;
    EXPECT(!f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT_EQ(r.draws, 0u);
    f.man().look_tick = 96;
    f.cd.set_act_bit(0, true);
    EXPECT(!f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT_EQ(r.draws, 0u);
    f.cd.set_act_bit(0, false);
    r.script = {9};   // & 7 = 1: no act
    EXPECT(!f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT_EQ(r.draws, 1u);
    EXPECT(!f.cd.probe(0).act_bit);
    EXPECT_EQ(static_cast<int>(f.cd.probe(0).act_kind), 0xFF);
}

// 0x5DDDC0 the sub-kind table and 0x5D7110 case 0xE's start: rand(0x2AF) & 0x1F
// 0..3 -> 2 (pose variant 0) / 5, 0x11..0x15 -> 5, 0x16..0x1A -> 6, 7..0xD -> 3, redrawn for
// anim set != 8; the 0x5DDDC0 counters, then vt+0x80: rand(0x296), the counters re-rolled.
GOC_TEST(civilians_act_kind_table_and_start_5DDDC0_5D7110) {
    {   // r = 0, pose variant 0 -> kind 2: 0x2AE, 0x2AF, 0x2B2 | 0x296, 0x29A
        ActFixture f;
        ScriptRng r(1);
        r.script = {0, 0, 5, 1, 7};
        EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
        const auto p = f.cd.probe(0);
        EXPECT_EQ(static_cast<int>(p.act_kind), 2);
        EXPECT_EQ(static_cast<int>(p.act_stage), 2);
        EXPECT_EQ(static_cast<int>(f.man().action), 33);
        EXPECT_EQ(static_cast<int>(p.act_t9), 7 + 16);   // rand(0x29A) & 0xF + 16
        EXPECT_EQ(static_cast<int>(p.act_t10), 0);
        EXPECT(p.act_bit);
        EXPECT_EQ(r.draws, 5u);
        EXPECT(f.mv.act_hold(0));
    }
    {   // r = 2, pose variant 1 -> kind 5; the 0x296 draw & 7 == 0 clears bit 7, case 0xE sets it
        ActFixture f;
        f.man().sprite_row = 1;
        ScriptRng r(1);
        r.script = {0, 2, 0, 0, 8, 6, 3};
        EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
        const auto p = f.cd.probe(0);
        EXPECT_EQ(static_cast<int>(p.act_kind), 5);
        EXPECT_EQ(static_cast<int>(f.man().action), 5);
        EXPECT_EQ(static_cast<int>(p.act_t9), 6 + 8);    // rand(0x29E) & 7 + 8
        EXPECT_EQ(static_cast<int>(p.act_t10), 3 + 4);   // rand(0x29F) & 3 + 4
        EXPECT(p.act_bit);
        EXPECT_EQ(r.draws, 7u);
    }
    {   // r = 9 (kind 3) redrawn for set 0, then 0x16 -> kind 6 (action 4)
        ActFixture f;
        ScriptRng r(1);
        r.script = {0, 9, 0x16, 0, 0, 1, 0, 0};
        EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
        EXPECT_EQ(static_cast<int>(f.cd.probe(0).act_kind), 6);
        EXPECT_EQ(static_cast<int>(f.man().action), 4);
        EXPECT_EQ(r.draws, 8u);
    }
    {   // r = 4 on a block whose zone is not a shop row: the goal is freed, bit 7 stays set
        ActFixture f;
        ScriptRng r(1);
        r.script = {0, 4};
        EXPECT(!f.cd.act_roll(0, f.es, f.mv, r));
        EXPECT(f.cd.probe(0).act_bit);
        EXPECT_EQ(static_cast<int>(f.cd.probe(0).act_kind), 0xFF);
        EXPECT_EQ(r.draws, 2u);
        EXPECT(!f.mv.act_hold(0));
    }
}

// Kind 5 (0x5D2740 case 0xE): the row loops until +9 is spent, then the act goal
// pops (LABEL_895: vt+0x80, +0x64 bit 7 set) and the walk under it is the mover's again.
GOC_TEST(civilians_act_kind5_ends_on_its_counter_5D2740) {
    ActFixture f;
    f.man().sprite_row = 1;
    ScriptRng r(1);
    r.script = {0, 0x11, 0, 0, 1, 0, 0};   // kind 5, t9 = 8
    EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT_EQ(static_cast<int>(f.cd.probe(0).act_t9), 8);
    // 8 frames a row (no bank), speed 1: +9 = 8 > 1 at the first wrap, 1 is left after 7 wraps.
    int ticks = 0;
    while (f.cd.probe(0).act_kind != 0xFF && ticks < 1000) {
        f.cd.tick(f.es, f.mv, nullptr, r, 1);
        ++ticks;
    }
    EXPECT_EQ(ticks, 8 * 8);
    EXPECT(f.cd.probe(0).act_bit);
    EXPECT(!f.mv.act_hold(0));
    EXPECT_EQ(static_cast<int>(f.man().fine_col), 10);
    EXPECT_EQ(static_cast<int>(f.man().sub_x), 40);
}

GOC_TEST(ext_civilian_detour_kerb_stop_5D2740) {
    ActFixture f;
    ScriptRng rng(1);
    auto& e = f.man();
    int left = 16;
    e.frame = 3;
    e.sprite_row = 0;
    e.id = 4;
    rng.script = {0};
    // 0x5D2740: 3 + 10 crosses the eight-frame row. Reset,
    // even though the timer still has six units. Only frame zero rolls.
    EXPECT(!f.cd.detour_stop_step(e, f.mv, left, rng, 10));
    EXPECT_EQ(e.frame, 0);
    EXPECT_EQ(left, 6);
    EXPECT_EQ(rng.draws, 0u);
    EXPECT(!f.cd.detour_stop_step(e, f.mv, left, rng, 10));
    EXPECT_EQ(e.action, 4);
    EXPECT_EQ(left, 0);
    EXPECT(f.cd.detour_stop_step(e, f.mv, left, rng, 10));
    EXPECT_EQ(rng.draws, 1u);
    // Count reaches zero mid-row. Wait for its end, then pop.
    left = 1;
    e.sprite_row = 3;
    EXPECT(!f.cd.detour_stop_step(e, f.mv, left, rng, 3));
    EXPECT_EQ(e.action, 2);
    EXPECT(!f.cd.detour_stop_step(e, f.mv, left, rng, 3));
    EXPECT(!f.cd.detour_stop_step(e, f.mv, left, rng, 3));
    EXPECT(f.cd.detour_stop_step(e, f.mv, left, rng, 3));
    EXPECT_EQ(rng.draws, 1u);
}

GOC_TEST(ext_civilian_detour_zone_selects_run_5D7110) {
    ActFixture f;
    f.g.set_block_zone(3 * 8 + 2, 15);
    f.g.at_mutable(10, 17)->shape = 54;
    ScriptRng r(1);
    r.script = {0, 4, 32, 0, 0, 1};
    EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT_EQ(f.man().action, 1);
}

GOC_TEST(ext_civilian_detour_resumes_after_a_nested_act_5DDDC0) {
    ActFixture f;
    f.g.set_block_zone(3 * 8 + 2, 15);
    std::vector<std::uint8_t> open(376, 1);
    f.mv.set_walk_quadrants(open.data(), open.size());
    ScriptRng r(1);
    r.script = {0, 4, 32, 0, 0, 0};   // goal 7, vt+80 clears bit 7 (0x5D7110 L86)
    EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT(!f.cd.probe(0).act_bit);
    f.man().look_tick = 95;
    r.script = {1};   // no step jitter
    f.cd.tick(f.es, f.mv, nullptr, r, 1);
    r.script = {0, 17, 0, 0, 1, 0, 0};   // same quadrant and 32nd update, kind 5
    EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
    EXPECT_EQ(f.cd.probe(0).act_kind, 5);
    for (int t = 0; t < 2000 && f.cd.probe(0).act_kind == 5; ++t)
        f.cd.tick(f.es, f.mv, nullptr, r, 1);
    EXPECT_EQ(f.cd.probe(0).act_kind, 7);
    EXPECT_EQ(f.cd.probe(0).act_out, 1u);
    EXPECT_EQ(f.cd.probe(0).act_back, 1u);
    EXPECT(f.mv.act_hold(0));
}

// Kind 7 (0x5DDDC0, 0x5D2740 case 0xE case 7): the spot on the block's building side
// (west column: sub_x 72, sub_y rolled 16..79), 0x565120 out and back, the act between; he ends
// where he stood.
GOC_TEST(civilians_act_kind7_detour_out_and_back_5DDDC0) {
    ActFixture f;
    f.g.set_block_zone(3 * 8 + 2, 15);   // block (2, 3): zone 15, a shop row
    ScriptRng r(1);
    r.script = {0, 4, 32, 0, 0, 1};   // kind 7, sub_y 48, t9 16, t10 8, 0x296 keeps bit 7
    EXPECT(f.cd.act_roll(0, f.es, f.mv, r));
    auto p = f.cd.probe(0);
    EXPECT_EQ(static_cast<int>(p.act_kind), 7);
    EXPECT_EQ(static_cast<int>(p.act_stage), 1);
    EXPECT_EQ(p.act_out, 1u);
    EXPECT_EQ(p.act_back, 1u);
    EXPECT_EQ(static_cast<int>(f.man().action), 0);   // the detour goal's Walk
    int max_x = 0, ticks = 0;
    bool acted = false;
    while (f.cd.probe(0).act_kind != 0xFF && ticks < 20000) {
        f.cd.tick(f.es, f.mv, nullptr, r, 1);
        if (f.man().sub_x > max_x) max_x = f.man().sub_x;
        if (f.cd.probe(0).act_stage == 2) acted = true;
        ++ticks;
    }
    EXPECT(acted);
    EXPECT_EQ(max_x, 72);
    EXPECT_EQ(static_cast<int>(f.man().fine_col), 10);
    EXPECT_EQ(static_cast<int>(f.man().fine_row), 17);
    EXPECT_EQ(static_cast<int>(f.man().sub_x), 40);
    EXPECT_EQ(static_cast<int>(f.man().sub_y), 48);
    EXPECT(!f.mv.act_hold(0));
}

GOC_TEST(ext_civilian_nested_act_survives_a_save) {
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream fin(scene, std::ios::binary);
    if (!fin) { std::puts("  (skipped: no install)"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(fin), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    EXPECT(w.load(secs));
    if (!w.grid() || !w.civilians().civilian_count()) return;
    auto& cd = const_cast<CivilianDirector&>(w.civilians());
    const auto i = cd.probe(0).entity;
    auto& man = w.entities_mutable().all_mutable()[i];
    man.fine_col = 10;
    man.fine_row = 17;
    man.sub_x = 40;
    man.sub_y = 48;
    man.look_tick = 64;
    auto& grid = const_cast<CityGrid&>(*w.grid());
    grid.set_block_zone(3 * grid.width() + 2, 15);
    auto* tile = grid.at_mutable(10, 17);
    EXPECT(tile != nullptr);
    if (!tile) return;
    tile->shape = 1;
    std::vector<std::uint8_t> open(376, 1);
    w.movement().set_walk_quadrants(open.data(), open.size());
    EXPECT(cd.person_pass_begin(w.entities().size()));
    ScriptRng r(1);
    r.script = {0, 4, 32, 0, 0, 0};
    EXPECT(cd.act_roll(0, w.entities_mutable(), w.movement(), r));
    man.look_tick = 95;
    r.script = {1};
    cd.update_person(i, w.entities_mutable(), w.movement(), nullptr, r, 1);
    r.script = {0, 17, 0, 0, 1, 0, 0};
    EXPECT(cd.act_roll(0, w.entities_mutable(), w.movement(), r));
    EXPECT_EQ(cd.probe(0).act_kind, 5);
    const std::string path = goctest::temp_fixture("goc_ext_nested");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World restored;
    EXPECT(restored.load(secs));
    EXPECT(goc::core::load_world_state(restored, "Scene1", path));
    auto& after = const_cast<CivilianDirector&>(restored.civilians());
    EXPECT(after.person_pass_begin(restored.entities().size()));
    EXPECT_EQ(after.probe(0).act_kind, 5);
    for (int t = 0; t < 2000 && after.probe(0).act_kind == 5; ++t)
        after.update_person(i, restored.entities_mutable(), restored.movement(), nullptr, r, 1);
    EXPECT_EQ(after.probe(0).act_kind, 7);
    EXPECT_EQ(after.probe(0).act_out, 1u);
    EXPECT_EQ(after.probe(0).act_back, 1u);
    std::error_code ec;
    fs::remove(path, ec);
}

// GOCS v224: on Scene1 the walking civilians roll acts, and the act state round-trips.
GOC_TEST(civilians_act_scene1_rolls_and_round_trips_v224) {
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream fin(scene, std::ios::binary);
    if (!fin) { std::puts("  (skipped: no install)"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(fin), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    EXPECT(w.load(secs));
    for (int i = 0; i < 1200; ++i) w.debug_run_ticks(1);
    const std::size_t n = w.civilians().civilian_count();
    int bits = 0, acting = 0;
    std::vector<CivilianDirector::CivProbe> before;
    for (std::size_t k = 0; k < n; ++k) {
        before.push_back(w.civilians().probe(k));
        if (before.back().act_bit) ++bits;
        if (before.back().act_stage != 0) ++acting;
    }
    std::printf("  scene1 t=1200: civs %zu, bit 7 %d, acting %d\n", n, bits, acting);
    EXPECT(bits > 0);
    EXPECT(acting > 0);
    const std::string path = goctest::temp_fixture("goc_civilians_act_v224");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World w2;
    EXPECT(w2.load(secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", path));
    EXPECT_EQ(w2.civilians().civilian_count(), n);
    for (std::size_t k = 0; k < n && k < w2.civilians().civilian_count(); ++k) {
        const auto a = before[k], b = w2.civilians().probe(k);
        EXPECT_EQ(a.act_bit, b.act_bit);
        EXPECT_EQ(static_cast<int>(a.act_kind), static_cast<int>(b.act_kind));
        EXPECT_EQ(static_cast<int>(a.act_stage), static_cast<int>(b.act_stage));
        EXPECT_EQ(static_cast<int>(a.act_t9), static_cast<int>(b.act_t9));
        EXPECT_EQ(static_cast<int>(a.act_t10), static_cast<int>(b.act_t10));
        EXPECT_EQ(a.act_out, b.act_out);
        EXPECT_EQ(a.act_back, b.act_back);
    }
    // The run goes on identically from the load.
    for (int i = 0; i < 200; ++i) {
        w.debug_run_ticks(1);
        w2.debug_run_ticks(1);
    }
    int diff = 0;
    for (std::size_t k = 0; k < n; ++k) {
        const auto a = w.civilians().probe(k), b = w2.civilians().probe(k);
        if (a.act_kind != b.act_kind || a.act_stage != b.act_stage || a.act_bit != b.act_bit) ++diff;
    }
    EXPECT_EQ(diff, 0);
    EXPECT_EQ(goc::core::current_save_version(), 304u);   // civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    std::filesystem::remove(path);
}


// ---- Round 2 -------------------------------------------------------------------------------

namespace {
struct ConstRng : goc::core::IRng {
    std::uint32_t v;
    std::uint64_t draws = 0;
    explicit ConstRng(std::uint32_t x) : v(x) {}
    std::uint32_t next_u32() override { ++draws; return v; }
    void seed(std::uint32_t) override {}
};

// Walks the fixture's man down his pavement column; true when +0x64 bit 7 was cleared on the way.
bool walk_clears_bit7(std::uint32_t value, std::uint8_t tag) {
    ActFixture f;
    f.man().raw_tag = tag;
    f.cd.set_act_bit(0, true);
    f.man().look_tick = 65;   // never a 32nd update: tail_acts rolls no act
    ConstRng r(value);
    f.mv.order_goto(0, 10, 22);
    for (int i = 0; i < 600 && !f.mv.goto_done(0); ++i) {
        f.mv.tick(f.es, r, 1);
        f.cd.tail_acts(f.es, f.mv, r);
        if (!f.cd.probe(0).act_bit) return true;
    }
    return false;
}
}  // namespace

// CIVROW1: a class-16 walker's Walk goal ends in the mover (0x5D2740 -> LABEL_646
// @0x5D6A1C: pop, vt+0x80) and the vt+0x80 is 0x5D7110, whose head draws rand(0x296) and clears
// +0x64 bit 7 on & 7 == 0. Every draw 0 -> the bit is cleared on the walk; every draw
// 1 -> never; a man of another class keeps it (the director's civilians only).
GOC_TEST(civilians_r2_mover_goal_end_vt80_clears_bit7_5D7110) {
    EXPECT(walk_clears_bit7(0, 16));
    EXPECT(!walk_clears_bit7(1, 16));
    EXPECT(!walk_clears_bit7(0, 24));
}

// 0x5DD9D0(pos, 1) (05D/005DD9D0.txt): rand(0x2A9) & 1 picks x's run (set:
// -1..+1, clear: +1..-1), rand(0x2AA) & 1 y's, rand(0x2AB) & 1 the nesting (set: x inner).
// Exactly three draws whatever the square holds.
GOC_TEST(civilians_r2_body_search_order_5DD9D0) {
    {
        ConstRng r(1);
        const auto o = MovementSystem::body_scan_order_5DD9D0(10, 20, 1, r);
        EXPECT_EQ(r.draws, 3u);
        EXPECT_EQ(o.size(), 9u);
        EXPECT(o[0] == std::make_pair(9, 19));
        EXPECT(o[1] == std::make_pair(10, 19));
        EXPECT(o[3] == std::make_pair(9, 20));
        EXPECT(o[8] == std::make_pair(11, 21));
    }
    {
        ScriptRng r(1);
        r.script = {0, 0, 0};   // x +1..-1, y +1..-1, y inner
        const auto o = MovementSystem::body_scan_order_5DD9D0(10, 20, 1, r);
        EXPECT_EQ(r.draws, 3u);
        EXPECT(o[0] == std::make_pair(11, 21));
        EXPECT(o[1] == std::make_pair(11, 20));
        EXPECT(o[2] == std::make_pair(11, 19));
        EXPECT(o[3] == std::make_pair(10, 21));
        EXPECT(o[8] == std::make_pair(9, 19));
    }
}

// Each street-tile entry of a class-16 walker runs the search
// (three draws) while his +0x64 bits 8-10 are clear (always, with no body markers), and each of
// his Walk goal ends draws 0x5D7110's rand(0x296). Compare identical
// class-16 walks with and without the cooldown so the goal draws cancel.
GOC_TEST(civilians_r2_street_entry_draws_three_5D2740) {
    const auto run = [](std::uint8_t tag, std::uint8_t cool, int& entries) {
        ActFixture f;
        f.man().raw_tag = tag;
        f.man().body_cool = cool;
        f.cd.set_act_bit(0, true);
        ConstRng r(9);   // no jitter and no bit-7 clear
        f.mv.order_goto(0, 10, 22);
        entries = 0;
        for (int i = 0; i < 600 && !f.mv.goto_done(0); ++i) {
            const int col = f.man().fine_col, row = f.man().fine_row;
            f.mv.tick(f.es, r, 1);
            if (f.man().fine_col != col || f.man().fine_row != row) ++entries;
            EXPECT_EQ(static_cast<int>(f.man().body_cool),
                      std::max(0, static_cast<int>(cool) - entries));
        }
        EXPECT(f.mv.goto_done(0));
        return static_cast<long long>(r.draws);
    };
    int clear = 0, cooling = 0;
    const auto hot_draws = run(16, 0, clear);
    const auto cool_draws = run(16, 7, cooling);
    EXPECT(clear >= 5);
    EXPECT_EQ(clear, cooling);
    EXPECT_EQ(hot_draws - cool_draws, 3LL * std::min(clear, 7));
    int other = 0;
    const auto other_draws = run(0, 0, other);
    EXPECT_EQ(clear, other);
    const auto ends = hot_draws - other_draws - 3LL * clear;
    EXPECT(ends >= 1 && ends <= clear);
}


// ---- Round 3: stage B ----------------------------------------------------

namespace {
// The fixture's man plus a dead civilian (index 1) lying at (bc, br), not yet listed.
struct BodyFixture : ActFixture {
    explicit BodyFixture(std::uint16_t bc = 10, std::uint16_t br = 19, std::uint8_t tag = 16) {
        Entity d;
        d.kind = EntityKind::Person;
        d.raw_tag = tag;
        d.fine_col = bc;
        d.fine_row = br;
        d.sub_x = 48;
        d.sub_y = 48;
        d.alive = false;
        d.action = 13;
        es.add(d);
        mv.bind(es);
        cd.bind(es, g, mv);
    }
    Entity& body() { return es.all_mutable()[1]; }
};
}  // namespace

// 0x5D2740 L895: a death's fall end puts the body at the head of its cell's body
// list +0x24 (vt+0x38 = 0x4094EE -> 0x61F1B0, head-prepend) and, on 0x5D2740's own death, makes
// the 0x5212C0 marker: +0x68 := it, mode 3, the dead man its first person, the ring seeded at his
// Pos with a3 = 2 (side (rand & 1) + 4). A death of the hood's 0x6F22D0 lists the body, no marker.
GOC_TEST(civilians_r3_fall_end_lists_body_and_makes_marker_5D2740) {
    BodyFixture f;
    goc::core::DefaultRng rng(7);
    f.mv.body_fall_end(f.es.all_mutable(), 1, true, rng);
    EXPECT_EQ(f.mv.body_head(10, 19), 2u);
    EXPECT_EQ(f.body().marker1, 1u);
    EXPECT_EQ(f.mv.records().size(), 1u);
    if (f.mv.records().size() != 1) return;
    const auto& m = f.mv.records()[0];
    EXPECT_EQ(static_cast<int>(m.mode), 3);
    EXPECT_EQ(m.people.size(), 1u);
    EXPECT(m.people.size() == 1 && m.people[0] == 2u);
    EXPECT(m.ring.side == 4 || m.ring.side == 5);
    EXPECT(!m.done);
    // A second body on the same cell, a hood's: the head now, no marker of its own.
    Entity h = f.body();
    h.marker1 = 0;
    h.body_seq = 0;
    h.raw_tag = 29;
    f.es.add(h);
    f.mv.body_fall_end(f.es.all_mutable(), 2, false, rng);
    EXPECT_EQ(f.mv.body_head(10, 19), 3u);
    EXPECT_EQ(f.es.all()[2].marker1, 0u);
    EXPECT_EQ(f.mv.records().size(), 1u);
}

// + 0x5DD910: a class-16 walker entering a street tile next to a body whose +0x68 is set
// joins it: +0x68 := the marker, he is added to its list, the +0x64 bits 8-10 go to 7, his goals go
// (code 0) and he walks to a spot off the marker's ring, then stands the Stop of 127 + rand(0x2A7)
// & 0x7F; a joined walker (+0x68 set) never joins again.
// 0x5D2740: a detour uses the same street hook. Fast
// pavement refreshes the run row and skips the body draw and cooldown.
GOC_TEST(ext_civilian_detour_street_entry_5D2740) {
    ActFixture f;
    ScriptRng rng(9);
    bool gate = false, run = false;
    auto step = [&](int row, std::uint8_t shape) {
        f.g.at_mutable(10, row)->shape = shape;
        EXPECT(f.mv.civilian_detour_step(0, f.man(), 10 * 96 + 40, row * 96 + 48,
                                         0, 1, gate, run, rng));
        EXPECT(!gate);
    };
    f.man().body_cool = 1;
    step(18, 54);
    EXPECT(run);
    EXPECT_EQ(f.man().body_cool, 1);
    EXPECT_EQ(rng.draws, 1u);
    step(19, 1);
    EXPECT(!run);
    EXPECT_EQ(f.man().body_cool, 0);
    EXPECT_EQ(rng.draws, 2u);
    step(20, 1);
    EXPECT_EQ(rng.draws, 5u);
}

GOC_TEST(ext_civilian_weekly_home_even_with_a_yielded_walk_5D1EC0) {
    const auto check = [](goc::core::OrderKind kind, int relocations) {
        ActFixture f;
        goc::core::DefaultRng rng(11);
        goc::core::OrderSystem orders;
        orders.bind(f.es);
        goc::core::Order go;
        go.kind = kind;
        go.dest_col = 10;
        go.dest_row = 24;
        orders.assign(0, go);
        EXPECT(f.cd.person_pass_begin(f.es.size()));
        f.cd.update_person(0, f.es, f.mv, &orders, rng, 1);
        f.mv.order_goto(0, 10, 24);
        auto& e = f.man();
        // Give the saved home a door onto open pavement (0x609CF0).
        // The tiny act fixture has no type-9 fallback if that gate fails.
        f.g.at_mutable(11, 16)->word_0c = 0;
        f.cd.set_template_exits({{0, 0, 0, 0}});
        const std::vector<std::uint8_t> open(376, 1);
        f.mv.set_walk_quadrants(open.data(), open.size());
        e.home_col = 11;
        e.home_row = 16;
        EXPECT(f.cd.site_gate(11, 16, f.mv, nullptr));
        e.marker1 = 1;
        e.flee_from1 = 2;
        e.flee_walk = true;
        EXPECT_EQ(f.cd.weekly_redistribute(f.es, f.mv, rng, &orders), relocations);
        EXPECT_EQ(e.marker1, 0u);
        EXPECT_EQ(e.flee_from1, 0u);
        EXPECT(!e.flee_walk);
        EXPECT(orders.queue(0) && !orders.queue(0)->has_current());
        EXPECT(!f.mv.walk_probe(0).directed);
        EXPECT_EQ(e.fine_col, e.home_col);
        EXPECT_EQ(e.fine_row, e.home_row);
        EXPECT_EQ(e.action, 2);
        EXPECT_EQ(e.frame, 0);
    };
    // The fixture has only one possible location. The return count
    // distinguishes relocation back to that cell from the home step.
    check(goc::core::OrderKind::GoTo, 1);
    check(goc::core::OrderKind::GuardLocation, 0);
}

GOC_TEST(ext_civilian_body_join_replaces_explicit_goals_5DD910) {
    BodyFixture f(11, 20);
    goc::core::DefaultRng rng(11);
    goc::core::OrderSystem orders;
    orders.bind(f.es);
    goc::core::Order go;
    go.kind = goc::core::OrderKind::GoTo;
    go.dest_col = 10;
    go.dest_row = 24;
    orders.assign(0, go);
    EXPECT(f.cd.person_pass_begin(f.es.size()));
    f.cd.update_person(0, f.es, f.mv, &orders, rng, 1);
    f.mv.body_fall_end(f.es.all_mutable(), 1, true, rng);
    f.mv.order_goto(0, 10, 24);
    for (int k = 0; k < 2000 && !f.man().marker1; ++k) {
        f.mv.tick(f.es, rng, 1);
        f.cd.tail_person(0, f.es, f.mv, rng, &orders);
    }
    EXPECT_EQ(f.man().marker1, 1u);
    EXPECT(orders.queue(0) && !orders.queue(0)->has_current());
    EXPECT_EQ(f.cd.probe(0).code, 0);
    EXPECT(f.cd.probe(0).onlook >= 127 && f.cd.probe(0).onlook <= 254);
}

GOC_TEST(civilians_r3_walker_joins_body_walks_to_spot_and_stands_5DD910) {
    BodyFixture f(11, 20);
    goc::core::DefaultRng rng(11);
    f.mv.body_fall_end(f.es.all_mutable(), 1, true, rng);
    f.cd.set_act_bit(0, true);   // no act on the way
    f.man().look_tick = 65;
    f.mv.order_goto(0, 10, 24);
    bool joined = false;
    int stop = -1;
    for (int i = 0; i < 2000; ++i) {
        f.mv.tick(f.es, rng, 1);
        f.cd.tail_acts(f.es, f.mv, rng);
        if (!joined && f.man().marker1 != 0) {
            joined = true;
            EXPECT_EQ(f.man().marker1, 1u);
            EXPECT_EQ(static_cast<int>(f.man().body_cool), 7);
            EXPECT_EQ(static_cast<int>(f.cd.probe(0).code), 0);
            EXPECT(f.cd.probe(0).walking);
            EXPECT(f.cd.probe(0).onlook >= 127 && f.cd.probe(0).onlook <= 254);
        }
        if (!joined) continue;
        f.cd.tick(f.es, f.mv, nullptr, rng, 1);
        if (f.cd.probe(0).stop >= 0) {
            stop = f.cd.probe(0).stop;
            break;
        }
    }
    EXPECT(joined);
    EXPECT(stop >= 120 && stop <= 254);
    const auto& m = f.mv.records()[0];
    EXPECT_EQ(m.people.size(), 2u);
    EXPECT(m.people.size() == 2 && m.people[1] == 1u);
    EXPECT_EQ(f.cd.probe(0).onlook, -1);
}

// with the +0x64 bits 8-10 set a street-tile entry takes one off and searches nothing
// (no draw); at 0 the search draws its three again.
GOC_TEST(civilians_r3_entry_countdown_skips_the_search_5D2740) {
    const auto run = [](std::uint8_t cool, int& entries) {
        ActFixture f;
        f.cd.set_act_bit(0, true);
        f.man().body_cool = cool;
        ConstRng r(9);
        f.mv.order_goto(0, 10, 22);
        entries = 0;
        for (int i = 0; i < 600 && !f.mv.goto_done(0); ++i) {
            const int c = f.man().fine_col, rw = f.man().fine_row;
            f.mv.tick(f.es, r, 1);
            if (f.man().fine_col != c || f.man().fine_row != rw) ++entries;
        }
        EXPECT_EQ(static_cast<int>(f.man().body_cool), 0);
        return static_cast<long long>(r.draws);
    };
    int e0 = 0, e3 = 0;
    const long long d0 = run(0, e0), d3 = run(3, e3);
    EXPECT_EQ(e0, e3);
    EXPECT(e0 >= 5);
    EXPECT_EQ(d0 - d3, 9LL);   // three entries x three draws
}

// 0x521E10 from Game_tick @0x66471A: a marker ticks when ((city+0x504 >> 1) + serial) & 0xF == 0,
// once per 16 person updates; a dead person on a mode-3 marker reseeds its ring at his Pos
// (0x60BE90: three draws) while the list's count <= side * (side - 1) / 2; past that, nothing.
GOC_TEST(ext_marker_phase_follows_the_frame_byte_663EF0) {
    BodyFixture f;
    goc::core::DefaultRng seed(3);
    f.mv.body_fall_end(f.es.all_mutable(), 1, true, seed);
    ConstRng r(0);
    const auto serial = f.mv.records().front().serial;
    // Two consecutive light frames simulate a restarted alternator.
    for (unsigned i = 0; i < 300; ++i) {
        const bool heavy = i < 15 ? (i & 1u) != 0 : (i & 1u) == 0;
        const auto before = r.draws;
        f.mv.tick_records(f.es.all(), r, heavy);
        const auto frame = static_cast<std::uint8_t>(i);
        const bool due = heavy && (((frame >> 1) + serial) & 15u) == 0;
        EXPECT_EQ(r.draws - before, due ? 3u : 0u);
    }
}

GOC_TEST(civilians_r3_marker_tick_reseeds_while_few_521E10) {
    BodyFixture f;
    goc::core::DefaultRng seed_rng(3);
    f.mv.body_fall_end(f.es.all_mutable(), 1, true, seed_rng);
    ConstRng r(0);   // side := 0 + 4 at every reseed
    for (int i = 0; i < 64; ++i) f.mv.tick_records(f.es.all(), r, (i & 1) != 0);
    EXPECT_EQ(r.draws, 6u);   // two due updates, one dead person, three draws each
    EXPECT_EQ(f.mv.records()[0].ring.side, 4);
    // Seven people on a side-4 ring (4 * 3 / 2 = 6): no reseed.
    for (int k = 0; k < 6; ++k) {
        Entity w = f.man();
        w.marker1 = 0;
        f.es.add(w);
    }
    auto& m = const_cast<MovementSystem::Record68&>(f.mv.records()[0]);
    for (std::uint32_t k = 3; k <= 8; ++k) m.people.push_back(k);
    ConstRng r2(0);
    for (int i = 0; i < 64; ++i) f.mv.tick_records(f.es.all(), r2, (i & 1) != 0);
    EXPECT_EQ(r2.draws, 0u);
}

// World_cleanup_week 0x663A00: a body not held by a crime record (+0x50 == 0, 0x405BFF)
// ages 0 -> 1 -> 2 and goes at the third rollover (off its cell's body list, no longer drawn);
// a held one does not age. Deletes every marker; CHOICE (main's ruling): the body's
// +0x68 is cleared with it (retail keeps a pointer to freed memory).
GOC_TEST(civilians_r3_body_ages_and_goes_at_the_third_rollover_663A00) {
    BodyFixture f;
    goc::core::DefaultRng rng(5);
    f.mv.body_fall_end(f.es.all_mutable(), 1, true, rng);
    std::vector<bool> held(f.es.size(), false);
    f.mv.week_cleanup_bodies(f.es.all_mutable(), held);
    EXPECT_EQ(static_cast<int>(f.body().body_age), 1);
    EXPECT(!f.body().corpse_swept);
    EXPECT_EQ(f.body().marker1, 0u);          // CHOICE: cleared with the marker
    EXPECT(f.mv.records().empty());
    EXPECT_EQ(f.mv.body_head(10, 19), 2u);    // still on its cell, no longer joinable
    held[1] = true;
    f.mv.week_cleanup_bodies(f.es.all_mutable(), held);
    EXPECT_EQ(static_cast<int>(f.body().body_age), 1);   // a crime record holds him
    held[1] = false;
    f.mv.week_cleanup_bodies(f.es.all_mutable(), held);
    EXPECT_EQ(static_cast<int>(f.body().body_age), 2);
    EXPECT(!f.body().corpse_swept);
    f.mv.week_cleanup_bodies(f.es.all_mutable(), held);
    EXPECT(f.body().corpse_swept);
    EXPECT_EQ(f.mv.body_head(10, 19), 0u);
    EXPECT_EQ(f.body().body_seq, 0u);
}

// Scene1: a body dropped on a street, the walkers around it join; the bodies, the marker and the
// joins round-trip through GOCS v234 and the run goes on identically from the load.
GOC_TEST(civilians_r3_scene1_body_marker_round_trips_v234) {
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream fin(scene, std::ios::binary);
    if (!fin) { std::puts("  (skipped: no install)"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(fin), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    EXPECT(w.load(secs));
    for (int i = 0; i < 400; ++i) w.debug_run_ticks(1);
    // Five walking civilians on street tiles drop dead where they stand.
    int dropped = 0;
    const auto& all = w.entities().all();
    for (std::size_t k = 0; k < w.civilians().civilian_count() && dropped < 5; ++k) {
        const auto p = w.civilians().probe(k);
        if (!p.walking || p.entity >= all.size() || !all[p.entity].alive) continue;
        if (w.debug_drop_body(p.entity + 1)) ++dropped;
    }
    EXPECT_EQ(dropped, 5);
    for (int i = 0; i < 800; ++i) w.debug_run_ticks(1);
    const auto& marks = w.movement().records();
    std::size_t joiners = 0;
    for (const auto& m : marks) joiners += m.people.size() - 1;
    std::printf("  scene1: %zu markers, %zu joiners\n", marks.size(), joiners);
    EXPECT_EQ(marks.size(), 5u);
    EXPECT(joiners > 0);
    const std::string path = goctest::temp_fixture("goc_civilians_body_v234");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World w2;
    EXPECT(w2.load(secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", path));
    const auto same = [&]() {
        const auto& a = w.movement().records();
        const auto& b = w2.movement().records();
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (a[i].people != b[i].people || a[i].ring.col != b[i].ring.col ||
                a[i].ring.row != b[i].ring.row || a[i].ring.side != b[i].ring.side ||
                a[i].serial != b[i].serial)
                return false;
        const auto& ea = w.entities().all();
        const auto& eb = w2.entities().all();
        if (ea.size() != eb.size()) return false;
        for (std::size_t i = 0; i < ea.size(); ++i)
            if (ea[i].marker1 != eb[i].marker1 || ea[i].body_cool != eb[i].body_cool ||
                ea[i].body_seq != eb[i].body_seq || ea[i].corpse_swept != eb[i].corpse_swept ||
                ea[i].fine_col != eb[i].fine_col || ea[i].fine_row != eb[i].fine_row)
                return false;
        return true;
    };
    EXPECT(same());
    for (int i = 0; i < 300; ++i) {
        w.debug_run_ticks(1);
        w2.debug_run_ticks(1);
    }
    EXPECT(same());
    std::filesystem::remove(path);
}

// ---- round 4: (the bird flocks, list +0xC4) ----------------------------------

// 0x6240C0 (frame = rand(0x245) % 8), 0x624220 (rand(0x248) % 3: 0 = +0x2C, 1 = +0x30, 2 = both,
// each part its own rand(0x245) frame), then 0x624550's eight placement draws.
GOC_TEST(civilians_r4_bird_flock_make_draws_6240C0_624220_624550) {
    using goc::core::BirdFlock;
    using goc::core::BirdSystem;
    ScriptRng r(1);
    // frame 13 % 8 = 5; 5 % 3 = 2 (both); A 9 % 8 = 1; B 2; col 205 % 200 = 5; row 170 % 160 = 10;
    // dx: 1 & 1 -> +1; dy: 0 -> -1, the (1, -1) arm (0x251-0x254): A.sx = 3 % 8 + 44 = 47,
    // A.sy = 40 - 20 % 14 = 34, B.sx = 40 - 1 % 14 = 39, B.sy = 7 % 8 + 44 = 51.
    r.script = {13, 5, 9, 2, 205, 170, 1, 0, 3, 20, 1, 7};
    const BirdFlock f = BirdSystem::make(r);
    EXPECT_EQ(r.draws, 12u);
    EXPECT_EQ(static_cast<int>(f.lead.frame), 5);
    EXPECT(f.has_a && f.has_b);
    EXPECT_EQ(static_cast<int>(f.a.frame), 1);
    EXPECT_EQ(static_cast<int>(f.b.frame), 2);
    EXPECT_EQ(f.dx, 1);
    EXPECT_EQ(f.dy, -1);
    EXPECT_EQ(static_cast<int>(f.lead.col), 5);
    EXPECT_EQ(static_cast<int>(f.lead.row), 10);
    EXPECT_EQ(static_cast<int>(f.lead.sub_x), 48);
    EXPECT_EQ(static_cast<int>(f.lead.sub_y), 48);
    // city+0x94C[3*1 - 1] = 4, city+0x955[2] = 0 (0x650EE0 @0x651DD8 / @0x651E15).
    EXPECT_EQ(static_cast<int>(f.lead.facing), 4);
    EXPECT_EQ(static_cast<int>(f.lead.facing_flip), 0);
    EXPECT_EQ(static_cast<int>(f.a.col), 5);
    EXPECT_EQ(static_cast<int>(f.a.row), 10);
    EXPECT_EQ(static_cast<int>(f.a.sub_x), 47);
    EXPECT_EQ(static_cast<int>(f.a.sub_y), 34);
    EXPECT_EQ(static_cast<int>(f.b.sub_x), 39);
    EXPECT_EQ(static_cast<int>(f.b.sub_y), 51);
    EXPECT_EQ(static_cast<int>(f.a.facing), 4);
    EXPECT_EQ(f.lead.wobble, 0);
    EXPECT_EQ(f.lead.wobble_step, 1);   // 0x6240C0: +0x20 = 1
    // rand(0x248) % 3 == 0: only +0x2C; the four follower draws are taken all the same.
    ScriptRng r0(1);
    r0.script = {0, 3, 0, 0, 0, 1, 1, 0, 0, 0, 0};
    const BirdFlock g = BirdSystem::make(r0);
    EXPECT_EQ(r0.draws, 11u);
    EXPECT(g.has_a && !g.has_b);
    EXPECT_EQ(g.dx, 1);
    EXPECT_EQ(g.dy, 1);
    EXPECT_EQ(static_cast<int>(g.a.sub_x), 40);   // 40 - 0 % 14 (0x24D)
    EXPECT_EQ(static_cast<int>(g.a.sub_y), 44);   // 0 % 8 + 44 (0x24E)
    // 0x654C50 L911: fifty flocks.
    goc::core::Msvc1998Rng m(7);
    BirdSystem s;
    s.generate(m);
    EXPECT_EQ(s.flocks().size(), 50u);
    for (const BirdFlock& k : s.flocks()) EXPECT(k.has_a || k.has_b);
}

// 0x624020: frame += speed (wrap at n = 8); +0x1C += +0x20 * speed; rand(0x246) & 0xF nonzero
// re-rolls the step to rand(0x247) % 3 - 1; past +-10 it turns back.
GOC_TEST(civilians_r4_bird_wobble_624020) {
    using goc::core::BirdPart;
    using goc::core::BirdSystem;
    BirdPart p;
    p.frame = 6;
    p.wobble = 9;
    p.wobble_step = 1;
    ScriptRng r(1);
    r.script = {0x10};   // & 0xF == 0: no re-roll
    BirdSystem::wobble(p, 2, r);
    EXPECT_EQ(r.draws, 1u);
    EXPECT_EQ(static_cast<int>(p.frame), 0);   // 8 % 8
    EXPECT_EQ(p.wobble, 11);
    EXPECT_EQ(p.wobble_step, -1);              // > 10
    r.script = {1, 5};   // re-roll: 5 % 3 - 1 = 1
    BirdSystem::wobble(p, 2, r);
    EXPECT_EQ(r.draws, 3u);
    EXPECT_EQ(p.wobble, 9);                    // 11 + (-1) * 2, the old step
    EXPECT_EQ(p.wobble_step, 1);
    EXPECT_EQ(static_cast<int>(p.frame), 2);
    p.wobble = -9;
    p.wobble_step = -1;
    r.script = {0x20};
    BirdSystem::wobble(p, 2, r);
    EXPECT_EQ(p.wobble, -11);
    EXPECT_EQ(p.wobble_step, 1);               // < -10
}

// 0x624CE0: each part moves 4 * speed sub-units a tick along (dx, dy); the flock is re-placed
// (0x624550) only when every part changed cell this tick onto no cell of the map.
GOC_TEST(civilians_r4_bird_flight_respawns_when_all_parts_leave_624CE0) {
    using goc::core::BirdFlock;
    using goc::core::BirdSystem;
    BirdFlock f;
    f.dx = 1;
    f.dy = 1;
    f.has_a = true;
    f.lead.col = 9;
    f.lead.row = 2;
    f.lead.sub_x = 92;
    f.lead.sub_y = 10;
    f.a = f.lead;
    f.a.sub_x = 80;
    const CityGrid g = town(2, 2);   // fine 10 x 10
    ScriptRng r(1);
    r.script = {0, 0};   // the two wobbles, no re-roll
    // The leader crosses into col 10 (off the map); +0x2C stays on its cell: no re-place.
    EXPECT(!BirdSystem::fly(f, &g, 1, r));
    EXPECT_EQ(r.draws, 2u);
    EXPECT_EQ(static_cast<int>(f.lead.col), 10);
    EXPECT_EQ(static_cast<int>(f.lead.sub_x), 0);
    EXPECT_EQ(static_cast<int>(f.lead.sub_y), 14);
    EXPECT_EQ(static_cast<int>(f.a.sub_x), 84);
    // Both cross at once, the leader to col 11 and +0x2C to col 10: both off the map.
    f.lead.sub_x = 92;
    f.a.sub_x = 92;
    r.script = {0, 0};
    const std::uint64_t d0 = r.draws;
    EXPECT(BirdSystem::fly(f, &g, 1, r));
    EXPECT_EQ(r.draws - d0, 2u + 8u);   // the wobbles, then 0x624550's eight
    EXPECT_EQ(static_cast<int>(f.lead.sub_x), 48);
    EXPECT_EQ(static_cast<int>(f.lead.sub_y), 48);
    EXPECT_EQ(f.a.col, f.lead.col);
    // The same crossing onto the map (a part's new cell exists): no re-place.
    BirdFlock h;
    h.dx = -1;
    h.dy = 1;
    h.has_b = true;
    h.lead.col = 6;
    h.lead.row = 2;
    h.lead.sub_x = 2;
    h.lead.sub_y = 50;
    h.b = h.lead;
    r.script = {0, 0};
    EXPECT(!BirdSystem::fly(h, &g, 1, r));
    EXPECT_EQ(static_cast<int>(h.lead.col), 5);
    EXPECT_EQ(static_cast<int>(h.lead.sub_x), 94);
    // Off the map but still on its cell (no change): no re-place either.
    BirdFlock o;
    o.dx = 1;
    o.dy = 1;
    o.has_a = true;
    o.lead.col = 30;
    o.lead.row = 30;
    o.a = o.lead;
    r.script = {0, 0};
    EXPECT(!BirdSystem::fly(o, &g, 1, r));
    EXPECT_EQ(static_cast<int>(o.lead.sub_x), 52);
    // Speed 3: 12 sub-units a tick.
    r.script = {0, 0};
    (void)BirdSystem::fly(o, &g, 3, r);
    EXPECT_EQ(static_cast<int>(o.lead.sub_x), 64);
}

// Scene1's section-5 L3 flocks load as authored, fly in the heavy branch, and round-trip v238.
GOC_TEST(civilians_r4_scene1_birds_load_fly_and_round_trip_v238) {
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream fin(scene, std::ios::binary);
    if (!fin) { std::puts("  (skipped: no install)"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(fin), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    EXPECT(w.load(secs));
    const auto& fl = w.birds().flocks();
    std::size_t parts = 0;
    for (const auto& f : fl) parts += 1 + (f.has_a ? 1 : 0) + (f.has_b ? 1 : 0);
    std::printf("  scene1: %zu flocks, %zu birds\n", fl.size(), parts);
    EXPECT(!fl.empty());
    for (const auto& f : fl) {
        EXPECT(f.dx == 1 || f.dx == -1);
        EXPECT(f.dy == 1 || f.dy == -1);
        EXPECT_EQ(static_cast<int>(f.lead.frame) < goc::core::BirdSystem::kFrames, true);
    }
    const auto before = fl.front();
    w.debug_run_ticks(2);   // one heavy branch
    const auto& after = w.birds().flocks().front();
    const int moved = (after.lead.col - before.lead.col) * 96 + after.lead.sub_x - before.lead.sub_x;
    EXPECT(moved == 4 * before.dx || after.lead.sub_x == 48);   // 4 * speed, or a re-place
    for (int i = 0; i < 200; ++i) w.debug_run_ticks(1);
    const std::string path = goctest::temp_fixture("goc_civilians_birds_v238");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World w2;
    EXPECT(w2.load(secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", path));
    const auto same = [&]() {
        const auto& a = w.birds().flocks();
        const auto& b = w2.birds().flocks();
        if (a.size() != b.size()) return false;
        const auto eq = [](const goc::core::BirdPart& x, const goc::core::BirdPart& y) {
            return x.col == y.col && x.row == y.row && x.sub_x == y.sub_x && x.sub_y == y.sub_y &&
                   x.facing == y.facing && x.frame == y.frame && x.facing_flip == y.facing_flip &&
                   x.wobble == y.wobble && x.wobble_step == y.wobble_step;
        };
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!eq(a[i].lead, b[i].lead) || a[i].dx != b[i].dx || a[i].dy != b[i].dy ||
                a[i].has_a != b[i].has_a || a[i].has_b != b[i].has_b ||
                (a[i].has_a && !eq(a[i].a, b[i].a)) || (a[i].has_b && !eq(a[i].b, b[i].b)))
                return false;
        return true;
    };
    EXPECT(same());
    for (int i = 0; i < 300; ++i) {
        w.debug_run_ticks(1);
        w2.debug_run_ticks(1);
    }
    EXPECT(same());
    std::filesystem::remove(path);
}
