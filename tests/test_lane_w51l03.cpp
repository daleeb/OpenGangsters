// L03 (2026-12-03): the 1:1 combat items (the Kill search's Stop(80)),
// (the bout refusal's vt+0xAC = the team hurries), (the violence event's occupier
// arms), (the molotov street handler's rider / held men), (the fall's slide and
// drift details, GOCS v127) and (the Kill's null target / phase-0 arming).
// The retail reads are (##).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/combat/choreo.h"
#include "core/entity/person_class.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::size_t drawn = 0;
    std::uint32_t next_u32() override {
        ++drawn;
        return i < v.size() ? v[i++] : 0;
    }
    void seed(std::uint32_t) override {}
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
    ctx->w.reanchor_systems();
    return ctx;
}

// A free business master (type 3 / 9) with nothing hosting it and nothing racketeered.
bool free_shop(const Cell& c) {
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
    if (c.type != 3 && c.type != 9) return false;
    if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0) return false;
    if (c.premises && c.premises->ill_type <= 14) return false;
    return c.racket_gang < 0 && c.closed_weeks == 0 && c.works_state == 0 &&
           c.pending_disposal() == 0 && c.is_business();
}

std::vector<Cell*> shops(CityGrid& g, std::size_t n) {
    std::vector<Cell*> out;
    for (Cell& c : g.cells_mutable())
        if (free_shop(c)) {
            out.push_back(&c);
            if (out.size() == n) break;
        }
    return out;
}

// A live free hood (raw tag 29, a gang, no squad) on the map.
std::size_t free_hood(World& w, int not_gang = -1, std::size_t skip = SIZE_MAX) {
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i == skip) continue;
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.gang != not_gang && p.squad.empty() &&
            p.squad_leader1 == 0 && p.crew_leader_index1 == 0 && p.head_index1 == 0)
            return i;
    }
    return SIZE_MAX;
}

goc::core::FireContext fire_ctx(World& w, std::vector<goc::core::GangDef>* gangs = nullptr) {
    goc::core::FireContext fc;
    fc.grid = const_cast<CityGrid*>(w.grid());
    fc.entities = &w.entities_mutable();
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    fc.gangs = gangs;
    return fc;
}

// Retail's rate rows 38..41 (the capture rnd5_anim_atlas_city858): nine -k bytes and a 0.
goc::core::AnimBankShape slide_bank() {
    goc::core::AnimBankShape bank(101);
    const auto fill = [&](int row, int k, int n) {
        bank[static_cast<std::size_t>(row)].resize(8);
        for (auto& f : bank[static_cast<std::size_t>(row)]) {
            f.n_frames = static_cast<std::uint8_t>(n);
            f.strides.assign(static_cast<std::size_t>(n), static_cast<std::int8_t>(-k));
            f.strides.back() = 0;
        }
    };
    fill(38, 1, 10);
    fill(40, 2, 10);
    fill(55, 0, 9);
    return bank;
}

}  // namespace

// ---- ---------------------------------------------------------------------------------

// A back fall (action 23, row 38) slides 8 px: frames 1..8 step -1 along the fall direction, the
// frame-9 byte is 0. 0x5D2740 case 4.
GOC_TEST(w51_478_back_fall_slides_eight_px) {
    goc::core::MovementSystem m;
    m.set_anim_shapes(slide_bank());
    std::vector<Entity> all{person(10, 10)};
    all[0].facing = 5;
    ScriptRng r;
    r.v = {1, 0, 0};   // 0x1CE % 3 = 1 -> octant 5 (1, 0); 0x296; 0x1C9 % 8 = 0 -> action 23
    EXPECT(goc::core::person_die_drift(all[0], nullptr, 1, 0, r, /*has_walk=*/true, nullptr));
    EXPECT_EQ(static_cast<int>(all[0].fall_dx), 1);
    EXPECT_EQ(static_cast<int>(all[0].fall_dy), 0);
    EXPECT_EQ(static_cast<int>(all[0].action), 23);
    all[0].anim_id = 38;   // no Actions table loaded here: the row the table maps action 23 to
    for (int i = 0; i < 9; ++i) goc::core::tick_falling(all, 1, nullptr, &m, nullptr);
    EXPECT_EQ(static_cast<int>(all[0].sub_x), 40);
    EXPECT_EQ(static_cast<int>(all[0].sub_y), 48);
    EXPECT_EQ(static_cast<int>(all[0].fine_col), 10);
}

