// L02 (2026-12-03): the 1:1 combat items (the burning run's stride from the
// anim bank), (the death booked at the Die and the fall's end, the class dispatch and the
// lieutenant's corpse walker), (Msg_Dead's producer gates), (the throw goal's anim
// row), (the gun destroyed inside the Die) and (the Ambush exec's order of writes).
// The retail reads are (##).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "core/combat/choreo.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::TelegramKind;
using goc::core::World;

namespace {

struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override {
        ++drawn;
        return i < v.size() ? v[i++] : 0;
    }
    void seed(std::uint32_t) override {}
    std::size_t drawn = 0;
};

Entity person(std::uint16_t c, std::uint16_t r) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 16;
    e.fine_col = c;
    e.fine_row = r;
    e.sub_x = 48;
    e.sub_y = 48;
    return e;
}

bool install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    ctx->w.reanchor_systems();   // the order system's telegram sink and callbacks
    return ctx;
}

// A live free hood (raw tag 29, a gang, no squad) on the map, or SIZE_MAX.
std::size_t free_hood(World& w, int not_gang = -1) {
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.gang != not_gang && p.squad.empty() &&
            p.squad_leader1 == 0 && p.crew_leader_index1 == 0)
            return i;
    }
    return SIZE_MAX;
}

int dead_events(World& w, std::size_t i) {
    int n = 0;
    for (const auto& ev : w.telegram_feed().raw())
        if (ev.kind == TelegramKind::Dead && ev.reporter_index1 == i + 1) ++n;
    return n;
}

int records(const World& w, std::uint32_t index1) {
    int n = 0;
    for (const auto& r : w.telemetry().wk_death_book) n += r.index1 == index1 ? 1 : 0;
    return n;
}

// One person update per call, the loop stops when `done` holds (at most `max` updates).
template <class F>
int run_until(World& w, int max, F done) {
    for (int t = 1; t <= max; ++t) {
        w.debug_tick_orders();
        if (done()) return t;
    }
    return -1;
}

}  // namespace

// ---- ----------------------------------------------------------------------------------

// 0x5DC080 on the street, then the push's vt+0x80 (0x5D7110): rand(0x1D7), rand(0x1D8), rand(0x2A6) and
// one rand(0x296) - four draws - and case 9 writes animSet 12, action 1, anim Actions(12, 1) = 14,
// the run facing, and wraps the frame into the row (frame % nFrames, not reset).
GOC_TEST(w51_462_ignition_sets_the_on_fire_run_row) {
    goc::core::BurnEnv env;   // no grid: the street branch
    Entity e = person(10, 10);
    e.frame = 15;
    e.anim_set = 9;           // an armed man: the 12 overwrites the gun set
    ScriptRng r;
    r.v = {1, 1, 237, 5};     // dx 0, dy 0 -> forced (1, 0); timer 37; rand(0x296)
    EXPECT(goc::core::set_on_fire(e, env, r));
    EXPECT_EQ(static_cast<int>(e.burn_dx), 1);
    EXPECT_EQ(static_cast<int>(e.burn_dy), 0);
    EXPECT_EQ(static_cast<int>(e.burn_timer), 37);
    EXPECT_EQ(r.drawn, 4u);
    EXPECT_EQ(static_cast<int>(e.anim_set), 12);
    EXPECT_EQ(static_cast<int>(e.action), 1);
    EXPECT_EQ(static_cast<int>(e.anim_id), 14);   // the stock Actions(12, 1) with no table loaded
    EXPECT_EQ(static_cast<int>(e.facing),
              static_cast<int>(goc::core::MovementSystem::facing_from_delta(1, 0)));
    EXPECT_EQ(static_cast<int>(e.frame), 3);      // 15 % 12
}