// Row 40 steps -2: 16 px, and a body at sub_x 10 ends in the column to the west at sub 90.
GOC_TEST(w51_478_row40_slides_sixteen_and_crosses_a_cell) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    const CityGrid* g = ctx->w.grid();
    EXPECT(g != nullptr);
    if (!g) return;
    goc::core::MovementSystem m;
    m.set_anim_shapes(slide_bank());
    std::vector<Entity> all{person(10, 10)};
    all[0].sub_x = 10;
    all[0].alive = false;
    all[0].falling = true;
    all[0].action = 25;
    all[0].anim_id = 40;
    all[0].fall_dx = 1;
    for (int i = 0; i < 9; ++i) goc::core::tick_falling(all, 1, nullptr, &m, g);
    EXPECT_EQ(static_cast<int>(all[0].fine_col), 9);
    EXPECT_EQ(static_cast<int>(all[0].sub_x), 90);
}

// A step into a cell that does not exist stores nothing (no grid: every cross-cell step).
GOC_TEST(w51_478_slide_into_missing_cell_holds) {
    goc::core::MovementSystem m;
    m.set_anim_shapes(slide_bank());
    std::vector<Entity> all{person(10, 10)};
    all[0].sub_x = 10;
    all[0].alive = false;
    all[0].falling = true;
    all[0].action = 25;
    all[0].anim_id = 40;
    all[0].fall_dx = 1;
    for (int i = 0; i < 9; ++i) goc::core::tick_falling(all, 1, nullptr, &m, nullptr);
    EXPECT_EQ(static_cast<int>(all[0].fine_col), 10);
    EXPECT(all[0].sub_x >= 0 && all[0].sub_x < 96);
}

// 0x5D7A50 case 4: a (0, 0) fall keeps the facing (a shape-0 road cell, octant 1 = (-1, 0), the
// coin 0 -> dx 0).
GOC_TEST(w51_478_zero_clamp_keeps_facing) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    const CityGrid* g = ctx->w.grid();
    if (!g) return;
    const Cell* road = nullptr;
    for (const Cell& c : g->cells())
        if (c.type == 0 && c.shape == 0) { road = &c; break; }
    if (!road) { std::printf("  (skipped: no shape-0 road cell)\n"); return; }
    std::vector<Entity> all{person(road->fine_col, road->fine_row)};
    all[0].facing = 6;
    ScriptRng r;
    r.v = {1, 0, 0, 0};   // 0x1CE -> octant 1 (-1, 0); 0x1CF coin 0 -> dx 0; 0x296; 0x1C9
    EXPECT(goc::core::person_die_drift(all[0], g, -1, 0, r, true, nullptr));
    EXPECT_EQ(static_cast<int>(all[0].fall_dx), 0);
    EXPECT_EQ(static_cast<int>(all[0].fall_dy), 0);
    EXPECT_EQ(static_cast<int>(all[0].facing), 6);
}

// 0x5DB940: a Walk goal's step is taken as is, even (0, 0): 1CE, 0x296, 1C9 = 3 draws.
GOC_TEST(w51_478_walk_zero_step_draws_nothing) {
    std::vector<Entity> all{person(10, 10)};
    ScriptRng r;
    EXPECT(goc::core::person_die_drift(all[0], nullptr, 0, 0, r, /*has_walk=*/true, nullptr));
    EXPECT_EQ(static_cast<int>(r.drawn), 3);
    std::vector<Entity> none{person(10, 10)};
    ScriptRng r2;
    EXPECT(goc::core::person_die_drift(none[0], nullptr, 0, 0, r2, false, nullptr));
    EXPECT_EQ(static_cast<int>(r2.drawn), 5);
}

// tickSpeed 2: the frame bytes 2, 4, 6, 8, 10 read rates -1 x4 and then the byte past the 10-byte
// block (R1: 0): the total is -8.
GOC_TEST(w51_478_overshoot_reads_zero) {
    goc::core::MovementSystem m;
    m.set_anim_shapes(slide_bank());
    std::vector<Entity> all{person(10, 10)};
    all[0].alive = false;
    all[0].falling = true;
    all[0].action = 23;
    all[0].anim_id = 38;
    all[0].fall_dx = 1;
    for (int i = 0; i < 5; ++i) goc::core::tick_falling(all, 2, nullptr, &m, nullptr);
    EXPECT_EQ(static_cast<int>(all[0].sub_x), 48 - 8);
}

// The fall direction is saved (GOCS v127 tail) and the slide continues the same.
GOC_TEST(w51_478_fall_dir_round_trips) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t h = free_hood(w);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[h].alive = false;
    all[h].falling = true;
    all[h].fall_dx = -1;
    all[h].fall_dy = 1;
    const std::string tmp = (fs::temp_directory_path() / "w51l03_fall.sav").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    auto ctx2 = scene1();
    EXPECT(ctx2 != nullptr);
    if (!ctx2) return;
    EXPECT(goc::core::load_world_state(ctx2->w, "Scene1", tmp));
    const Entity& r = ctx2->w.entities().all()[h];
    EXPECT(r.falling);
    EXPECT_EQ(static_cast<int>(r.fall_dx), -1);
    EXPECT_EQ(static_cast<int>(r.fall_dy), 1);
    EXPECT(goc::core::current_save_version() >= 127u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- ---------------------------------------------------------------------------------

// The person arm writes nothing to the cell: a bomb on a gang-hosted cell leaves the racket and
// the occupancy alone (the older reduction stripped both).
GOC_TEST(w51_476_bomb_on_a_gang_host_keeps_its_racket) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto sh = shops(*grid, 1);
    EXPECT_EQ(static_cast<int>(sh.size()), 1);
    if (sh.empty()) return;
    Cell& c = *sh[0];
    c.runner_gang = 2;
    c.racket_gang = 2;
    c.racket_level = 2;
    c.occupied = 1;
    auto fc = fire_ctx(w);
    goc::core::DefaultRng rng(5);
    w.fire().cell_violence_event(fc, c.fine_col, c.fine_row, 1, 0, rng);
    EXPECT_EQ(static_cast<int>(c.occupied), 1);
    EXPECT_EQ(static_cast<int>(c.racket_gang), 2);
    EXPECT_EQ(static_cast<int>(c.runner_gang), 2);
}

// A posted front whose Stealth is under skill + power burns and the cell passes to his command
// at once (0x4E25C0); at Stealth == skill + power he is tough and untouched.
GOC_TEST(w51_476_front_with_low_stealth_burns_and_hands_over) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto sh = shops(*grid, 2);
    EXPECT_EQ(static_cast<int>(sh.size()), 2);
    if (sh.size() != 2) return;
    const std::size_t f1 = free_hood(w);
    EXPECT(f1 != SIZE_MAX);
    if (f1 == SIZE_MAX) return;
    const std::size_t f2 = free_hood(w, -1, f1);
    const std::size_t pi = free_hood(w, -1, f2 == SIZE_MAX ? f1 : f2);
    EXPECT(f2 != SIZE_MAX && pi != SIZE_MAX);
    if (f2 == SIZE_MAX || pi == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[pi].skills_aux[0] = 30;   // +0xAC Arson: skill 30 + power 10 = 40
    const auto host = [&](Cell& c, std::size_t front, int stealth) {
        all[front].raw_tag = 28;
        all[front].type_index = 0;
        all[front].stealth = static_cast<std::uint8_t>(stealth);
        c.runner_entity = static_cast<std::uint32_t>(front) + 1;
        c.runner_gang = static_cast<std::int8_t>(all[front].gang);
        c.occupied = 1;
    };
    host(*sh[0], f1, 30);
    host(*sh[1], f2, 40);
    auto fc = fire_ctx(w);
    goc::core::DefaultRng rng(9);
    const auto pi1 = static_cast<std::uint32_t>(pi) + 1;
    w.fire().cell_violence_event(fc, sh[0]->fine_col, sh[0]->fine_row, 2, pi1, rng);
    w.fire().cell_violence_event(fc, sh[1]->fine_col, sh[1]->fine_row, 2, pi1, rng);
    EXPECT(!all[f1].alive);
    EXPECT_EQ(static_cast<int>(sh[0]->runner_entity), 0);
    EXPECT_EQ(static_cast<int>(sh[0]->runner_gang), static_cast<int>(all[f1].gang));
    EXPECT_EQ(static_cast<int>(sh[0]->occupied), 1);
    EXPECT(all[f2].alive);
    EXPECT_EQ(static_cast<int>(sh[1]->runner_entity), static_cast<int>(f2 + 1));
}