// 0x5D2740 case 9: step = tickSpeed x the signed rate byte of the anim bank at
// (row, facing, frame), the frame read BEFORE it advances; then frame += tickSpeed, wrapped past
// the row's frame count.
GOC_TEST(w51_462_stride_reads_the_anim_bank) {
    goc::core::MovementSystem m;
    goc::core::AnimBankShape bank(101);
    bank[14].resize(8);
    for (auto& f : bank[14]) {
        f.n_frames = 12;
        for (int k = 1; k <= 12; ++k) f.strides.push_back(static_cast<std::int8_t>(k));
    }
    m.set_anim_shapes(bank);
    std::vector<Entity> all{person(10, 10)};
    all[0].alive = false;
    all[0].burning = true;
    all[0].anim_set = 12;
    all[0].action = 1;
    all[0].anim_id = 14;
    all[0].facing = 3;
    all[0].frame = 2;
    all[0].burn_dx = 1;
    all[0].burn_dy = 0;
    all[0].sub_x = 20;
    EXPECT_EQ(goc::core::tick_burning(all, nullptr, 1, nullptr, &m), 0);
    EXPECT_EQ(static_cast<int>(all[0].sub_x), 23);   // strides[2] = 3
    EXPECT_EQ(static_cast<int>(all[0].frame), 3);
    all[0].frame = 11;
    all[0].sub_x = 10;
    EXPECT_EQ(goc::core::tick_burning(all, nullptr, 2, nullptr, &m), 0);
    EXPECT_EQ(static_cast<int>(all[0].sub_x), 10 + 2 * 12);   // strides[11] = 12, ticks 2
    EXPECT_EQ(static_cast<int>(all[0].frame), 1);             // (11 + 2) % 12
}

// With no PeopleSprites bank (headless worlds) the stock row-14 rate byte, 4, stands in.
GOC_TEST(w51_462_stride_fallback_is_four) {
    std::vector<Entity> all{person(10, 10)};
    all[0].alive = false;
    all[0].burning = true;
    all[0].burn_dx = 1;
    all[0].burn_dy = 0;
    all[0].sub_x = 10;
    EXPECT_EQ(goc::core::tick_burning(all, nullptr, 3), 0);
    EXPECT_EQ(static_cast<int>(all[0].sub_x), 22);
}

// a new cell kills him when it is missing, built, or its +0x29 shape byte is above
// 0x36 (a boulevard, 54, is walkable; 56 is not).
GOC_TEST(w51_462_shape_above_0x36_is_a_wall) {
    std::vector<Cell> cells(25);
    for (std::size_t i = 0; i < cells.size(); ++i) {
        cells[i].fine_col = static_cast<std::uint16_t>(i % 5);
        cells[i].fine_row = static_cast<std::uint16_t>(i / 5);
    }
    CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    for (std::uint32_t y = 0; y < 5; ++y)
        for (std::uint32_t x = 0; x < 5; ++x)
            if (Cell* c = grid.at_mutable(x, y)) {
                c->type = 0;
                c->shape = 0;
            }
    Cell* wall = grid.at_mutable(3, 2);
    EXPECT(wall != nullptr);
    if (!wall) return;
    const auto run = [&](std::uint8_t shape) {
        wall->shape = shape;
        std::vector<Entity> all{person(2, 2)};
        all[0].alive = false;
        all[0].burning = true;
        all[0].burn_dx = 1;
        all[0].sub_x = 94;
        const int deaths = goc::core::tick_burning(all, &grid, 1);
        return std::pair<int, int>{deaths, all[0].fine_col};
    };
    EXPECT_EQ(run(56).first, 1);   // a median / junction above 0x36: Die in place
    EXPECT_EQ(run(56).second, 2);
    EXPECT_EQ(run(54).first, 0);   // the boulevard: he moves on
    EXPECT_EQ(run(54).second, 3);
}

// ---- ------------------------------------------------------------------------