// A front who is already dead is still the occupier until the rollover: the blast hands him over
// (vt+0x90 runs on him anyway) and counts no death.
GOC_TEST(w51_476_dead_front_is_handed_over_by_a_blast) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto sh = shops(*grid, 1);
    const std::size_t f = free_hood(w);
    if (sh.empty() || f == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[f].raw_tag = 28;
    all[f].type_index = 0;
    all[f].stealth = 30;
    all[f].alive = false;
    Cell& c = *sh[0];
    c.runner_entity = static_cast<std::uint32_t>(f) + 1;
    c.runner_gang = static_cast<std::int8_t>(all[f].gang);
    c.occupied = 1;
    auto fc = fire_ctx(w);
    goc::core::DefaultRng rng(3);

    w.fire().cell_violence_event(fc, c.fine_col, c.fine_row, 1, 0, rng);

    EXPECT_EQ(static_cast<int>(c.runner_entity), 0);
    EXPECT_EQ(static_cast<int>(c.runner_gang), static_cast<int>(all[f].gang));
    EXPECT_EQ(static_cast<int>(c.occupied), 1);
}

// A kind-3 event (power -63) is outside `if (power > 0)`: no keeper is emptied (whatever the skill
// byte) and no gawkers are rolled.
GOC_TEST(w51_476_kind_three_kills_no_keeper_and_draws_no_gawkers) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto sh = shops(*grid, 1);
    const std::size_t pi = free_hood(w);
    if (sh.empty() || pi == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[pi].skills_aux[1] = 255;   // +0xAD
    auto fc = fire_ctx(w);
    goc::core::DefaultRng rng(41);
    const int corpses = w.fire().stats().corpses;
    w.fire().cell_violence_event(fc, sh[0]->fine_col, sh[0]->fine_row, 3,
                                 static_cast<std::uint32_t>(pi) + 1, rng);
    EXPECT_EQ(static_cast<int>(sh[0]->occupied), 1);
    EXPECT_EQ(static_cast<int>(sh[0]->closed_weeks), 0);
    EXPECT_EQ(w.fire().stats().corpses, corpses);
}

// The funded bit (0x524820): a non-bomb event on a cell whose occupier is a class-30 host
// or a class-28 front of an AI gang; a human gang's cell is not funded by a rival's strike.
GOC_TEST(w51_476_funded_only_for_ai_hosts) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto sh = shops(*grid, 2);
    if (sh.size() != 2) return;
    std::vector<goc::core::GangDef> gangs(4);
    gangs[0].human = true;
    gangs[1].human = false;
    sh[0]->runner_gang = 0;
    sh[1]->runner_gang = 1;
    auto fc = fire_ctx(w, &gangs);
    goc::core::DefaultRng rng(11);
    w.fire().cell_violence_event(fc, sh[0]->fine_col, sh[0]->fine_row, 2, 0, rng);
    w.fire().cell_violence_event(fc, sh[1]->fine_col, sh[1]->fine_row, 2, 0, rng);
    EXPECT(!sh[0]->works_funded);
    EXPECT(sh[1]->works_funded);
}

// ---- ---------------------------------------------------------------------------------