// A burnt hood (animSet 12) falls on row 23 with no draw for the row, books nothing at the Die, and
// at the first pass of the fall's end (9 updates later) sends Msg_Dead and NO death-book record
// (0x5D2740 0x6F22D0). The kill is counted at the Die.
GOC_TEST(w51_463_burnt_hood_falls_and_books_no_record) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t v = free_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    w.orders().clear(v);
    goc::core::BurnEnv be;
    goc::core::DefaultRng rng(0xB2u);
    EXPECT(goc::core::set_on_fire(all[v], be, rng));
    all[v].burn_timer = 99;
    all[v].burn_dx = 0;
    all[v].burn_dy = 0;
    EXPECT_EQ(static_cast<int>(all[v].anim_set), 12);
    w.telegram_feed().raw().clear();
    const long long kills0 = w.telemetry().kills;
    const int t = run_until(w, 10, [&] { return all[v].falling; });
    EXPECT(t > 0);
    EXPECT(!all[v].burning);
    EXPECT_EQ(static_cast<int>(all[v].action), 23);
    EXPECT_EQ(w.telemetry().kills, kills0 + 1);
    EXPECT_EQ(dead_events(w, v), 0);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(v) + 1), 0);
    const int u = run_until(w, 20, [&] { return !all[v].falling; });
    EXPECT_EQ(u, 9);   // the first pass at frame nFrames - 1 ends an animSet-12 fall
    EXPECT_EQ(dead_events(w, v), 1);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(v) + 1), 0);
}

// A shot / struck hood (not burning) falls on a row 23..31, turns to the death row (action 13) at
// the fall's last frame and books Msg_Dead + the cause-2 record at the death row's last frame
// (0x5D2740): 9 + 8 = 17 updates with no bank loaded.
GOC_TEST(w51_463_shot_hood_books_at_the_death_rows_end) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t v = free_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    w.orders().clear(v);
    goc::core::DefaultRng rng(0x51u);
    w.telegram_feed().raw().clear();
    const long long kills0 = w.telemetry().kills;
    EXPECT(w.orders().die(v, w.entities_mutable(), rng));
    EXPECT(all[v].falling);
    EXPECT(!all[v].alive);
    EXPECT(all[v].action >= 23 && all[v].action <= 31);
    EXPECT_EQ(w.telemetry().kills, kills0 + 1);
    EXPECT(!w.orders().die(v, w.entities_mutable(), rng));   // the gate: already falling
    EXPECT_EQ(w.telemetry().kills, kills0 + 1);
    const int to_row = run_until(w, 30, [&] { return all[v].action == 13; });
    EXPECT_EQ(to_row, 9);
    EXPECT_EQ(dead_events(w, v), 0);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(v) + 1), 0);
    const int end = run_until(w, 30, [&] { return !all[v].falling; });
    EXPECT_EQ(end, 8);
    EXPECT_EQ(dead_events(w, v), 1);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(v) + 1), 1);
    for (const auto& r : w.telemetry().wk_death_book)
        if (r.index1 == v + 1) EXPECT_EQ(static_cast<int>(r.cause), 2);
}

// The gang command's Die 0x6D9C20: no fall - the record (unless burning) and Msg_Dead at the Die.
GOC_TEST(w51_463_command_books_at_the_die) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::uint32_t boss1 = 0;
    for (std::size_t g = 0; g < 4 && !boss1; ++g) boss1 = w.designated_boss_index1(g);
    EXPECT(boss1 != 0);
    if (!boss1) return;
    const std::size_t b = boss1 - 1;
    all[b].alive = true;
    all[b].custody = false;
    goc::core::DefaultRng rng(0x61u);
    w.telegram_feed().raw().clear();
    const std::size_t book0 = w.telemetry().wk_death_book.size();
    EXPECT(w.orders().die(b, w.entities_mutable(), rng));
    EXPECT(!all[b].alive);
    EXPECT(!all[b].falling);
    EXPECT_EQ(static_cast<int>(all[b].action), 13);
    EXPECT_EQ(dead_events(w, b), 1);
    EXPECT_EQ(w.telemetry().wk_death_book.size(), book0 + 1);
}