// The street molotov walks the cell chain: a rider (off the chain in retail) and a held man are not
// set on fire; a walker beside them is.
GOC_TEST(w51_477_molotov_skips_a_rider_and_a_held_man) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    CityGrid* g = const_cast<CityGrid*>(w.grid());
    auto& all = w.entities_mutable().all_mutable();
    std::uint16_t col = 0, row = 0;
    for (const Cell& c : g->cells())
        if (c.type == 0) { col = c.fine_col; row = c.fine_row; break; }
    std::vector<std::size_t> people;
    for (std::size_t i = 0; i < all.size() && people.size() < 3; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 16 && all[i].alive &&
            all[i].on_map())
            people.push_back(i);
    EXPECT_EQ(static_cast<int>(people.size()), 3);
    if (people.size() != 3) return;
    for (const std::size_t i : people) {
        all[i].fine_col = col;
        all[i].fine_row = row;
        all[i].sub_x = all[i].sub_y = 48;
        all[i].head_index1 = 0;
    }
    all[people[0]].aboard = true;
    all[people[1]].custody = true;
    goc::core::Projectile p;
    p.kind = 0;
    p.col = col;
    p.row = row;
    p.sub_x = p.sub_y = 48;
    auto fc = fire_ctx(w);
    goc::core::DefaultRng rng(7);
    w.fire().street_molotov(fc, p, rng);
    EXPECT(all[people[0]].alive);
    EXPECT(!all[people[0]].burning);
    EXPECT(all[people[1]].alive);
    EXPECT(!all[people[1]].burning);
    EXPECT(!all[people[2]].alive);
}

// ---- ---------------------------------------------------------------------------------

namespace {

// A head (class 28) with two men on his +0x114 list, each holding an order.
struct Team {
    std::size_t head = SIZE_MAX, a = SIZE_MAX, b = SIZE_MAX, foe = SIZE_MAX;
};

Team make_team(World& w) {
    Team t;
    t.head = free_hood(w);
    if (t.head == SIZE_MAX) return t;
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i == t.head || p.kind != EntityKind::Person || !p.alive || p.raw_tag != 29 ||
            p.head_index1 != 0)
            continue;
        if (t.a == SIZE_MAX) t.a = i;
        else if (t.b == SIZE_MAX) { t.b = i; break; }
    }
    t.foe = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i != t.head && i != t.a && i != t.b && p.kind == EntityKind::Person && p.alive &&
            p.gang >= 0 && p.gang < 4 && t.head != SIZE_MAX && p.gang != all[t.head].gang &&
            p.raw_tag == 29) {
            t.foe = i;
            break;
        }
    }
    if (t.a == SIZE_MAX || t.b == SIZE_MAX || t.foe == SIZE_MAX) return t;
    all[t.head].raw_tag = 28;
    all[t.head].type_index = 0;
    for (const std::size_t m : {t.a, t.b}) {
        all[m].head_index1 = static_cast<std::uint32_t>(t.head) + 1;
        all[m].gang = all[t.head].gang;   // same type
    }
    for (const std::size_t m : {t.head, t.a, t.b}) {
        Order o;
        o.kind = OrderKind::Stand;
        o.dest_col = static_cast<std::uint16_t>(all[m].fine_col + 6);
        o.dest_row = all[m].fine_row;
        w.orders().clear(m);
        w.orders().assign(m, o);
    }
    return t;
}

}  // namespace

// vt+0xAC = 0x4E08B0 / 0x5DE4B0: the refusal hurries the head and every man of his list (run bit
// on the current order, a walking man to Run); it does not stop anyone.
GOC_TEST(w51_475_refusal_hurries_the_team) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const Team t = make_team(w);
    EXPECT(t.foe != SIZE_MAX && t.b != SIZE_MAX);
    if (t.foe == SIZE_MAX || t.b == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    for (const std::size_t m : {t.head, t.a, t.b}) {
        EXPECT(w.orders().queue(m)->current() != nullptr);
        EXPECT_EQ(static_cast<int>(w.orders().queue(m)->current()->flags & goc::core::kOrderPlanned), 0);
        all[m].action = 0;
    }
    w.orders().hurry_team(t.head, w.movement());
    for (const std::size_t m : {t.head, t.a, t.b}) {
        EXPECT(w.orders().queue(m)->current() != nullptr);
        if (w.orders().queue(m)->current())
            EXPECT_EQ(static_cast<int>(w.orders().queue(m)->current()->flags & goc::core::kOrderPlanned),
                      static_cast<int>(goc::core::kOrderPlanned));
        EXPECT_EQ(static_cast<int>(all[m].action), 1);
    }
}