// 0x496FF0: a lieutenant files NO record himself; a class-16 corpse walker with a new id falls in
// his place and files it at its own fall end (the paper prints "First Last"); Msg_Dead is his,
// at the Die, and the corpse sends none (gang -1: gang 15).
GOC_TEST(w51_463_lieutenant_leaves_a_corpse_walker) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == 28 &&
            e.type_index == 31 && e.gang >= 0 && e.gang < 4)
            lt = i;
    }
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    w.orders().clear(lt);
    const std::size_t n0 = all.size();
    const std::uint32_t id0 = all[lt].id;
    goc::core::DefaultRng rng(0x71u);
    w.telegram_feed().raw().clear();
    EXPECT(w.orders().die(lt, w.entities_mutable(), rng));
    EXPECT(!all[lt].alive);
    EXPECT(!all[lt].falling);   // the man never falls
    EXPECT_EQ(dead_events(w, lt), 1);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(lt) + 1), 0);
    w.debug_run_ticks(1);       // the corpse joins the store at the world tick's boundary
    EXPECT_EQ(all.size(), n0 + 1);
    if (all.size() != n0 + 1) return;
    const std::size_t c = n0;
    EXPECT_EQ(static_cast<int>(all[c].raw_tag), 16);
    EXPECT(all[c].id != id0);
    EXPECT_EQ(all[c].gang, -1);
    EXPECT(all[c].falling);
    EXPECT_EQ(all[c].fine_col, all[lt].fine_col);
    const int end = run_until(w, 40, [&] { return !all[c].falling; });
    EXPECT(end > 0);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(c) + 1), 1);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(lt) + 1), 0);
    EXPECT_EQ(dead_events(w, c), 0);   // no second Msg_Dead
    EXPECT_EQ(dead_events(w, lt), 0);  // (the world tick's builders consumed his one raw event)
    const std::string name = w.news_person_name(static_cast<std::uint32_t>(c) + 1);
    EXPECT(name.find('`') == std::string::npos);   // "First Last", not "First `Nick' Last"
}

// 0x405FD3 -> 0x712810: the dead command and the dead lieutenant leave both cell chains at the
// Die, so no body of theirs is drawn in its last live pose (the iso view's body gate is
// Person && !alive && !corpse_swept); the lieutenant's corpse walker is drawn, falls and stays.
GOC_TEST(w51_463_dead_command_and_lieutenant_leave_their_cells) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::uint32_t boss1 = 0;
    for (std::size_t g = 0; g < 4 && !boss1; ++g) boss1 = w.designated_boss_index1(g);
    EXPECT(boss1 != 0);
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == 28 &&
            e.type_index == 31 && e.gang >= 0 && e.gang < 4 && i + 1 != boss1)
            lt = i;
    }
    EXPECT(lt != SIZE_MAX);
    if (!boss1 || lt == SIZE_MAX) return;
    const std::size_t b = boss1 - 1;
    all[b].alive = true;
    all[b].custody = false;
    goc::core::DefaultRng rng(0x62u);
    EXPECT(w.orders().die(b, w.entities_mutable(), rng));
    EXPECT(!all[b].alive);
    EXPECT(all[b].corpse_swept);
    w.orders().clear(lt);
    const std::size_t n0 = all.size();
    EXPECT(w.orders().die(lt, w.entities_mutable(), rng));
    EXPECT(!all[lt].alive);
    EXPECT(all[lt].corpse_swept);
    w.debug_run_ticks(1);   // the walker joins the store at the tick boundary
    EXPECT_EQ(all.size(), n0 + 1);
    if (all.size() != n0 + 1) return;
    EXPECT_EQ(static_cast<int>(all[n0].raw_tag), 16);
    EXPECT(!all[n0].corpse_swept);   // his body is the walker's
    run_until(w, 40, [&] { return !all[n0].falling; });
    EXPECT(!all[n0].alive);
    EXPECT(!all[n0].corpse_swept);   // drawn until the weekly sweep
}