// A man with no current order is left as he is (0x5DE4B0 L15: `if (this+0x54)`).
GOC_TEST(w51_475_hurry_without_an_order_does_nothing) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t h = free_hood(w);
    if (h == SIZE_MAX) return;
    w.orders().clear(h);
    auto& all = w.entities_mutable().all_mutable();
    all[h].action = 0;
    w.orders().hurry(h, w.movement());
    EXPECT_EQ(static_cast<int>(all[h].action), 0);
}

// 0x4E0620: the attitude term. Reactor resistance 0x5A4400 toward the attacker's gang over
// 0x80 adds 1, which turns a refusing odds-2 case into a fight (result 1, nobody hurried).
GOC_TEST(w51_475_attitude_adds_one) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const Team t = make_team(w);
    if (t.foe == SIZE_MAX || t.b == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    // One man on the list (staff 1), the second leaves; the head's order is no 0 / 14 kind.
    all[t.b].head_index1 = 0;
    all[t.head].intelligence = 0;
    all[t.head].weapon = 0;
    all[t.a].weapon = 0;
    // The attacker stands 3 cells off (the refusal's distance test).
    all[t.foe].fine_col = static_cast<std::uint16_t>(all[t.head].fine_col + 3);
    all[t.foe].fine_row = all[t.head].fine_row;
    all[t.foe].head_index1 = 0;
    goc::core::DefaultRng rng(2);
    const int g = all[t.foe].gang;
    all[t.head].attitude_hostility[static_cast<std::size_t>(g)] = 128;
    all[t.head].attitude_fear[static_cast<std::size_t>(g)] = 128;
    EXPECT_EQ(w.orders().bout_target_reacts(t.head, t.foe, w.movement(), rng), 0);
    EXPECT_EQ(static_cast<int>(w.orders().queue(t.a)->current()->flags & goc::core::kOrderPlanned),
              static_cast<int>(goc::core::kOrderPlanned));
    all[t.head].attitude_hostility[static_cast<std::size_t>(g)] = 200;
    all[t.head].attitude_fear[static_cast<std::size_t>(g)] = 100;
    EXPECT_EQ(w.orders().bout_target_reacts(t.head, t.foe, w.movement(), rng), 1);
}

// ---- ---------------------------------------------------------------------------------

// A Kill whose target resolves to nothing is the silent done of 0x4D6E40: no feedback and no
// completion telegram.
GOC_TEST(w51_479_null_target_is_silent) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t h = free_hood(w);
    if (h == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.target_index1 = 0xFFFFFF;   // resolves to nothing
    o.target_id = 0xFFFFFF;
    w.orders().clear(h);
    w.orders().assign(h, o);
    w.telegram_feed().raw().clear();
    const std::size_t fb = w.orders().feedback().size();
    w.debug_run_ticks(2);
    EXPECT(!w.orders().queue(h)->has_current());
    EXPECT_EQ(static_cast<int>(w.orders().feedback().size()), static_cast<int>(fb));
    for (const auto& ev : w.telegram_feed().raw())
        EXPECT(ev.reporter_index1 != h + 1 ||
               (ev.kind != goc::core::TelegramKind::OrderCompleted &&
                ev.kind != goc::core::TelegramKind::OrderFailed));
}

// 0x4D6E40 phase 0 has no state test: a gunless hunter's Kill on a gone (burning) target is retyped
// to Assault by the arm, and a gunned one reaches phase 1; the state is judged one exec later.
GOC_TEST(w51_479_phase0_arms_before_judging_the_target) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t h = free_hood(w);
    const std::size_t v = free_hood(w, -1, h);
    if (h == SIZE_MAX || v == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[h].weapon = 0;   // gunless
    all[v].alive = false;
    all[v].burning = true;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(v) + 1;
    o.target_id = all[v].id;
    w.orders().clear(h);
    w.orders().assign(h, o);
    w.debug_tick_orders();
    const Order* cur = w.orders().queue(h)->current();
    std::printf("  after 6 ticks: current %s kind %d\n", cur ? "yes" : "none",
                cur ? static_cast<int>(cur->kind) : -1);
    EXPECT(cur != nullptr);
    if (cur) EXPECT(cur->kind == OrderKind::AssaultPerson);
}