// The police and F.B.I. fall ends file no record, no type-1 and no Msg_Dead (0x516A70 case 4, 0x425A90).
GOC_TEST(w51_463_police_victim_books_nothing) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 17)
            cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    w.orders().clear(cop);
    goc::core::DefaultRng rng(0x81u);
    w.telegram_feed().raw().clear();
    EXPECT(w.orders().die(cop, w.entities_mutable(), rng));
    EXPECT(all[cop].falling);
    const int end = run_until(w, 40, [&] { return !all[cop].falling; });
    EXPECT_EQ(end, 17);
    EXPECT_EQ(dead_events(w, cop), 0);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(cop) + 1), 0);
}

// A civilian (class 16, no gang) books the record at the fall's end and no Msg_Dead (gang 15).
GOC_TEST(w51_463_civilian_record_no_telegram) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 16 && all[i].gang < 0)
            civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    goc::core::DefaultRng rng(0x91u);
    w.telegram_feed().raw().clear();
    EXPECT(w.orders().die(civ, w.entities_mutable(), rng));
    const int end = run_until(w, 40, [&] { return !all[civ].falling; });
    EXPECT_EQ(end, 17);
    EXPECT_EQ(records(w, static_cast<std::uint32_t>(civ) + 1), 1);
    EXPECT_EQ(dead_events(w, civ), 0);
}

// The fall rows' length comes from the anim bank: a 7-frame fall row and a 5-frame death row book
// after 6 + 4 updates.
GOC_TEST(w51_463_fall_rows_use_the_bank_counts) {
    goc::core::MovementSystem m;
    goc::core::AnimBankShape bank(101);
    for (const int row : {38, 39, 40, 41, 43, 44, 45, 46, 48}) {
        bank[row].resize(8);
        for (auto& f : bank[row]) f.n_frames = 7;
    }
    bank[55].resize(8);
    for (auto& f : bank[55]) f.n_frames = 5;
    m.set_anim_shapes(bank);
    std::vector<Entity> all{person(10, 10)};
    all[0].alive = false;
    all[0].falling = true;
    all[0].action = 23;   // the stock table maps row 38; without Actions loaded the id is as set
    all[0].anim_id = 38;
    int ticks = 0;
    std::vector<goc::core::FallEnd> ended;
    while (ticks < 30 && ended.empty()) {
        ++ticks;
        goc::core::tick_falling(all, 1, &ended, &m);
        if (all[0].action == 13) all[0].anim_id = 55;   // the Actions-less test sets the death row
    }
    EXPECT_EQ(ticks, 6 + 4);
    EXPECT_EQ(ended.size(), 1u);
    EXPECT(ended.size() == 1 && !ended[0].arm12);
}

// ---- ---------------------------------------------------------------------------------

// Msg_Dead's producer gates: the dead man's own gang (never gang 15) and, for 0x5D2740's two sites,
// class 26..31 (0x712D30). 0x6F22D0 / 0x496FF0 / 0x6D9C20 test the gang only.
GOC_TEST(w51_465_class_gate_at_the_producer) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t h = free_hood(w);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    w.telegram_feed().raw().clear();
    const std::uint32_t h1 = static_cast<std::uint32_t>(h) + 1;
    all[h].raw_tag = 16;   // a human-gang entity of class 16 (no class 26..31)
    w.orders().send_msg_dead(all[h], h1, /*class_gate=*/true);
    EXPECT_EQ(dead_events(w, h), 0);
    w.orders().send_msg_dead(all[h], h1, /*class_gate=*/false);   // the hood family's gate
    EXPECT_EQ(dead_events(w, h), 1);
    all[h].raw_tag = 29;
    w.telegram_feed().raw().clear();
    w.orders().send_msg_dead(all[h], h1, true);
    EXPECT_EQ(dead_events(w, h), 1);   // class 29 is in 26..31
    all[h].gang = -1;                  // gang 15: nothing, whichever the gate
    w.telegram_feed().raw().clear();
    w.orders().send_msg_dead(all[h], h1, true);
    w.orders().send_msg_dead(all[h], h1, false);
    EXPECT_EQ(dead_events(w, h), 0);
}

// An AI gang's man pushes a raw event too (the gang is not 15): the retail post goes to the AI
// inbox, which no sim reader reads; the builder keeps only the human inbox's.
GOC_TEST(w51_465_ai_gang_dead_is_a_raw_event_only) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t ai = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && ai == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 29 && all[i].gang >= 0 &&
            all[i].gang < 4 && !w.gangs()[static_cast<std::size_t>(all[i].gang)].human)
            ai = i;
    EXPECT(ai != SIZE_MAX);
    if (ai == SIZE_MAX) return;
    w.telegram_feed().raw().clear();
    w.orders().send_msg_dead(all[ai], static_cast<std::uint32_t>(ai) + 1, false);
    EXPECT_EQ(dead_events(w, ai), 1);
}

// ---- ---------------------------------------------------------------------------------

// A burning hood keeps his gun (the ignition 0x5DC080 has no +0xC4 reference); the Die destroys it
// (0x6F84B0): the team lieutenant's dword first, the gang's word after.
GOC_TEST(w51_470_burning_hood_keeps_his_gun_until_the_die) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t v = free_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    w.orders().clear(v);
    const std::size_t g = static_cast<std::size_t>(all[v].gang);
    const int gs = goc::core::gun_armory_slot(9);
    w.debug_set_armory(g, gs, 5);
    all[v].weapon = 9;
    goc::core::BurnEnv be;
    goc::core::DefaultRng rng(0xC1u);
    EXPECT(goc::core::set_on_fire(all[v], be, rng));
    all[v].burn_timer = 97;
    all[v].burn_dx = 0;
    all[v].burn_dy = 0;
    for (int t = 0; t < 3; ++t) {
        w.debug_tick_orders();
        EXPECT_EQ(static_cast<int>(all[v].weapon), 9);   // kept through the run
        EXPECT_EQ(w.armory(g)[gs], 5);
    }
    const int t = run_until(w, 10, [&] { return all[v].falling; });
    EXPECT(t > 0);
    EXPECT_EQ(static_cast<int>(all[v].weapon), 0);   // at the Die
    EXPECT_EQ(w.armory(g)[gs], 4);
}

// A struck burning hood loses it at the strike (the strike is the Die); a man removed WITHOUT a
// Die (the prisoner kill, CourtCase_Delete, the F.B.I. crackdown) keeps his gun counted for good;
// the command's Die touches no stock (0x6D9C20 has no +0xC4 reference).
GOC_TEST(w51_470_command_and_removals_touch_no_stock) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::uint32_t boss1 = 0;
    for (std::size_t g = 0; g < 4 && !boss1; ++g) boss1 = w.designated_boss_index1(g);
    EXPECT(boss1 != 0);
    if (!boss1) return;
    const std::size_t b = boss1 - 1;
    const std::size_t g = static_cast<std::size_t>(all[b].gang);
    const int gs = goc::core::gun_armory_slot(9);
    w.debug_set_armory(g, gs, 5);
    all[b].alive = true;
    all[b].weapon = 9;
    goc::core::DefaultRng rng(0xD1u);
    EXPECT(w.orders().die(b, w.entities_mutable(), rng));
    EXPECT_EQ(static_cast<int>(all[b].weapon), 9);
    EXPECT_EQ(w.armory(g)[gs], 5);
    // A removal that is not a Die: alive cleared and nothing else; the tick sweeps nothing.
    const std::size_t v = free_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    const std::size_t vg = static_cast<std::size_t>(all[v].gang);
    w.debug_set_armory(vg, gs, 5);
    all[v].weapon = 9;
    all[v].alive = false;
    w.debug_tick_orders();
    EXPECT_EQ(static_cast<int>(all[v].weapon), 9);
    EXPECT_EQ(w.armory(vg)[gs], 5);
}