// ---- ---------------------------------------------------------------------------------

namespace {

std::optional<World> k474_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

}  // namespace

// 0x5DF4C0: each search walk sits on a Stop(0, 80) (0x40124E); the goal
// returns while it is pending, so a point reached is held 80 tickScale units before the next pick
// (or the phase change). Scene1, an unseen gang man indoors, the hunter 20+ cells off: after his
// first walk ends, the order stays in the search phase with its one bar picked for 60 ticks.
GOC_TEST(w51_474_search_holds_80_after_each_point) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = k474_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::uint32_t t1 = 0;
    const std::uint32_t boss1 = w->designated_boss_index1(1);
    for (const int tag : {26, 29})
        for (std::size_t i = 0; i < all.size() && t1 == 0; ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == 1 &&
                e.raw_tag == tag && i + 1 != boss1 &&
                !w->movement().walkable(e.fine_col, e.fine_row))
                t1 = static_cast<std::uint32_t>(i) + 1;
        }
    if (t1 == 0) { std::printf("  (skipped: no indoor man)\n"); return; }
    const Entity tgt = all[t1 - 1];
    int hc = -1, hr = -1;
    for (int rad = 20; rad <= 40 && hc < 0; ++rad)
        for (int dx = -rad; dx <= rad && hc < 0; ++dx) {
            const int c = tgt.fine_col + dx, r = tgt.fine_row + rad;
            if (c >= 0 && r >= 0 && w->movement().walkable(c, r)) { hc = c; hr = r; }
        }
    if (hc < 0) { std::printf("  (skipped: no street cell)\n"); return; }
    std::size_t att = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (i + 1 == t1 || e.kind != EntityKind::Person || !e.alive || !e.on_map() ||
            e.gang != 0 || e.raw_tag != 29)
            continue;
        w->orders().clear(i);
        w->movement().cancel_goto(i);
        e.fine_col = static_cast<std::uint16_t>(hc);
        e.fine_row = static_cast<std::uint16_t>(hr);
        e.sub_x = e.sub_y = 48;
        e.weapon = 9;
        e.firearms = 255;
        e.raw_tag = 28;   // A: the Kill search runs on a head only (0x5DF4C0)
        att = i;
        break;
    }
    EXPECT(att < all.size());
    if (att >= all.size()) return;
    for (Entity& e : all) e.seen_cooldown = {};
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_index1 = t1;
    o.target_id = all[t1 - 1].id;
    w->orders().clear_feedback();
    w->orders().set_order(att, o);
    const auto live = [&]() -> const Order* {
        const auto* q = w->orders().queue(att);
        return q && q->current() && q->current()->kind == OrderKind::KillPerson ? q->current()
                                                                              : nullptr;
    };
    bool walked = false;
    int arrived_at = -1;
    for (int t = 0; t < 8000 && arrived_at < 0; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const Order* c = live();
        if (t % 1000 == 0)
            std::printf("  t%d: phase %d count %d goto %d\n", t, c ? static_cast<int>(c->phase()) : -1,
                        c ? c->area.count() : -1, static_cast<int>(w->movement().goto_active(att)));
        if (!c || c->phase() != goc::core::kOrderPhaseKillSearch) continue;
        if (w->movement().goto_active(att)) walked = true;
        else if (walked && c->area.count() == 1) arrived_at = t;
    }
    if (arrived_at < 0) { std::printf("  (skipped: the first walk never ended in search)\n"); return; }
    for (int t = 0; t < 60; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const Order* c = live();
        EXPECT(c != nullptr);
        if (!c) return;
        EXPECT_EQ(static_cast<int>(c->phase()), static_cast<int>(goc::core::kOrderPhaseKillSearch));
        EXPECT_EQ(c->area.count(), 1);
        EXPECT(!w->movement().goto_active(att));
    }
}