// The team's lieutenant dword drops for a hood's gun with no life test on the lieutenant (+0xC0 is
// read as it stands, 0x6F84B0).
GOC_TEST(w51_470_dead_team_still_takes_the_gun) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 28 && all[i].type_index == 31 &&
            all[i].gang >= 0 && all[i].gang < 4)
            lt = i;
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    const std::size_t v = free_hood(w, all[lt].gang);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    all[lt].alive = false;   // the lieutenant is dead already
    all[v].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    all[v].gang = all[lt].gang;
    const int ls = goc::core::lt_armory_slot(9);
    all[lt].lt_armory[static_cast<std::size_t>(ls)] = 2;
    all[v].weapon = 9;
    w.debug_die_weapon(static_cast<std::uint32_t>(v) + 1);
    EXPECT_EQ(all[lt].lt_armory[static_cast<std::size_t>(ls)], 1);
    EXPECT_EQ(static_cast<int>(all[v].weapon), 0);
}

// ---- ---------------------------------------------------------------------------------

// The Torch's throw arm: the push's vt+0x80 sets action 11 / frame 0, the frames step to the row's
// last (13 frames: 0..12) before the goal pops, and the order completes at the exec's NEXT update.
GOC_TEST(w51_469_torch_throw_plays_row_81_to_its_end) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    wire_app_combat_tables(w);
    w.reanchor_systems();
    auto& all = w.entities_mutable().all_mutable();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == 28 &&
            e.gang >= 0 && e.gang < 4 && !w.gangs()[static_cast<std::size_t>(e.gang)].human &&
            w.orders().queue(i))
            lt = i;
    }
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    EXPECT(goctest::link_test_man(w, lt));
    // A business master near him, with a door.
    const auto& grid = *w.grid();
    int dc = -1, dr = -1, best = 1 << 20;
    for (std::uint32_t row = 0; row < grid.fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid.fine_width(); ++col) {
            const Cell* c = grid.at(col, row);
            if (!c || !c->is_business()) continue;
            if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
            const int d = std::max(std::abs(static_cast<int>(col) - all[lt].fine_col),
                                   std::abs(static_cast<int>(row) - all[lt].fine_row));
            if (d < 4 || d > 12 || d >= best) continue;
            if (!w.civilians().has_door(static_cast<int>(col), static_cast<int>(row), w.movement()))
                continue;
            best = d;
            dc = static_cast<int>(col);
            dr = static_cast<int>(row);
        }
    EXPECT(dc >= 0);
    if (dc < 0) return;
    Order o;
    o.kind = OrderKind::TorchBusiness;
    o.flags = 0;   // the throw arm
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w.orders().assign(lt, o);
    std::set<int> frames_seen;
    int first11 = -1, last11 = -1, done_at = -1;
    for (int t = 0; t < 6000; ++t) {
        w.debug_run_ticks(1);
        const goc::core::OrderQueue* q = w.orders().queue(lt);
        const Order* cur = q ? q->current() : nullptr;
        const bool live = cur && cur->kind == OrderKind::TorchBusiness;
        if (all[lt].action == 11 && live) {
            frames_seen.insert(all[lt].frame);
            if (first11 < 0) first11 = t;
            last11 = t;
        }
        if (!live) {
            done_at = t;
            break;
        }
    }
    std::printf("  action 11 from tick %d to %d, frames seen %zu, order gone at %d\n", first11,
                last11, frames_seen.size(), done_at);
    EXPECT(first11 >= 0);
    EXPECT_EQ(frames_seen.size(), 13u);   // frames 0..12
    EXPECT(frames_seen.count(0) == 1 && frames_seen.count(12) == 1);
    EXPECT(done_at > last11);   // the order ends AFTER the row has played out
}
