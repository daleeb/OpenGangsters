// Lane fightgroup (1.4 row): the 0x68 record (0x5212C0) shared by the body
// markers, the street orders' class-16 target arm (Bribe 0x4D0060 / Intimidate 0x4D1200) and
// the meetings' person slot +0x68. -FIGHTGROUP.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"
#include "core/rng/rng.h"
#include "core/sim/meetings.h"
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

struct CountRng : goc::core::IRng {
    goc::core::Msvc1998Rng inner;
    std::uint64_t draws = 0;
    explicit CountRng(std::uint32_t seed) : inner(seed) {}
    std::uint32_t next_u32() override {
        ++draws;
        return inner.next_u32();
    }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

// Blocks of 5 x 5 cells: the ring of each block is street, its 3 x 3 middle is shape 60 (no
// lane), as the civilians lane's town.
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

// Three class-16 civilians on street cells of block (2, 3); index 2 is dead.
struct Fix {
    CityGrid g = town(8, 8);
    MovementSystem mv;
    EntityStore es;
    CivilianDirector cd;
    Fix() {
        for (int k = 0; k < 3; ++k) {
            Entity e;
            e.kind = EntityKind::Person;
            e.raw_tag = 16;
            e.fine_col = 10;
            e.fine_row = static_cast<std::uint16_t>(16 + k);
            e.sub_x = 40;
            e.sub_y = 48;
            e.look_tick = 65;
            es.add(e);
        }
        es.all_mutable()[2].alive = false;
        es.all_mutable()[2].action = 13;
        mv.set_grid(&g);
        mv.bind(es);
        cd.bind(es, g, mv);
    }
    Entity& at(std::size_t i) { return es.all_mutable()[i]; }
};

}  // namespace

// 0x5212C0 + 0x5214F0: every record takes the next dword_79D000 serial at its 0x5214F0 (the body
// marker's and the order record's alike, one counter), the order record keeps the ctor's mode 0,
// and 0x608B00 moves its Pos onto a street cell (a cell off the lanes is left).
GOC_TEST(fightgroup_record_new_mode_and_shared_serial_5212C0_5214F0) {
    Fix f;
    goc::core::DefaultRng rng(5);
    f.mv.body_fall_end(f.es.all_mutable(), 2, true, rng);   // the body marker: serial 0
    const std::uint32_t r = f.mv.record_new(MovementSystem::kRecordOrder, 12, 17, 48, 48, rng);
    EXPECT_EQ(r, 2u);
    EXPECT_EQ(f.mv.records().size(), 2u);
    if (f.mv.records().size() != 2) return;
    const auto& b = f.mv.records()[0];
    const auto& o = f.mv.records()[1];
    EXPECT_EQ(static_cast<int>(b.mode), 3);
    EXPECT_EQ(static_cast<int>(o.mode), 0);
    EXPECT_EQ(b.serial, 0u);
    EXPECT_EQ(o.serial, 1u);
    EXPECT(o.people.empty());
    EXPECT(!o.done);
    EXPECT_EQ(o.ring.side, 0);   // 0x60BE10: no seed on an order record
    const Cell* c = f.g.at(static_cast<std::uint32_t>(o.ring.col), static_cast<std::uint32_t>(o.ring.row));
    EXPECT(c != nullptr && c->type == 0 && c->shape != 60);
}

// 0x521E10 on a mode-0 record: a person of state code 2 (dead, in custody) leaves (vt+4 =
// 0x5219D0) and nothing is drawn; once its list is empty the next due update sets done (+0x1C).
// A mode-3 body marker keeps its dead.
GOC_TEST(fightgroup_order_record_drops_its_dead_then_reads_done_521E10) {
    Fix f;
    goc::core::DefaultRng rng(5);
    const std::uint32_t r = f.mv.record_new(MovementSystem::kRecordOrder, 10, 16, 40, 48, rng);
    auto& m = const_cast<MovementSystem::Record68&>(f.mv.records()[r - 1]);
    m.serial = 0;
    m.people = {1u, 3u};   // the live man and the dead one
    CountRng cr(1);
    for (int i = 0; i < 32; ++i) f.mv.tick_records(f.es.all(), cr, (i & 1) != 0);
    EXPECT_EQ(cr.draws, 0u);
    EXPECT_EQ(m.people.size(), 1u);
    EXPECT(m.people.size() == 1 && m.people[0] == 1u);
    EXPECT(!m.done);
    f.at(0).custody = true;   // code 2: the arrest's too
    for (int i = 0; i < 32; ++i) f.mv.tick_records(f.es.all(), cr, (i & 1) != 0);
    EXPECT(m.people.empty());
    EXPECT(!m.done);   // the empty test runs at the head of the next due update
    for (int i = 0; i < 32; ++i) f.mv.tick_records(f.es.all(), cr, (i & 1) != 0);
    EXPECT(m.done);
    EXPECT(f.mv.record_done(r));
    EXPECT(f.mv.record_done(0));
}

// 0x5DD870 on a class-16 target: his old +0x68 loses him (vt+4) and reads done (0x521E00), the
// new record lists him and is his +0x68; the draws are the spot off the ring (0x60BAB0's two
// jitters at the first street spot) and vt+0x80's rand(0x296). The director then clears his
// goals (code 0) and runs him to the spot with the Stop of 12000 under the walk.
GOC_TEST(fightgroup_target_joins_the_order_record_5DD870) {
    Fix f;
    goc::core::DefaultRng rng(9);
    const std::uint32_t old = f.mv.record_new(MovementSystem::kRecordOrder, 10, 16, 40, 48, rng);
    const std::uint32_t r = f.mv.record_new(MovementSystem::kRecordOrder, 10, 18, 40, 48, rng);
    auto& om = const_cast<MovementSystem::Record68&>(f.mv.records()[old - 1]);
    om.people = {2u};
    f.at(1).marker1 = old;
    CountRng cr(3);
    f.mv.record_join_5DD870(f.es.all_mutable(), 1, r, 1u, cr);
    EXPECT_EQ(cr.draws, 3u);
    EXPECT(om.people.empty());
    EXPECT(om.done);
    EXPECT_EQ(f.at(1).marker1, r);
    const auto& m = f.mv.records()[r - 1];
    EXPECT(m.people.size() == 1 && m.people[0] == 2u);
    EXPECT(!m.done);
    f.cd.tail_acts(f.es, f.mv, rng);
    EXPECT(f.cd.probe(1).walking);
    EXPECT_EQ(static_cast<int>(f.cd.probe(1).code), 0);
    EXPECT_EQ(f.cd.probe(1).onlook, 12000);
    EXPECT(f.mv.running(1));
}

// ---- Stage 2: the class-16 target arm of Bribe 0x4D0060 / Intimidate 0x4D1200 -------------

namespace {

std::optional<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A gang 0 hood on the street and a walking civilian 3..8 cells from him (after 300 ticks).
// Re-stage (gapmisc round 12): a class-28 man off his gang's spot with no order
// takes 0x4C3DD0's idle arm (an order home) and is walking away before the captor is round him. A
// posted manager (+0x150 bit 0: a free business cell names him, 0x4C3DD0) stands, so the
// stagings that made a hood a class-28 victim post him, as a kidnapped shop manager is.
void fg_post(World& w, std::size_t man) {
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (goc::core::Cell& c : grid.cells_mutable())
        if (c.is_business() && c.runner_entity == 0 && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF) {
            c.runner_entity = static_cast<std::uint32_t>(man) + 1;
            auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
            all[man].post_cleared = false;
            return;
        }
}

bool pick(World& w, std::size_t& man, std::size_t& civ) {
    const auto& all = w.entities().all();
    man = civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].squad.empty())
            man = i;
    if (man == SIZE_MAX) return false;
    for (std::size_t k = 0; k < w.civilians().civilian_count() && civ == SIZE_MAX; ++k) {
        const auto p = w.civilians().probe(k);
        if (!p.walking || p.entity >= all.size() || !all[p.entity].alive) continue;
        const Entity& c = all[p.entity];
        if (c.marker1 != 0 || !c.on_map()) continue;
        civ = p.entity;
    }
    if (civ == SIZE_MAX) return false;
    // Put the man near the civilian, on a walkable cell.
    auto& am = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (int r = 3; r <= 8; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                const int c = am[civ].fine_col + dx, rr = am[civ].fine_row + dy;
                if (w.movement().walkable(c, rr)) {
                    am[man].fine_col = static_cast<std::uint16_t>(c);
                    am[man].fine_row = static_cast<std::uint16_t>(rr);
                    return true;
                }
            }
    return false;
}

goc::core::Order person_order(goc::core::OrderKind k, const World& w, std::size_t civ) {
    goc::core::Order o;
    o.kind = k;
    o.target_index1 = static_cast<std::uint32_t>(civ) + 1;
    o.target_id = w.entities().all()[civ].id;
    o.money = 10;
    return o;
}

}  // namespace

// 0x4D0060 case 0x10: phase 0 makes a mode-0 record as the man's +0x68 at the target's Pos and
// the target joins it (0x5DD870: only he is on its list, his +0x68 is it, he runs to a spot and
// stands a type-12 Stop); the man walks to the record's Pos. Phase 1 rolls 0x4DD6A0 only once
// the target's top goal is that Stop: the taking marks him bribed (+0x24 |= 0x10000 << g).
GOC_TEST(fightgroup_bribe_civilian_record_join_and_roll_on_the_stop_4D0060) {
    auto ow = scene1();
    if (!ow) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    EXPECT(pick(w, man, civ));
    if (man == SIZE_MAX || civ == SIZE_MAX) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const int g = all[man].gang;
    all[man].intelligence = 250;
    all[man].intimidation = 250;
    all[civ].attitude_hostility[static_cast<std::size_t>(g)] = 0;
    all[civ].attitude_fear[static_cast<std::size_t>(g)] = 255;
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    const std::size_t n0 = w.movement().records().size();
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::BribePerson, w, civ));
    bool made = false, stood = false;
    int t = 0;
    for (; t < 4000 && w.orders().queue(man)->has_current(); ++t) {
        w.debug_run_ticks(1);
        if (!made && w.movement().records().size() > n0) {
            made = true;
            const std::uint32_t r = all[man].marker1;
            EXPECT(r > n0);
            if (r == 0 || r > w.movement().records().size()) return;
            const auto& rec = w.movement().records()[r - 1];
            EXPECT_EQ(static_cast<int>(rec.mode), 0);
            EXPECT_EQ(all[civ].marker1, r);
            EXPECT(rec.people.size() == 1 && rec.people[0] == civ + 1);
        }
        if (made && w.civilians().stop12_on_top(civ)) stood = true;
    }
    std::printf("  bribe ended after %d ticks (record %d, target stood %d)\n", t, made ? 1 : 0,
                stood ? 1 : 0);
    EXPECT(made);
    EXPECT(stood);
    EXPECT(!w.orders().queue(man)->has_current());
    EXPECT((all[civ].bribed_mask & (1u << static_cast<unsigned>(g))) != 0);
}

// 0x4D1200 case 0x10 phase 1: a record done (+0x1C; here its target taken into custody, so
// 0x521E10's vt+4 empties it) ends the order with the 74 / 75 bark and no roll: the target's
// hostility and fear toward the gang are untouched.
GOC_TEST(fightgroup_intimidate_civilian_fails_on_a_done_record_4D1200) {
    auto ow = scene1();
    if (!ow) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    EXPECT(pick(w, man, civ));
    if (man == SIZE_MAX || civ == SIZE_MAX) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const auto G = static_cast<std::size_t>(all[man].gang);
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::IntimidatePerson, w, civ));
    for (int t = 0; t < 50 && all[man].marker1 == 0; ++t) w.debug_run_ticks(1);
    const std::uint32_t r = all[man].marker1;
    EXPECT(r != 0);
    if (r == 0) return;
    const std::uint8_t h0 = all[civ].attitude_hostility[G], f0 = all[civ].attitude_fear[G];
    // The record reads done (0x521E00, as a second maker's 0x5DD870 leaves it).
    const_cast<MovementSystem&>(w.movement()).record_set_done(r);
    int t = 0;
    for (; t < 4000 && w.orders().queue(man)->has_current(); ++t) w.debug_run_ticks(1);
    EXPECT(!w.orders().queue(man)->has_current());
    EXPECT_EQ(static_cast<int>(all[civ].attitude_hostility[G]), static_cast<int>(h0));
    EXPECT_EQ(static_cast<int>(all[civ].attitude_fear[G]), static_cast<int>(f0));
}

// GOCS v248: a civilian standing a join's type-12 Stop keeps it through a save and load.
GOC_TEST(fightgroup_stop12_round_trips_v248) {
    auto ow = scene1();
    if (!ow) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    EXPECT(pick(w, man, civ));
    if (man == SIZE_MAX || civ == SIZE_MAX) return;
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::IntimidatePerson, w, civ));
    int t = 0;
    for (; t < 3000 && !w.civilians().stop12_on_top(civ); ++t) w.debug_run_ticks(1);
    EXPECT(w.civilians().stop12_on_top(civ));
    const std::string p = (fs::temp_directory_path() / "goc_fightgroup_v248.sav").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", p));
    auto ow2 = scene1();
    if (!ow2) return;
    World& w2 = *ow2;
    EXPECT(goc::core::load_world_state(w2, "Scene1", p));
    EXPECT(w2.civilians().stop12_on_top(civ));
    EXPECT_EQ(w2.movement().records().size(), w.movement().records().size());
    std::error_code ec;
    fs::remove(p, ec);
}

// ---- Round 2: Kidnap 0x4D45B0's record --------------------------------------------------------

// + the victim's vt+0x130 0x462DB0: the grab makes a mode-0 record
// as the captor's +0x68 at the victim's Pos; an accountant / lawyer victim (0x462DB0) is listed on
// it (+0x68 := it); the captor runs to a spot off its ring and stands Stop(80) (the order's phase 8
// here, retail's 2); then both leave it (+0x68 := 0, the victim off its list) and the walk home
// starts (phase 3).
GOC_TEST(fightgroup_kidnap_grab_record_surround_and_leave_4D45B0) {
    auto ow = scene1();
    if (!ow) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    EXPECT(pick(w, man, civ));
    if (man == SIZE_MAX || civ == SIZE_MAX) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    // The victim: an accountant or lawyer of another gang (vt+0x130 = 0x462DB0), put where the
    // walking civilian stood.
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && !all[i].arrested &&
            !all[i].custody && (all[i].raw_tag == 26 || all[i].raw_tag == 27) &&
            all[i].gang != all[man].gang)
            vic = i;
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    w.orders().clear(vic);
    all[vic].fine_col = all[civ].fine_col;
    all[vic].fine_row = all[civ].fine_row;
    all[vic].sub_x = 48;
    all[vic].sub_y = 48;
    all[vic].marker1 = 0;
    w.reanchor_systems();
    const std::size_t n0 = w.movement().records().size();
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
    bool grabbed = false, left = false;
    std::uint32_t r = 0;
    for (int t = 0; t < 4000 && w.orders().queue(man)->has_current() && !left; ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(man)->current();
        if (!o) break;
        if (!grabbed && o->phase() == 8) {
            grabbed = true;
            r = all[man].marker1;
            EXPECT(r > n0 && r <= w.movement().records().size());
            if (r == 0 || r > w.movement().records().size()) return;
            const auto& rec = w.movement().records()[r - 1];
            EXPECT_EQ(static_cast<int>(rec.mode), 0);
            EXPECT_EQ(all[vic].marker1, r);
            EXPECT(rec.people.size() == 1 && rec.people[0] == vic + 1);
            EXPECT(all[vic].arrested);
        }
        if (grabbed && o->phase() == 3) left = true;
    }
    EXPECT(grabbed);
    EXPECT(left);
    EXPECT_EQ(all[man].marker1, 0u);
    EXPECT_EQ(all[vic].marker1, 0u);
    if (r != 0 && r <= w.movement().records().size())
        EXPECT(w.movement().records()[r - 1].people.empty());
}

// ---- Round 2: the challenge record of the police squad 0x7496F0 (stage 3) ---------------------

namespace {

int fg_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A walkable street cell with three more east of it.
bool fg_street_line(World& w, int& c0, int& r0) {
    const auto& g = *w.grid();
    auto& mv = w.movement();
    const int W = static_cast<int>(g.width() * 5u), H = static_cast<int>(g.height() * 5u);
    for (int r = 20; r < H - 20; ++r)
        for (int c = 20; c < W - 20; ++c) {
            bool line = true;
            for (int k = 0; k <= 3 && line; ++k) {
                const auto* b = g.at(static_cast<std::uint32_t>(c + k), static_cast<std::uint32_t>(r));
                line = b && b->type == 0 && mv.walkable(c + k, r);
            }
            if (!line) continue;
            c0 = c;
            r0 = r;
            return true;
        }
    return false;
}

}  // namespace

// 0x7496F0: the challenge makes a mode-0 record as the squad's +0x68 at the man's Pos,
// the squad listed on it; a class-28 head who submits (0x4D9FB0 LABEL_102) takes it as his +0x68
// with his crew (the head and his +0x114 men listed by vt+8, each man's +0x68 := it), and each crew
// man walks to his own spot off its ring (was: all to the constable's door cell).
GOC_TEST(fightgroup_police_challenge_record_and_crew_spots_7496F0_4D9FB0) {
    auto ow = scene1();
    if (!ow || !ow->grid()) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    const int hg = fg_human(w);
    std::vector<std::size_t> hoods;
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (cop == SIZE_MAX && e.raw_tag == 17) cop = i;
        if (e.on_map() && e.raw_tag == 29 && e.gang == hg && !e.arrested && !e.custody &&
            hoods.size() < 3)
            hoods.push_back(i);
    }
    int c0 = 0, r0 = 0;
    EXPECT(cop != SIZE_MAX && hoods.size() == 3 && fg_street_line(w, c0, r0));
    if (cop == SIZE_MAX || hoods.size() < 3) return;
    Entity& k = all[cop];
    k.fine_col = static_cast<std::uint16_t>(c0);
    k.fine_row = static_cast<std::uint16_t>(r0);
    k.sub_x = k.sub_y = 48;
    k.payroll_flags = 0;
    k.attitude_hostility[static_cast<std::size_t>(hg)] = 0;
    k.attitude_fear[static_cast<std::size_t>(hg)] = 0;
    w.orders().clear(cop);
    goc::core::Order beat;
    beat.kind = goc::core::OrderKind::Patrol;
    beat.flags = goc::core::kOrderAutoIssued;
    beat.patrol_radius = 6;
    w.orders().assign(cop, beat);
    const std::size_t head = hoods[0], m1 = hoods[1], m2 = hoods[2];
    for (std::size_t i : hoods) {
        w.orders().clear(i);
        all[i].weapon = 0;   // unarmed: the vt+0x104 score is 161, he submits
        all[i].squad.clear();
        all[i].squad_leader1 = 0;
        all[i].head_index1 = 0;
        all[i].marker1 = 0;
    }
    all[head].raw_tag = 28;
    all[head].type_index = 28;
    all[m1].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[m2].head_index1 = static_cast<std::uint32_t>(head) + 1;
    all[m1].fine_col = static_cast<std::uint16_t>(c0 + 1);
    all[m1].fine_row = static_cast<std::uint16_t>(r0);
    all[m1].sub_x = all[m1].sub_y = 48;
    all[m1].wanted = true;
    const std::size_t n0 = w.movement().records().size();
    EXPECT(w.debug_police_challenge(cop, m1));
    EXPECT_EQ(w.movement().records().size(), n0 + 1);
    const auto r = static_cast<std::uint32_t>(n0) + 1;
    if (w.movement().records().size() < r) return;
    const auto& rec = w.movement().records()[r - 1];
    EXPECT_EQ(static_cast<int>(rec.mode), 0);
    EXPECT(!rec.people.empty());
    if (rec.people.empty()) return;
    const std::uint32_t squad1 = rec.people[0];   // the squad (the cop or his squad's head)
    EXPECT_EQ(all[squad1 - 1].marker1, r);
    const auto listed = [&](std::size_t i) {
        return std::find(rec.people.begin(), rec.people.end(), i + 1) != rec.people.end();
    };
    EXPECT(listed(head) && listed(m1) && listed(m2));
    EXPECT_EQ(all[head].marker1, r);
    EXPECT_EQ(all[m1].marker1, r);
    EXPECT_EQ(all[m2].marker1, r);
    EXPECT(all[m1].arrested && all[m2].arrested);
}

// ---- Round 3: the Kidnap contest vt+0x134 = 0x4E1790 ---------------------------------

namespace {
// A class-28 head of another gang as the victim beside a walking civilian's spot; both sides alone;
// the captor unarmed. Returns the phase the Kidnap reaches after the surround (0 = the hold broke,
// 3 = the walk home), or -1.
int fg_contest(int victim_fists, int captor_fists, bool& freed, std::uint8_t victim_tag = 28) {
    freed = false;
    auto ow = scene1();
    if (!ow) return -2;
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    if (!pick(w, man, civ)) return -1;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[man].gang &&
            !all[i].arrested && !all[i].custody)
            vic = i;
    if (vic == SIZE_MAX) return -1;
    for (std::size_t i = 0; i < all.size(); ++i)   // nobody on either man's +0x114
        if (all[i].head_index1 == vic + 1 || all[i].head_index1 == man + 1) all[i].head_index1 = 0;
    w.orders().clear(vic);
    all[vic].raw_tag = victim_tag;
    all[vic].type_index = victim_tag;
    all[vic].weapon = 0;
    all[vic].head_index1 = 0;
    all[vic].identity_known_mask = 0;
    all[man].identity_known_mask = 0;
    all[vic].squad.clear();
    all[vic].fine_col = all[civ].fine_col;
    all[vic].fine_row = all[civ].fine_row;
    all[vic].sub_x = all[vic].sub_y = 48;
    all[man].weapon = 0;
    all[man].head_index1 = 0;
    all[vic].skills_aux[1] = static_cast<std::uint8_t>(victim_fists);
    all[man].skills_aux[1] = static_cast<std::uint8_t>(captor_fists);
    w.reanchor_systems();
    if (victim_tag == 28) fg_post(w, vic);
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
    bool surround = false;
    for (int t = 0; t < 4000 && w.orders().queue(man)->has_current(); ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(man)->current();
        if (!o || o->kind != goc::core::OrderKind::Kidnap) break;
        if (o->phase() == 8) surround = true;
        else if (surround) {
            freed = !all[vic].arrested;
            return o->phase();
        }
    }
    return -1;
}
}  // namespace

// 0x4E1790 with the captor unarmed: the victim's side's Fists (+0xAD) + rand(0) & 0xF against the
// captor's + rand(0) % 16; the victim's win breaks the hold (answer 3: phase 0, he is let go), a
// loss is the submit (answer 1: the walk home).
GOC_TEST(fightgroup_kidnap_contest_breaks_or_submits_4E1790) {
    bool freed = false;
    const int strong = fg_contest(255, 0, freed);
    if (strong == -2) { std::puts("  (skipped: no install)"); return; }
    std::printf("  strong victim: phase %d freed %d\n", strong, freed ? 1 : 0);
    EXPECT_EQ(strong, 0);
    EXPECT(freed);
    const int weak = fg_contest(0, 255, freed);
    std::printf("  weak victim: phase %d freed %d\n", weak, freed ? 1 : 0);
    EXPECT_EQ(weak, 3);
    EXPECT(!freed);
}

// ---- Round 4 -------------------------------------------------------------------------------------

// The accountant's and the lawyer's vt+0x134 (vtables 0x77EC80 / 0x782568, +0x134 = thunk 0x4043EF)
// is 0x462EF0, as the command's (0x781428): +0x84 |= 0x80 | 0x80000, the goals cleared, vt+0x80,
// answer 1. No skill is read and no draw is made, so even a strong one submits: the walk home.
GOC_TEST(fightgroup_kidnap_specialist_vt134_always_submits_462EF0) {
    for (const std::uint8_t tag : {std::uint8_t{26}, std::uint8_t{27}}) {
        bool freed = true;
        const int ph = fg_contest(255, 0, freed, tag);
        if (ph == -2) { std::puts("  (skipped: no install)"); return; }
        std::printf("  tag %d, Fists 255 vs 0: phase %d freed %d\n", tag, ph, freed ? 1 : 0);
        EXPECT_EQ(ph, 3);
        EXPECT(!freed);
    }
}

namespace {
bool fg_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
// A leader with a crew-1 order and a man of his on the way: the man leaves the muster (0x522570)
// with or without the Kidnap grab's 0x521E00. Returns whether the leader was handed his order.
int fg_muster_release(bool stop, std::size_t& left) {
    auto ow = scene1();
    if (!ow) return -2;
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    w.meetings().purge_week();   // no other muster holds either man
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    auto& all = ents.all_mutable();
    std::size_t lead = SIZE_MAX, man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && (lead == SIZE_MAX || man == SIZE_MAX); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang < 0 ||
            e.raw_tag != 29 || e.arrested || e.custody)
            continue;
        if (lead == SIZE_MAX) lead = i;
        else if (all[i].gang == all[lead].gang) man = i;
    }
    if (lead == SIZE_MAX || man == SIZE_MAX) return -1;
    w.orders().clear(lead);
    w.orders().clear(man);
    all[lead].raw_tag = 28;
    all[lead].type_index = 28;
    goc::core::DefaultRng rng(11);
    std::vector<goc::core::CapturedOrder> captured(1);
    captured[0].unit_index1 = static_cast<std::uint32_t>(lead) + 1;
    captured[0].order.kind = goc::core::OrderKind::CollectProtection;
    captured[0].order.crew = 1;
    captured[0].order.dest_col = all[lead].fine_col;
    captured[0].order.dest_row = all[lead].fine_row;
    const std::uint32_t mid =
        w.meetings().create(all[lead].gang, static_cast<std::uint32_t>(lead) + 1,
                            {static_cast<std::uint32_t>(man) + 1}, std::move(captured), ents,
                            w.orders(), w.movement(), rng);
    if (mid == 0) return -1;
    w.orders().clear(lead);   // his meeting GoTo has gone: he checks in
    for (int i = 0; i < 40; ++i)
        w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid());
    left = w.meetings().meetings().size();   // the man is still on his way
    if (!w.meetings().leave_522570(static_cast<std::uint32_t>(man) + 1, ents, stop)) return -1;
    for (int i = 0; i < 40; ++i)
        w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid());
    if (!w.meetings().meetings().empty()) return -1;
    const auto* q = w.orders().queue(lead);
    return q && q->has_current() &&
           q->current()->kind == goc::core::OrderKind::CollectProtection;
}
}  // namespace

// 0x4D45B0: the Kidnap grab runs vt+4 (0x522570) and then 0x521E00 (+0x1C := 1) on
// the captor's +0x68. On a muster that is the done flag: 0x522EA0 skips its prune and release
//So the leader is never handed his week order. A plain leave (the Bribe / Intimidate
// record makers have no 0x521E00) empties list A and the muster releases.
GOC_TEST(fightgroup_kidnap_grab_stops_the_muster_521E00) {
    if (!fg_install()) { std::puts("  (skipped: no install)"); return; }
    std::size_t live = 0;
    const int plain = fg_muster_release(false, live);
    std::printf("  plain leave: released %d (live before %zu)\n", plain, live);
    EXPECT_EQ(live, 1u);
    EXPECT_EQ(plain, 1);
    const int grab = fg_muster_release(true, live);
    std::printf("  grab leave: released %d (live before %zu)\n", grab, live);
    EXPECT_EQ(live, 1u);
    EXPECT_EQ(grab, 0);
}

// ---- Round 5: the submitted victim's men held; the custody records by the victim's class -----

namespace {
struct FgCustody {
    int phase = -1;                  // the phase after the surround (3 = the walk home)
    std::vector<bool> men_held;      // each crew man: arrested, no escort link
    int records_victim = 0;          // held records naming the victim after custody
    int records_men = 0;             // held records naming his men
    bool victim_held = false;        // still arrested after custody
    // Round 7, with `rollover`: after the member reset (World::run_weekly_crew_morale).
    std::uint32_t reset_escort = 0xFFFFFFFFu;
    bool reset_held = false, reset_home = false;
    int reset_records = 0;
    // Round 9 (4DCC30-UPKEEP): the ticks after the reset until he is let go (-1: not in 48), his
    // +0x44 on that tick (& 0xF must be 0), and his state then.
    int freed_after = -1;
    int freed_44 = -1;
    bool freed_home = false;
    int freed_records = 0;
    // Round 9, with crew28: the first crew man re-tagged 28. The ticks from the submit until he is
    // let go (-1: not in 48), his +0x44 then; and whether the hood man is still held at the end.
    int man28_freed_after = -1;
    int man28_44 = -1;
    bool man28_home = false;
    bool hood_man_held_end = false;
};
// The +0x44 counter as 0x5D2740 reads it: the recode's look_tick (carry r10, 3.B: the
// per-id phase hash it used to add is gone, the byte is retail's).
int fg_plus44(const Entity& e) { return e.look_tick; }
// A victim of another gang (class `tag`) with `crew` men of his gang on his +0x114 (head_index1),
// weaker than the unarmed captor, kidnapped beside a walking civilian. The walk home is skipped
// (the order is set to the custody phase once it starts), so the custody arm runs at once.
int fg_custody(std::uint8_t tag, int crew, FgCustody& out, bool rollover = false,
               bool crew28 = false, bool fixes = false) {
    auto ow = scene1();
    if (!ow) return -2;
    World& w = *ow;
    w.set_fix_original_bugs(fixes);
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    if (!pick(w, man, civ)) return -1;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[man].gang &&
            !all[i].arrested && !all[i].custody)
            vic = i;
    if (vic == SIZE_MAX) return -1;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == vic + 1 || all[i].head_index1 == man + 1) all[i].head_index1 = 0;
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && static_cast<int>(men.size()) < crew; ++i)
        if (i != vic && i != man && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].gang == all[vic].gang && all[i].raw_tag == 29 &&
            !all[i].arrested && !all[i].custody) {
            all[i].head_index1 = static_cast<std::uint32_t>(vic) + 1;
            all[i].skills_aux[1] = 0;
            men.push_back(i);
        }
    if (static_cast<int>(men.size()) < crew) return -1;
    if (crew28 && !men.empty()) {
        all[men[0]].raw_tag = 28;
        all[men[0]].type_index = 28;
        all[men[0]].marker1 = 0;
        w.orders().clear(men[0]);
    }
    w.orders().clear(vic);
    all[vic].raw_tag = tag;
    all[vic].type_index = tag;
    all[vic].weapon = 0;
    all[vic].identity_known_mask = 0;
    all[man].identity_known_mask = 0;
    all[vic].squad.clear();
    all[vic].fine_col = all[civ].fine_col;
    all[vic].fine_row = all[civ].fine_row;
    all[vic].sub_x = all[vic].sub_y = 48;
    all[man].weapon = 0;
    all[man].head_index1 = 0;
    all[vic].skills_aux[1] = 0;
    all[man].skills_aux[1] = 255;
    w.reanchor_systems();
    if (tag == 28) fg_post(w, vic);
    if (crew28 && !men.empty()) fg_post(w, men[0]);
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
    bool surround = false;
    for (int t = 0; t < 4000 && w.orders().queue(man)->has_current(); ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(man)->current();
        if (!o || o->kind != goc::core::OrderKind::Kidnap) break;
        if (o->phase() == 8) { surround = true; continue; }
        if (!surround) continue;
        out.phase = o->phase();
        for (const std::size_t m : men)
            out.men_held.push_back(all[m].arrested && all[m].escort_officer == 0);
        if (crew28) {
            // The submit was the last tick (phase 8 -> 3). The class-28 man is held with no +0xA4.
            const std::size_t m28 = men[0];
            if (!all[m28].arrested) {
                out.man28_freed_after = 0;   // let go on the submit's own tick
                out.man28_44 = fg_plus44(all[m28]);
            }
            // Carry r12 re-stage: a head's +0x44 steps twice per update under goal 12 / 1 (0x6F22D0
            // case 0xC / case 1: the arm's ++, then LABEL_964 -> the base executor's), so it reaches a
            // multiple of 16 only from an even phase. Retail's phase is a
            // random byte (Mobile_init2 0x1B9); the fixture takes an even one (an odd one never reaches
            // a multiple of 16 under these goals, so 0x4DCC30's 16th-update arm never runs for it).
            all[m28].look_tick = static_cast<std::uint8_t>(all[m28].look_tick & ~1u);
            for (int k = 1; k <= 48 && out.man28_freed_after < 0; ++k) {
                w.debug_run_ticks(1);
                if (!all[m28].arrested) {
                    out.man28_freed_after = k;
                    out.man28_44 = fg_plus44(all[m28]);
                    const auto* mq = w.orders().queue(m28);
                    out.man28_home = mq && mq->has_current() &&
                                     mq->current()->kind == goc::core::OrderKind::ReturnToBase;
                }
            }
            out.hood_man_held_end = men.size() > 1 && all[men[1]].arrested;
            return 0;
        }
        if (out.phase != 3) return 0;
        const_cast<goc::core::OrderQueue*>(w.orders().queue(man))->current_mutable()->set_phase(2);
        for (int k = 0; k < 4 && w.orders().queue(man)->has_current(); ++k) w.debug_run_ticks(1);
        for (const auto& ab : w.orders().abductions()) {
            if (!ab.held || ab.status != 0) continue;
            if (ab.captive_index1 == vic + 1) ++out.records_victim;
            for (const std::size_t m : men)
                if (ab.captive_index1 == m + 1) ++out.records_men;
        }
        out.victim_held = all[vic].arrested;
        if (rollover) {
            // The round-7 pin is an UNPOSTED class-28 prisoner (0x460300 takes a posted man's arm
            // 0x4C3AA0 with no reset): the staged post (fg_post) is cleared before the reset.
            all[vic].post_cleared = true;
            w.debug_run_weekly_crew_morale();
            out.reset_escort = all[vic].escort_officer;
            out.reset_held = all[vic].arrested;
            const auto* vq = w.orders().queue(vic);
            out.reset_home = vq && vq->has_current() &&
                             vq->current()->kind == goc::core::OrderKind::ReturnToBase;
            for (const auto& ab : w.orders().abductions())
                if (ab.held && ab.status == 0 && ab.captive_index1 == vic + 1) ++out.reset_records;
            // Round 9: 0x4DCC30 runs at his next 16th person update, not at the reset.
            for (int k = 1; k <= 48 && out.freed_after < 0 && all[vic].arrested; ++k) {
                w.debug_run_ticks(1);
                if (!all[vic].arrested) {
                    out.freed_after = k;
                    out.freed_44 = fg_plus44(all[vic]);
                    const auto* fq = w.orders().queue(vic);
                    out.freed_home = fq && fq->has_current() &&
                                     fq->current()->kind == goc::core::OrderKind::ReturnToBase;
                    for (const auto& ab : w.orders().abductions())
                        if (ab.held && ab.status == 0 && ab.captive_index1 == vic + 1)
                            ++out.freed_records;
                }
            }
        }
        return 0;
    }
    return -1;
}
}  // namespace

// 0x4E1790's submit holds the victim's +0x114 men too (+0x84 |= 0x80 | 0x80000; no
// +0xA4). Custody (0x4D45B0 @0x4D5779-@0x4D5785): a class-28 victim gets his record and one for
// each man (LABEL_281); the command (30) gets none (the default 0x4D59FD) and stays held.
GOC_TEST(fightgroup_kidnap_men_held_and_custody_records_by_class_4E1790_4D5785) {
    FgCustody lt;
    const int r = fg_custody(28, 2, lt);
    if (r == -2) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(r, 0);
    std::printf("  class 28 + 2 men: phase %d men held %d/%d, records victim %d men %d\n", lt.phase,
                static_cast<int>(std::count(lt.men_held.begin(), lt.men_held.end(), true)),
                static_cast<int>(lt.men_held.size()), lt.records_victim, lt.records_men);
    EXPECT_EQ(lt.phase, 3);
    EXPECT_EQ(lt.men_held.size(), 2u);
    for (const bool h : lt.men_held) EXPECT(h);
    EXPECT_EQ(lt.records_victim, 1);
    EXPECT_EQ(lt.records_men, 2);
    // Round 8: a hood never reaches custody (FG.17: his boss replaces him, or he is re-made); the
    // command (class 30, 0x462DB0 / 0x462EF0) still takes the default arm.
    FgCustody hood;
    EXPECT_EQ(fg_custody(30, 0, hood), 0);
    std::printf("  class 30: phase %d, records %d, still held %d\n", hood.phase, hood.records_victim,
                hood.victim_held ? 1 : 0);
    EXPECT_EQ(hood.phase, 3);
    EXPECT_EQ(hood.records_victim, 0);
    EXPECT(hood.victim_held);
}

// ---- Round 6: retail keeps the victim held where the recode let him go -----------------------

namespace {
struct FgKept {
    int phase = -1;            // the phase after the surround (3 = the walk home)
    bool order_over = false;   // the captor runs no Kidnap any more
    bool held = false;         // the victim: arrested, escort = the captor
    bool entry = false;        // an abduction entry still names him
    bool held_after_death = false;   // after the captor is gone
    bool sent_home = false;          // 0x4DA9D0's release: a ReturnToBase order
};
// fg_custody's set-up (a victim of class `tag`, weaker than the unarmed captor). On the walk home
// (phase 3): `cut` false sends the walk to a cell with no walkable neighbour (the "no cell to walk
// home to" LABEL_246 arm); `cut` true deletes the captor's orders, as the rollover's member reset
// does (0x460300 f.72-f.78). Then the captor dies.
int fg_kept(std::uint8_t tag, bool cut, FgKept& out) {
    auto ow = scene1();
    if (!ow) return -2;
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    if (!pick(w, man, civ)) return -1;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[man].gang &&
            !all[i].arrested && !all[i].custody)
            vic = i;
    if (vic == SIZE_MAX) return -1;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == vic + 1 || all[i].head_index1 == man + 1) all[i].head_index1 = 0;
    w.orders().clear(vic);
    all[vic].raw_tag = tag;
    all[vic].type_index = tag;
    all[vic].weapon = 0;
    all[vic].identity_known_mask = 0;
    all[man].identity_known_mask = 0;
    all[vic].squad.clear();
    all[vic].fine_col = all[civ].fine_col;
    all[vic].fine_row = all[civ].fine_row;
    all[vic].sub_x = all[vic].sub_y = 48;
    all[man].weapon = 0;
    all[man].head_index1 = 0;
    all[vic].skills_aux[1] = 0;
    all[man].skills_aux[1] = 255;
    w.reanchor_systems();
    if (tag == 28) fg_post(w, vic);
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
    const auto man1 = static_cast<std::uint32_t>(man) + 1;
    bool surround = false;
    for (int t = 0; t < 4000 && w.orders().queue(man)->has_current(); ++t) {
        w.debug_run_ticks(1);
        const goc::core::Order* o = w.orders().queue(man)->current();
        if (!o || o->kind != goc::core::OrderKind::Kidnap) break;
        if (o->phase() == 8) { surround = true; continue; }
        if (!surround) continue;
        out.phase = o->phase();
        if (out.phase != 3) return 0;
        if (cut) {
            w.orders().clear(man);
        } else {
            auto* cur = const_cast<goc::core::OrderQueue*>(w.orders().queue(man))->current_mutable();
            cur->dest_col = 60000;
            cur->dest_row = 60000;
        }
        for (int k = 0; k < 4; ++k) w.debug_run_ticks(1);
        const goc::core::Order* now = w.orders().queue(man)->current();
        out.order_over = !now || now->kind != goc::core::OrderKind::Kidnap;
        out.held = all[vic].arrested && all[vic].escort_officer == man1;
        for (const auto& ab : w.orders().abductions())
            if (ab.captive_index1 == vic + 1) out.entry = true;
        all[man].alive = false;   // the holder is gone (+0x24 & 0x38000000)
        for (int k = 0; k < 4; ++k) w.debug_run_ticks(1);
        out.held_after_death = all[vic].arrested;
        const goc::core::Order* vo = w.orders().queue(vic) ? w.orders().queue(vic)->current() : nullptr;
        out.sent_home = vo && vo->kind == goc::core::OrderKind::ReturnToBase;
        return 0;
    }
    return -1;
}
}  // namespace

// LABEL_246 (0x4D45B0, reached from phase 6 when the captor or the victim
// is off the hideout cell) only sets the order's done bit, and the rollover's order delete
// (0x460300 f.72-f.78) writes nothing on the victim either: he keeps +0x84 0x80 | 0x80000 and
// +0xA4 = the captor, with no record. Once the captor is gone, a class-28 victim is let go and
// sent home by 0x4DA9D0's arrested arm (vt+0x138); an accountant's vt+0x138 (0x462F30) is a
// retn, so he stays held.
GOC_TEST(fightgroup_kidnap_label246_and_reset_cut_keep_the_hold_4D45B0_4DA9D0) {
    for (const bool cut : {false, true}) {
        FgKept lt;
        const int r = fg_kept(28, cut, lt);
        if (r == -2) { std::puts("  (skipped: no install)"); return; }
        EXPECT_EQ(r, 0);
        std::printf("  %s, class 28: phase %d over %d held %d entry %d, captor dead: held %d home %d\n",
                    cut ? "reset cut" : "LABEL_246", lt.phase, lt.order_over ? 1 : 0,
                    lt.held ? 1 : 0, lt.entry ? 1 : 0, lt.held_after_death ? 1 : 0,
                    lt.sent_home ? 1 : 0);
        EXPECT_EQ(lt.phase, 3);
        EXPECT(lt.order_over);
        EXPECT(lt.held);
        EXPECT(!lt.entry);
        EXPECT(!lt.held_after_death);
        EXPECT(lt.sent_home);
        // Round 8: a hood no longer walks home held (FG.17); the accountant (vt+0x138 0x462F30, a
        // retn) stands for the classes with no check.
        FgKept hood;
        EXPECT_EQ(fg_kept(26, cut, hood), 0);
        std::printf("  %s, class 26: phase %d over %d held %d entry %d, captor dead: held %d\n",
                    cut ? "reset cut" : "LABEL_246", hood.phase, hood.order_over ? 1 : 0,
                    hood.held ? 1 : 0, hood.entry ? 1 : 0, hood.held_after_death ? 1 : 0);
        EXPECT_EQ(hood.phase, 3);
        EXPECT(hood.order_over);
        EXPECT(hood.held);
        EXPECT(!hood.entry);
        EXPECT(hood.held_after_death);
    }
}

// ---- Round 7: the rollover's 0x460300 f.52 and 0x4DCC30's no-holder arm ---------------------------

// 0x460300 f.52 zeroes +0xA4 on every man the weekly reaches. An unposted class-28 prisoner then has
// no holder and no +0x68, so 0x4DCC30 lets him go: the bit off and a type-16 order home.
// His 0x5C record stays. A hood loses the holder too, but his vt+0xA0 (0x6F9A20) is a
// nullsub, so he stays held.
GOC_TEST(fightgroup_kidnap_rollover_zeroes_the_holder_460300_and_frees_a_28_4DCC30) {
    FgCustody lt;
    const int r = fg_custody(28, 0, lt, true);
    if (r == -2) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(r, 0);
    std::printf("  class 28: custody held %d records %d; after the reset escort %u held %d home %d "
                "records %d; let go %d ticks later (+0x44 %d) home %d records %d\n",
                lt.victim_held ? 1 : 0, lt.records_victim, lt.reset_escort, lt.reset_held ? 1 : 0,
                lt.reset_home ? 1 : 0, lt.reset_records, lt.freed_after, lt.freed_44,
                lt.freed_home ? 1 : 0, lt.freed_records);
    EXPECT(lt.victim_held);
    EXPECT_EQ(lt.records_victim, 1);
    EXPECT_EQ(lt.reset_escort, 0u);
    // Round 9 (4DCC30-UPKEEP, re-staged from "let go at the reset"): the reset only zeroes his
    // holder; 0x4DCC30 lets him go at his next 16th person update (0x5D2740: the +0x44
    // step whose new value & 0xF is 0), within 16 heavy ticks (32 ticks). His 0x5C record stays.
    EXPECT(lt.reset_held);
    EXPECT(lt.freed_after >= 1 && lt.freed_after <= 32);
    EXPECT_EQ(lt.freed_44 & 0xF, 0);
    EXPECT(lt.freed_home);
    EXPECT_EQ(lt.freed_records, 1);
    // Round 8: a hood never reaches custody (FG.17); his f.52 case is pinned in
    // fightgroup_kidnap_bossless_hood_remade_no_contest_6F9BA0_OB28 (a reset during the surround).
}

// ---- Round 8: the hood's vt+0x130 / vt+0x134 (0x6F9B70 / 0x6F9BA0), FG.17 --------------

namespace {
struct FgHood {
    // During the surround (phase 8):
    bool boss_seized = false;       // the boss: arrested, escort = the captor
    bool hood_seized = false;       // the hood: arrested or escort = the captor
    // After the surround (the first phase past 8):
    int phase = -1;
    std::uint32_t target1 = 0;      // the order's victim (index + 1)
    int hood_class = 0;             // the hood's class byte (raw 28 + type 31 = 31)
    std::uint32_t hood_team = 0;    // his crew_leader_index1
    bool hood_held = false;         // arrested
    std::uint32_t hood_escort = 0;
    bool hood_home = false;         // a ReturnToBase order
    bool hood_on_fc = false;        // on his gang's +0xFC list
    bool boss_held = false;
    // After the walk home is cut short (the order then set to custody, phase 2):
    bool order_over = false;
    int records_boss = 0, records_hood = 0;
    // `reset`: the member reset run during the surround instead.
    std::uint32_t reset_escort = 0xFFFFFFFFu;
    bool reset_held = false;
    // Round 9: the ticks after the surround until the re-made man is let go (-1: not in 48), and
    // his +0x44 then.
    int freed_after = -1;
    int freed_44 = -1;
    bool held_at_surround = false;
};
// A hood of another gang (class 29) kidnapped by an unarmed captor beside a walking civilian.
// mode 0: he has a boss, a class-28 man of his gang standing with him, the hood on his +0x114;
// mode 1: no boss, no team (the gang's +0xFC as it is); mode 2: no boss, a team (+0xC0);
// mode 3: no boss, no team, no gang; mode 4: as 1 with the gang's +0xFC emptied.
// boss_fists / hood_fists against the captor's `captor_fists`.
int fg_hood(int mode, int boss_fists, int hood_fists, int captor_fists, FgHood& out,
            bool reset = false, int shift44 = 0, bool fixes = false) {
    auto ow = scene1();
    if (!ow) return -2;
    World& w = *ow;
    w.set_fix_original_bugs(fixes);
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    if (!pick(w, man, civ)) return -1;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t vic = SIZE_MAX, boss = SIZE_MAX, team = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[man].gang &&
            !all[i].arrested && !all[i].custody)
            vic = i;
    if (vic == SIZE_MAX) return -1;
    const int g = all[vic].gang;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != vic && i != man && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].gang == g && all[i].raw_tag == 29 && !all[i].arrested &&
            !all[i].custody) {
            if (boss == SIZE_MAX) boss = i;
            else if (team == SIZE_MAX) team = i;
        }
    if (boss == SIZE_MAX || team == SIZE_MAX) return -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].head_index1 == vic + 1 || all[i].head_index1 == man + 1 ||
            all[i].head_index1 == boss + 1)
            all[i].head_index1 = 0;
    }
    w.orders().clear(vic);
    w.orders().clear(boss);
    Entity& v = all[vic];
    v.weapon = 0;
    v.identity_known_mask = 0;
    v.squad.clear();
    v.head_index1 = 0;
    v.crew_leader_index1 = 0;
    v.fine_col = all[civ].fine_col;
    v.fine_row = all[civ].fine_row;
    v.sub_x = v.sub_y = 48;
    v.skills_aux[1] = static_cast<std::uint8_t>(hood_fists);
    // Round 9: his +0x44 phase (retail's is a random byte, Mobile_init2 0x1B9), moved so that his
    // 16th update does not fall on the re-make's own update.
    v.look_tick = static_cast<std::uint8_t>(v.look_tick + shift44);
    if (mode == 0) {
        Entity& b = all[boss];
        b.raw_tag = 28;
        b.type_index = 28;
        b.head_index1 = 0;
        b.weapon = 0;
        b.identity_known_mask = 0;
        b.squad.clear();
        b.fine_col = v.fine_col;
        b.fine_row = v.fine_row;
        b.sub_x = b.sub_y = 40;
        b.skills_aux[1] = static_cast<std::uint8_t>(boss_fists);
        v.head_index1 = static_cast<std::uint32_t>(boss) + 1;
    } else if (mode == 2) {
        v.crew_leader_index1 = static_cast<std::uint32_t>(team) + 1;
    } else if (mode == 3) {
        v.gang = -1;
    } else if (mode == 4) {
        w.gang_lists_mutable(static_cast<std::size_t>(g)).lt_fc.clear();
    }
    all[man].identity_known_mask = 0;
    all[man].weapon = 0;
    all[man].head_index1 = 0;
    all[man].skills_aux[1] = static_cast<std::uint8_t>(captor_fists);
    w.reanchor_systems();
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
    const auto man1 = static_cast<std::uint32_t>(man) + 1;
    bool surround = false;
    for (int t = 0; t < 4000; ++t) {
        w.debug_run_ticks(1);
        const auto* q = w.orders().queue(man);
        const goc::core::Order* o = q && q->has_current() ? q->current() : nullptr;
        if (o && o->kind == goc::core::OrderKind::Kidnap && o->phase() == 8) {
            if (!surround) {
                out.boss_seized = all[boss].arrested && all[boss].escort_officer == man1;
                out.hood_seized = all[vic].arrested || all[vic].escort_officer == man1;
                if (reset) {
                    w.debug_run_weekly_crew_morale();
                    out.reset_escort = all[vic].escort_officer;
                    out.reset_held = all[vic].arrested;
                    return 0;
                }
            }
            surround = true;
            // Merge 147 (teamsched r13: the gate / copy / walk home changed the absolute tick the
            // surround ends on). 0x4DCC30 lets a re-made man go at his 16th person update, a
            // phase of his random +0x44 byte (Mobile_init2 0x1B9): pin that phase to the surround
            // itself (8 updates short of the 16th) instead of to the tick the run started on.
            if (shift44 != 0) all[vic].look_tick = static_cast<std::uint8_t>(16 - shift44);
            continue;
        }
        if (!surround) {
            if (!o || o->kind != goc::core::OrderKind::Kidnap) return -1;
            continue;
        }
        out.phase = o && o->kind == goc::core::OrderKind::Kidnap ? o->phase() : -1;
        out.target1 = o ? o->target_index1 : 0;
        out.hood_class = all[vic].raw_tag == 28 && all[vic].type_index == 31 ? 31 : all[vic].raw_tag;
        out.hood_team = all[vic].crew_leader_index1;
        out.hood_held = all[vic].arrested;
        out.hood_escort = all[vic].escort_officer;
        const auto* vq = w.orders().queue(vic);
        out.hood_home = vq && vq->has_current() &&
                        vq->current()->kind == goc::core::OrderKind::ReturnToBase;
        if (g >= 0) out.hood_on_fc = w.gang_lists(static_cast<std::size_t>(g)).lt_fc.contains(
                        static_cast<std::uint32_t>(vic) + 1);
        out.boss_held = all[boss].arrested && all[boss].escort_officer == man1;
        out.held_at_surround = out.hood_held;
        if (out.phase == 3) {
            const_cast<goc::core::OrderQueue*>(w.orders().queue(man))->current_mutable()->set_phase(2);
        }
        // Round 9 (4DCC30-UPKEEP): a re-made 28 / 31 is let go at his 16th person update; watch
        // for it on each tick from here.
        const bool remade = out.hood_class == 28 || out.hood_class == 31;
        const auto watch = [&](int k) {
            if (remade && out.held_at_surround && out.freed_after < 0 && !all[vic].arrested) {
                out.freed_after = k;
                out.freed_44 = fg_plus44(all[vic]);
            }
        };
        int k = 0;
        for (; k < 8 && w.orders().queue(man)->has_current(); ++k) {
            w.debug_run_ticks(1);
            watch(k + 1);
        }
        const auto* q2 = w.orders().queue(man);
        out.order_over = !q2 || !q2->has_current() ||
                         q2->current()->kind != goc::core::OrderKind::Kidnap;
        if (remade) {
            for (; k < 48 && out.freed_after < 0 && all[vic].arrested; ++k) {
                w.debug_run_ticks(1);
                watch(k + 1);
            }
            out.hood_held = all[vic].arrested;
            out.hood_escort = all[vic].escort_officer;
            const auto* vq2 = w.orders().queue(vic);
            out.hood_home = vq2 && vq2->has_current() &&
                            vq2->current()->kind == goc::core::OrderKind::ReturnToBase;
        }
        for (const auto& ab : w.orders().abductions()) {
            if (!ab.held || ab.status != 0) continue;
            if (ab.captive_index1 == boss + 1) ++out.records_boss;
            if (ab.captive_index1 == vic + 1) ++out.records_hood;
        }
        return 0;
    }
    return -1;
}
}  // namespace

// 0x6F9B70 / 0x6F9BA0: a hood with a boss (+0xBC) answers through his boss (this = the boss). The
// boss's 0x4E13F0 / 0x4E1790 run: the boss is the one held (+0xA4 := the captor), the contest is the
// boss's Fists and his men's, and his submit holds his +0x114 men (the hood). Then 0x4D45B0 phase 5
// (L911) replaces the hood as the order's victim by his +0xBC, so custody registers the boss and
// one record for each of his men.
GOC_TEST(fightgroup_kidnap_hood_with_a_boss_answers_through_him_6F9B70_6F9BA0) {
    FgHood sub;
    const int r = fg_hood(0, 0, 0, 255, sub);
    if (r == -2) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(r, 0);
    std::printf("  weak boss: boss seized %d hood seized %d; phase %d target %u boss held %d hood held "
                "%d escort %u; records boss %d hood %d\n",
                sub.boss_seized ? 1 : 0, sub.hood_seized ? 1 : 0, sub.phase, sub.target1,
                sub.boss_held ? 1 : 0, sub.hood_held ? 1 : 0, sub.hood_escort, sub.records_boss,
                sub.records_hood);
    EXPECT(!sub.boss_seized);   // 0x4E13F0: no hold until the contest
    EXPECT(!sub.hood_seized);
    EXPECT_EQ(sub.phase, 3);
    EXPECT(sub.boss_held);
    EXPECT(sub.hood_held);          // the boss's submit holds his +0x114 men
    EXPECT_EQ(sub.hood_escort, 0u);
    EXPECT_EQ(sub.hood_class, 29);  // not re-made
    EXPECT(sub.order_over);
    EXPECT_EQ(sub.records_boss, 1);
    EXPECT_EQ(sub.records_hood, 1);
    // The contest is the boss's side: his Fists plus his men's (the hood's) against a weak captor
    // break the hold (answer 3, phase 0).
    FgHood brk;
    EXPECT_EQ(fg_hood(0, 0, 255, 0, brk), 0);
    std::printf("  boss side with the hood's Fists: phase %d boss held %d\n", brk.phase,
                brk.boss_held ? 1 : 0);
    EXPECT_EQ(brk.phase, 0);
    EXPECT(!brk.boss_held);
}

// 0x6F9BA0 with no boss re-makes the hood (a team: a class-28 head under it; else, the gang's +0xFC
// not empty, a class-28 head; else a class-31 lieutenant on +0xFC) and then calls vt+0x134 on the OLD
// record, which answers 0x462EF0: no contest, even for a strong hood. The new record has
// +0xA4 = 0, so 0x4DCC30's no-holder arm sends him home free and no prisoner is registered. Earlier,
// his vt+0x130 0x6F9B70 is 0x462DB0: no bout at the grab. A rollover during the surround zeroes his
// holder (0x460300 f.52) and leaves him held (the hood's vt+0xA0 0x6F9A20 is a nullsub). With no
// gang he is not re-made; phase 5 would fault: the recode keeps him held.
GOC_TEST(fightgroup_kidnap_bossless_hood_remade_no_contest_6F9BA0_OB28) {
    FgHood h;
    const int r = fg_hood(1, 0, 255, 0, h, false, 8);
    if (r == -2) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(r, 0);
    std::printf("  no team: seized %d; phase %d class %d held %d escort %u home %d over %d "
                "records %d\n", h.hood_seized ? 1 : 0, h.phase, h.hood_class, h.hood_held ? 1 : 0,
                h.hood_escort, h.hood_home ? 1 : 0, h.order_over ? 1 : 0, h.records_hood);
    EXPECT(h.hood_seized);
    EXPECT_EQ(h.phase, 3);          // answer 1: a strong hood did not break the hold
    EXPECT_EQ(h.hood_class, 28);
    // Round 9 (4DCC30-UPKEEP, re-staged from "let go at the re-make"): he is still held when the
    // surround ends and 0x4DCC30 lets him go at his 16th person update (+0x44 & 0xF == 0).
    std::printf("  no team: held at the surround %d, let go %d ticks later (+0x44 %d)\n",
                h.held_at_surround ? 1 : 0, h.freed_after, h.freed_44);
    EXPECT(h.held_at_surround);
    EXPECT(h.freed_after >= 1 && h.freed_after <= 32);
    EXPECT_EQ(h.freed_44 & 0xF, 0);
    EXPECT(!h.hood_held);
    EXPECT_EQ(h.hood_escort, 0u);
    EXPECT(h.hood_home);
    EXPECT(h.order_over);
    EXPECT_EQ(h.records_hood, 0);
    FgHood t;
    EXPECT_EQ(fg_hood(2, 0, 255, 0, t, false, 4), 0);
    std::printf("  team: class %d team %u held %d home %d\n", t.hood_class, t.hood_team,
                t.hood_held ? 1 : 0, t.hood_home ? 1 : 0);
    EXPECT_EQ(t.hood_class, 28);
    EXPECT(t.hood_team != 0u);
    EXPECT(!t.hood_held);
    EXPECT(t.hood_home);
    FgHood lt;
    EXPECT_EQ(fg_hood(4, 0, 255, 0, lt), 0);
    std::printf("  +0xFC empty: class %d on +0xFC %d held %d\n", lt.hood_class,
                lt.hood_on_fc ? 1 : 0, lt.hood_held ? 1 : 0);
    EXPECT_EQ(lt.hood_class, 31);
    EXPECT(lt.hood_on_fc);
    EXPECT(!lt.hood_held);
    // Round 9: each re-made case is let go on a 16th update (+0x44 & 0xF == 0).
    for (const FgHood* f : {&t, &lt}) {
        std::printf("  re-made %d: held at the surround %d, let go %d ticks later (+0x44 %d)\n",
                    f->hood_class, f->held_at_surround ? 1 : 0, f->freed_after, f->freed_44);
        if (f->held_at_surround) {
            EXPECT(f->freed_after >= 1 && f->freed_after <= 32);
            EXPECT_EQ(f->freed_44 & 0xF, 0);
        }
    }
    FgHood ng;
    EXPECT_EQ(fg_hood(3, 0, 255, 0, ng), 0);
    std::printf("  no gang: class %d held %d escort %u over %d\n", ng.hood_class,
                ng.hood_held ? 1 : 0, ng.hood_escort, ng.order_over ? 1 : 0);
    EXPECT_EQ(ng.hood_class, 29);
    EXPECT(ng.hood_held);
    EXPECT(ng.hood_escort != 0u);
    EXPECT(ng.order_over);
    FgHood rs;
    EXPECT_EQ(fg_hood(1, 0, 0, 255, rs, true), 0);
    std::printf("  reset in the surround: escort %u held %d\n", rs.reset_escort,
                rs.reset_held ? 1 : 0);
    EXPECT_EQ(rs.reset_escort, 0u);
    EXPECT(rs.reset_held);
}

// ---- Round 9: 4DCC30-UPKEEP, 0x4DCC30's no-holder arm at every 16th person update -------------

// 0x5D2740 steps +0x44 on every person update and, when the new value & 0xF is 0, calls
// vt+0xA0 (0x4DCC30 for a class 28 / 31). Its no-holder arm lets go a man with bit 0x80,
// no +0xA4, no +0x68 and on neither police list. 0x4E1790's submit holds the victim's
// +0x114 men with no +0xA4, so a class-28 man among them is let go at his next 16th update (bit
// off, a type-16 order home), while a hood man (vt+0xA0 0x6F9A20, a nullsub) stays held.
GOC_TEST(fightgroup_upkeep_4DCC30_frees_a_held_28_on_the_victims_114) {
    FgCustody c;
    const int r = fg_custody(28, 2, c, false, true);
    if (r == -2) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(r, 0);
    std::printf("  class-28 man on the victim's +0x114: held at the submit %d, let go %d ticks later "
                "(+0x44 %d) home %d; the hood man held %d\n",
                !c.men_held.empty() && c.men_held[0] ? 1 : 0, c.man28_freed_after, c.man28_44,
                c.man28_home ? 1 : 0, c.hood_man_held_end ? 1 : 0);
    EXPECT_EQ(c.phase, 3);
    EXPECT_EQ(c.men_held.size(), 2u);
    if (c.men_held.size() < 2) return;
    EXPECT(c.men_held[1]);          // the hood man: held by the submit
    if (c.men_held[0]) {            // held by the submit (not let go on that same update)
        EXPECT(c.man28_freed_after >= 1 && c.man28_freed_after <= 32);
        EXPECT(c.man28_home);
    } else {
        EXPECT_EQ(c.man28_freed_after, 0);
    }
    EXPECT_EQ(c.man28_44 & 0xF, 0);
    EXPECT(c.hood_man_held_end);
}

// ---- Round 9: goal 12, the type-12 Stop (0x565790; 0x5D2740 case 0xC) ---------------

// 0x4D45B0 L510: the captor's Stop(0, 80, the victim) under his run to the ring spot. Each person
// update of it (0x5D2740 case 0xC): count <= 0 -> the goal pops (frame 0, vt+0x80: stand) and the
// update ends; else at an animation loop's start (frame 0) he faces the victim (0x407356) and draws
// rand % 100: >= 10 stand (2), 1..9 action 5, 0 action 4 when id & 3 == 0 else 5; then the frame
// steps by the speed (wrapping at the row's frame count) and the count drops by the speed.
GOC_TEST(fightgroup_goal12_kidnap_captor_stop_faces_the_victim_and_draws_5D2740_case_C) {
    auto ow = scene1();
    if (!ow) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    EXPECT(pick(w, man, civ));
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[man].gang &&
            !all[i].arrested && !all[i].custody)
            vic = i;
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].head_index1 == vic + 1 || all[i].head_index1 == man + 1) all[i].head_index1 = 0;
    w.orders().clear(vic);
    all[vic].raw_tag = 26;   // an accountant: 0x462DB0, no bout, no contest
    all[vic].type_index = 26;
    all[vic].weapon = 0;
    all[vic].identity_known_mask = 0;
    all[vic].squad.clear();
    all[vic].fine_col = all[civ].fine_col;
    all[vic].fine_row = all[civ].fine_row;
    all[vic].sub_x = all[vic].sub_y = 48;
    all[man].identity_known_mask = 0;
    all[man].weapon = 0;
    all[man].head_index1 = 0;
    w.reanchor_systems();
    w.orders().clear(man);
    w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
    const auto vic1 = static_cast<std::uint32_t>(vic) + 1;
    bool seen = false, popped = false, after_pop_phase8 = false;
    int updates = 0, loops = 0, faced_ok = 0, act_bad = 0, count_bad = 0, first = -1;
    int speed = 0, post_pop = 0;
    for (int t = 0; t < 4000; ++t) {
        int c0 = 0;
        std::uint32_t t0 = 0;
        const bool on0 = w.orders().stop12_of(man, c0, t0);
        const Entity before = all[man];
        w.debug_run_ticks(1);
        const auto* q = w.orders().queue(man);
        const goc::core::Order* o = q && q->has_current() ? q->current() : nullptr;
        if (!o || o->kind != goc::core::OrderKind::Kidnap) break;
        int c1 = 0;
        std::uint32_t t1 = 0;
        const bool on1 = w.orders().stop12_of(man, c1, t1);
        if (on1 && !seen) {
            seen = true;
            first = c1;
            EXPECT_EQ(t1, vic1);
        }
        if (popped) {   // the next person update after the pop: phase 8's own code runs
            if (o->phase() != 8) {
                after_pop_phase8 = true;
                break;
            }
            if (++post_pop > 2) break;
            continue;
        }
        if (!on0) continue;
        if (!on1 && c0 <= 0) {   // the pop update
            popped = true;
            EXPECT_EQ(static_cast<int>(all[man].frame), 0);
            EXPECT_EQ(static_cast<int>(all[man].action), 2);
            EXPECT_EQ(o->phase(), 8);
            continue;
        }
        if (!on1 || all[man].fine_col != before.fine_col || all[man].fine_row != before.fine_row)
            continue;   // the run to his spot is still on (the Stop is under it)
        if (c1 == c0) continue;   // not his person update
        ++updates;
        if (speed == 0) speed = c0 - c1;
        if (c0 - c1 != speed) ++count_bad;
        if (before.frame == 0) {
            ++loops;
            const Entity& v = all[vic];
            const int dx = (static_cast<int>(v.fine_col) - before.fine_col) * 96 + v.sub_x - before.sub_x;
            const int dy = (static_cast<int>(v.fine_row) - before.fine_row) * 96 + v.sub_y - before.sub_y;
            std::uint8_t f = before.facing, flip = 0;
            MovementSystem::face_toward(dx, dy, w.movement().row_facings(before), f, flip);
            if (all[man].facing == f) ++faced_ok;
            const int a = all[man].action;
            if (a != 2 && a != 4 && a != 5) ++act_bad;
            if (a == 4 && (all[man].id & 3u) != 0) ++act_bad;
        }
    }
    std::printf("  captor's Stop: first count %d, updates %d (speed %d), loops %d faced %d, bad acts "
                "%d, bad counts %d, popped %d, phase past 8 after %d\n", first, updates, speed, loops,
                faced_ok, act_bad, count_bad, popped ? 1 : 0, after_pop_phase8 ? 1 : 0);
    EXPECT(seen);
    EXPECT_EQ(first, 80);
    EXPECT(updates > 0);
    EXPECT(loops > 0);
    EXPECT_EQ(faced_ok, loops);
    EXPECT_EQ(act_bad, 0);
    EXPECT_EQ(count_bad, 0);
    EXPECT(popped);
    EXPECT(after_pop_phase8);
}

// ---- Round 10: goal 12's holders' Stops and the civilians' joins (FG.20) -------------

// 0x5D2740 case 0xC on a civilian's join Stop (0x5DD910: Stop(0, 127 + rand(0x2A7) & 0x7F, the
// body) under the walk to a spot off the marker's ring). Standing it, every update drops the
// count by the speed; each loop start (frame 0) faces the body (0x407356 on the Stop's +12) and
// picks action 2 / 4 / 5 by 0x408D96(0x3E8) % 100; at count <= 0 the goal pops: frame 0, his
// +0x68 (the body marker, +0x24 == 3) loses him (vt+4, +0x68 := 0), vt+0x80, and no Stop is left.
GOC_TEST(fightgroup_goal12_civilian_join_stop_faces_the_body_and_pops_5DD910_case_C) {
    Fix f;
    goc::core::DefaultRng rng(11);
    // The civilians lane's join geometry (civilians_r3_walker_joins_body_walks_to_spot_and_stands_5DD910).
    f.at(0).fine_row = 17;
    f.at(1).fine_col = 20;
    f.at(1).fine_row = 21;
    f.at(2).fine_col = 11;
    f.at(2).fine_row = 20;
    f.at(2).sub_x = 48;
    f.at(0).look_tick = 65;
    Cell* bc = f.g.at_mutable(11, 16);
    bc->type = 3;
    bc->shape = 0xFF;
    bc->attr = 0;
    f.mv.set_grid(&f.g);
    f.mv.bind(f.es);
    f.cd.bind(f.es, f.g, f.mv);
    f.mv.body_fall_end(f.es.all_mutable(), 2, true, rng);   // the body marker on the dead man
    EXPECT_EQ(f.at(2).marker1, 1u);
    f.cd.set_act_bit(0, true);   // no act on the way
    f.mv.order_goto(0, 10, 24);
    bool joined = false, standing = false, popped = false;
    int loops = 0, faced_ok = 0, act_bad = 0, count_bad = 0, first = -1, updates = 0;
    for (int i = 0; i < 4000 && !popped; ++i) {
        f.mv.tick(f.es, rng, 1);
        f.cd.tail_acts(f.es, f.mv, rng);
        if (!joined && f.at(0).marker1 != 0) {
            joined = true;
            EXPECT_EQ(f.cd.probe(0).stop12_target1, 3u);   // a3: the body (index + 1)
        }
        if (!joined) continue;
        const auto p0 = f.cd.probe(0);
        const Entity before = f.at(0);
        f.cd.tick(f.es, f.mv, nullptr, rng, 1);
        const auto p1 = f.cd.probe(0);
        if (!standing) {
            if (p1.stop12 && p1.stop >= 0) {
                standing = true;
                first = p1.stop;
                EXPECT_EQ(p1.stop12_target1, 3u);
            }
            continue;
        }
        if (p0.stop <= 0) {   // the pop
            popped = true;
            EXPECT(!p1.stop12);
            EXPECT_EQ(p1.stop, -1);
            EXPECT_EQ(static_cast<int>(f.at(0).frame), 0);
            EXPECT_EQ(f.at(0).marker1, 0u);
            const auto& m = f.mv.records()[0];
            EXPECT(std::find(m.people.begin(), m.people.end(), 1u) == m.people.end());
            break;
        }
        ++updates;
        if (p0.stop - p1.stop != 1 && p1.stop != 0) ++count_bad;
        if (before.frame == 0) {
            ++loops;
            const Entity& b = f.at(2);
            const int dx = (static_cast<int>(b.fine_col) - before.fine_col) * 96 + b.sub_x - before.sub_x;
            const int dy = (static_cast<int>(b.fine_row) - before.fine_row) * 96 + b.sub_y - before.sub_y;
            std::uint8_t fc = before.facing, flip = 0;
            MovementSystem::face_toward(dx, dy, f.mv.row_facings(before), fc, flip);
            if (f.at(0).facing == fc) ++faced_ok;
            const int a = f.at(0).action;
            if (a != 2 && a != 4 && a != 5) ++act_bad;
            if (a == 4 && (f.at(0).id & 3u) != 0) ++act_bad;
        }
    }
    std::printf("  join Stop: first %d, updates %d, loops %d faced %d, bad acts %d, bad counts %d, "
                "popped %d\n", first, updates, loops, faced_ok, act_bad, count_bad, popped ? 1 : 0);
    EXPECT(joined);
    EXPECT(standing);
    EXPECT(first >= 127 && first <= 254);
    EXPECT(loops > 0);
    EXPECT_EQ(faced_ok, loops);
    EXPECT_EQ(act_bad, 0);
    EXPECT_EQ(count_bad, 0);
    EXPECT(popped);
}

// The holders' Stop (OrderSystem::hold_stop12): 0x402DB0(0, 12000, holder) on the held man's
// emptied order (0x4616D0 L56, 0x462DB0 L44, 0x4E13F0 L67 / L115, 0x4D9FB0 L462 / L479). On his
// person updates it is 0x5D2740 case 0xC: the count drops by the speed, each loop start faces
// the holder and picks action 2 / 4 / 5. His order executes nothing under it (its goals were
// emptied: his walk does not run). It goes with the hold: once he is let go the Stop is gone (gapmisc r10: his order is the parked kind 4).
GOC_TEST(fightgroup_goal12_holder_stop_holds_his_order_and_faces_the_holder) {
    auto ow = scene1();
    if (!ow) { std::puts("  (skipped: no install)"); return; }
    World& w = *ow;
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0, civ = 0;
    EXPECT(pick(w, man, civ));
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    std::size_t hold = SIZE_MAX;   // a still holder: a building anchor
    for (std::size_t i = 0; i < all.size() && hold == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Building) hold = i;
    EXPECT(hold != SIZE_MAX);
    if (hold == SIZE_MAX) return;
    const auto h1 = static_cast<std::uint32_t>(hold) + 1;
    int dc = 0;
    for (int d = 8; d >= 3 && dc == 0; --d)
        for (int sgn : {1, -1})
            if (dc == 0 && w.movement().walkable(all[man].fine_col + sgn * d, all[man].fine_row))
                dc = sgn * d;
    EXPECT(dc != 0);
    w.orders().clear(man);
    w.movement().cancel_goto(man);
    goc::core::Order go;
    go.kind = goc::core::OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(all[man].fine_col + dc);
    go.dest_row = all[man].fine_row;
    w.orders().assign(man, go);
    all[man].arrested = true;
    w.orders().hold_stop12(man, h1);
    int c = 0;
    std::uint32_t t = 0;
    EXPECT(w.orders().stop12_hold_of(man));
    EXPECT(w.orders().stop12_of(man, c, t));
    EXPECT_EQ(c, 12000);
    EXPECT_EQ(t, h1);
    const std::uint16_t col0 = all[man].fine_col, row0 = all[man].fine_row;
    int updates = 0, loops = 0, faced_ok = 0, act_bad = 0, count_bad = 0, moved = 0;
    for (int k = 0; k < 400; ++k) {
        int c0 = 0;
        std::uint32_t t0 = 0;
        EXPECT(w.orders().stop12_of(man, c0, t0));
        const Entity before = all[man];
        w.debug_run_ticks(1);
        int c1 = 0;
        std::uint32_t t1 = 0;
        if (!w.orders().stop12_of(man, c1, t1)) { ++count_bad; break; }
        if (all[man].fine_col != col0 || all[man].fine_row != row0) ++moved;
        if (c1 == c0) continue;   // not his person update
        ++updates;
        if (c0 - c1 != 1 && c0 - c1 != 2) ++count_bad;
        if (before.frame == 0) {
            ++loops;
            const Entity& h = all[hold];
            const int dx = (static_cast<int>(h.fine_col) - before.fine_col) * 96 + h.sub_x - before.sub_x;
            const int dy = (static_cast<int>(h.fine_row) - before.fine_row) * 96 + h.sub_y - before.sub_y;
            std::uint8_t fc = before.facing, flip = 0;
            MovementSystem::face_toward(dx, dy, w.movement().row_facings(before), fc, flip);
            if (all[man].facing == fc) ++faced_ok;
            const int a = all[man].action;
            if (a != 2 && a != 4 && a != 5) ++act_bad;
            if (a == 4 && (all[man].id & 3u) != 0) ++act_bad;
        }
    }
    const auto* q = w.orders().queue(man);
    // 0x4616D0 L47: kind zero until the Stop is gone.
    EXPECT(q && q->has_current() && q->current()->kind == goc::core::OrderKind::GoTo);
    std::printf("  holder's Stop: updates %d, loops %d faced %d, bad acts %d, bad counts %d, "
                "moved %d\n", updates, loops, faced_ok, act_bad, count_bad, moved);
    EXPECT(updates >= 150);
    EXPECT(loops > 0);
    EXPECT_EQ(faced_ok, loops);
    EXPECT_EQ(act_bad, 0);
    EXPECT_EQ(count_bad, 0);
    EXPECT_EQ(moved, 0);
    // Let go: the Stop goes with the hold; his old walk is gone with the zeroed kind byte.
    all[man].arrested = false;
    w.debug_run_ticks(2);
    EXPECT(!w.orders().stop12_of(man, c, t));
    q = w.orders().queue(man);
    EXPECT(q && q->current() && q->current()->kind == goc::core::OrderKind::Stand);
    bool left = false;
    for (int k = 0; k < 600 && !left; ++k) {
        w.debug_run_ticks(1);
        left = all[man].fine_col != col0 || all[man].fine_row != row0;
    }
    EXPECT(!left);
}

// The pushes: the Kidnap grab's answer (0x462DB0 for an accountant: Stop(0, 12000, captor)) and the
// arrest's cuff (0x4616D0 for a hood: Stop(0, 12000, the officer)), each on the held man's order.
GOC_TEST(fightgroup_goal12_kidnap_and_arrest_holds_push_the_holders_stop_462DB0_4616D0) {
    {
        auto ow = scene1();
        if (!ow) { std::puts("  (skipped: no install)"); return; }
        World& w = *ow;
        for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
        std::size_t man = 0, civ = 0;
        EXPECT(pick(w, man, civ));
        auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
        std::size_t vic = SIZE_MAX;
        for (std::size_t i = 0; i < all.size() && vic == SIZE_MAX; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
                all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != all[man].gang &&
                !all[i].arrested && !all[i].custody)
                vic = i;
        EXPECT(vic != SIZE_MAX);
        if (vic == SIZE_MAX) return;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].head_index1 == vic + 1 || all[i].head_index1 == man + 1) all[i].head_index1 = 0;
        w.orders().clear(vic);
        all[vic].raw_tag = 26;   // an accountant: 0x462DB0
        all[vic].type_index = 26;
        all[vic].weapon = 0;
        all[vic].identity_known_mask = 0;
        all[vic].squad.clear();
        all[vic].fine_col = all[civ].fine_col;
        all[vic].fine_row = all[civ].fine_row;
        all[vic].sub_x = all[vic].sub_y = 48;
        all[man].identity_known_mask = 0;
        all[man].weapon = 0;
        all[man].head_index1 = 0;
        w.reanchor_systems();
        w.orders().clear(man);
        w.orders().assign(man, person_order(goc::core::OrderKind::Kidnap, w, vic));
        bool seen = false, ran = false;
        for (int t = 0; t < 3000 && !ran; ++t) {
            w.debug_run_ticks(1);
            int c = 0;
            std::uint32_t t1 = 0;
            if (!w.orders().stop12_of(vic, c, t1)) continue;
            if (!seen) {
                seen = true;
                EXPECT(all[vic].arrested);
                EXPECT(w.orders().stop12_hold_of(vic));
                std::printf("  the victim's Stop first seen at %d\n", c);
                EXPECT(c <= 12000 && c >= 11990);
                EXPECT_EQ(t1, static_cast<std::uint32_t>(man) + 1);
            }
            if (c < 12000) ran = true;
        }
        EXPECT(seen);
        EXPECT(ran);
    }
    {
        auto ow = scene1();
        if (!ow) return;
        World& w = *ow;
        for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
        auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
        std::size_t officer = SIZE_MAX, s = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.arrested || e.custody)
                continue;
            if (officer == SIZE_MAX && e.raw_tag == 17) officer = i;
            if (s == SIZE_MAX && e.raw_tag == 29 && e.gang >= 0) s = i;
        }
        EXPECT(officer != SIZE_MAX && s != SIZE_MAX);
        if (officer == SIZE_MAX || s == SIZE_MAX) return;
        w.orders().clear(officer);
        w.orders().clear(s);
        w.movement().cancel_goto(s);
        all[officer].fine_col = all[s].fine_col;
        all[officer].fine_row = all[s].fine_row;
        all[officer].sub_x = all[officer].sub_y = 48;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::ArrestEscort;
        o.target_index1 = static_cast<std::uint32_t>(s) + 1;
        w.orders().assign(officer, o);
        for (int t = 0; t < 12 && !all[s].arrested; ++t) w.debug_run_ticks(1);
        EXPECT(all[s].arrested);
        int c = 0;
        std::uint32_t t1 = 0;
        EXPECT(w.orders().stop12_hold_of(s));
        EXPECT(w.orders().stop12_of(s, c, t1));
        EXPECT_EQ(t1, static_cast<std::uint32_t>(officer) + 1);
        EXPECT(c <= 12000 && c >= 11990);
        for (int t = 0; t < 40; ++t) w.debug_run_ticks(1);
        int c2 = 0;
        if (all[s].arrested && !all[s].custody) {
            EXPECT(w.orders().stop12_of(s, c2, t1));
            EXPECT(c2 < c);
        }
    }
}

// ---- Round 12 (FG.22): 0x4DCC30's held-object arm (+0x68 set) -----------------------------------

namespace {
// A scene1 hood re-made as a class-28 man with no order, no hold and no record.
struct HeldMan {
    std::optional<World> ow;
    std::size_t man = SIZE_MAX, civ = SIZE_MAX;
    EntityStore* es = nullptr;
    goc::core::Msvc1998Rng rng{7};
    bool setup() {
        ow = scene1();
        if (!ow) return false;
        World& w = *ow;
        for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
        if (!pick(w, man, civ)) return false;
        es = &const_cast<EntityStore&>(w.entities());
        auto& all = es->all_mutable();
        Entity& e = all[man];
        e.raw_tag = 28;
        e.type_index = 28;
        e.head_index1 = 0;
        e.arrested = false;
        e.escort_officer = 0;
        e.held_by1 = 0;
        e.marker1 = 0;
        e.week_order_mode = 0;
        w.orders().clear(man);
        w.movement().cancel_goto(man);
        return true;
    }
    std::uint32_t make_record(bool done) {
        World& w = *ow;
        const Entity& e = es->all()[man];
        const std::uint32_t r = w.movement().record_new(MovementSystem::kRecordOrder, e.fine_col,
                                                        e.fine_row, e.sub_x, e.sub_y, rng);
        if (done) w.movement().record_set_done(r);
        return r;
    }
    bool has_order() { return ow->orders().queue(man)->has_current(); }
    bool order_is_home() {
        const auto* q = ow->orders().queue(man);
        return q && q->has_current() &&
               q->current()->kind == goc::core::OrderKind::ReturnToBase;
    }
    void arm() { ow->orders().held_object_4DCC30(man, ow->movement(), *es); }
};
}  // namespace

// the not-held arm: with the record not done nothing; done: his order's goals are emptied
// (+0x150 & 0xC clear) or, with the mode bits set, the order is deleted (+0x54 := 0).
GOC_TEST(fightgroup_4dcc30_held_object_not_held_record_done_flushes_or_deletes_the_order) {
    HeldMan h;
    if (!h.setup()) { std::puts("  (skipped: no install)"); return; }
    World& w = *h.ow;
    auto& e = h.es->all_mutable()[h.man];
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(h.es->all()[h.civ].fine_col);
    o.dest_row = static_cast<std::uint16_t>(h.es->all()[h.civ].fine_row);
    const auto walk = [&]() {
        w.movement().ensure_agent(h.man);
        return w.movement().order_goto(h.man, o.dest_col, o.dest_row);
    };
    w.orders().assign(h.man, o);
    // Not done: nothing.
    e.marker1 = h.make_record(false);
    if (!walk()) { std::puts("  (skipped: no walk)"); return; }
    h.arm();
    EXPECT(w.movement().goto_active(h.man));
    EXPECT(h.has_order());
    // Done, mode 0: the goals go, the order stays.
    w.movement().record_set_done(e.marker1);
    h.arm();
    EXPECT(!w.movement().goto_active(h.man));
    EXPECT(h.has_order());
    EXPECT(!e.arrested);
    // Done, mode != 0: the order is deleted, nothing new.
    e.week_order_mode = 3;
    h.arm();
    EXPECT(!h.has_order());
    // No order: nothing (@0x4DCF2A).
    h.arm();
    EXPECT(!h.has_order());
}

// And the done arm: a held man (bit 0x80) is released when the record is done, or when it
// is not and his holder is not on its list (0x521F30); with no holder, or the holder listed, he
// stays. The release is the no-holder arm's tail with the record's vt+4 (and 0x521E00 when it was
// not done), +0x68 := 0.
GOC_TEST(fightgroup_4dcc30_held_object_held_arm_releases_on_done_or_unlisted_holder) {
    HeldMan h;
    if (!h.setup()) { std::puts("  (skipped: no install)"); return; }
    World& w = *h.ow;
    auto& all = h.es->all_mutable();
    auto& e = all[h.man];
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && other == SIZE_MAX; ++i)
        if (i != h.man && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag != 28)
            other = i;
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    const std::uint32_t holder1 = static_cast<std::uint32_t>(other) + 1;
    const std::uint32_t me1 = static_cast<std::uint32_t>(h.man) + 1;
    const auto held = [&](std::uint32_t rec) {
        e.arrested = true;
        e.escort_officer = holder1;
        e.marker1 = rec;
        w.movement().record_add(rec, me1);
    };
    // No holder: nothing.
    {
        const std::uint32_t r = h.make_record(false);
        held(r);
        e.escort_officer = 0;
        h.arm();
        EXPECT(e.arrested);
        EXPECT_EQ(e.marker1, r);
    }
    // The holder is on the record's list (vt+0x14 true): nothing.
    {
        const std::uint32_t r = h.make_record(false);
        held(r);
        w.movement().record_add(r, holder1);
        h.arm();
        EXPECT(e.arrested);
        EXPECT_EQ(e.marker1, r);
        EXPECT(!w.movement().record_done(r));
    }
    // The holder is not listed: released, the record done and he off its list, +0x68 := 0.
    {
        const std::uint32_t r = h.make_record(false);
        held(r);
        h.arm();
        EXPECT(!e.arrested);
        EXPECT_EQ(e.escort_officer, 0u);
        EXPECT_EQ(e.marker1, 0u);
        EXPECT(w.movement().record_done(r));
        const auto& people = w.movement().records()[r - 1].people;
        EXPECT(std::find(people.begin(), people.end(), me1) == people.end());
        EXPECT(h.order_is_home());
    }
    // The record done (the holder listed or not): released, no change to the record.
    {
        w.orders().clear(h.man);
        const std::uint32_t r = h.make_record(true);
        held(r);
        w.movement().record_add(r, holder1);
        h.arm();
        EXPECT(!e.arrested);
        EXPECT_EQ(e.marker1, 0u);
        const auto& people = w.movement().records()[r - 1].people;
        EXPECT(std::find(people.begin(), people.end(), me1) == people.end());
        EXPECT(std::find(people.begin(), people.end(), holder1) != people.end());
        EXPECT(h.order_is_home());
    }
}

// The cadence: the arm runs on his every 16th person update (0x5D2740), not before, and
// it frees a man held under a record whose list does not name his holder.
GOC_TEST(fightgroup_4dcc30_held_object_arm_runs_at_the_16th_person_update) {
    HeldMan h;
    if (!h.setup()) { std::puts("  (skipped: no install)"); return; }
    World& w = *h.ow;
    auto& all = h.es->all_mutable();
    auto& e = all[h.man];
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && other == SIZE_MAX; ++i)
        if (i != h.man && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag != 28 && all[i].gang != e.gang)
            other = i;
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    const std::uint32_t r = h.make_record(false);
    e.arrested = true;
    e.held_by1 = static_cast<std::uint32_t>(other) + 1;   // the raid detail's +0xA4
    e.marker1 = r;
    w.movement().record_add(r, static_cast<std::uint32_t>(h.man) + 1);
    int freed_after = -1, freed_44 = -1;
    // Carry r12 re-stage: an even +0x44 phase (a head steps it twice per update: 0x6F22D0 case 1 /
    // 0xC then LABEL_964 -> 0x5D2740 L505); retail's phase is a random byte.
    e.look_tick = static_cast<std::uint8_t>(e.look_tick & ~1u);
    for (int k = 1; k <= 48 && freed_after < 0; ++k) {
        w.debug_run_ticks(1);
        if (!e.arrested) {
            freed_after = k;
            freed_44 = fg_plus44(e);
        }
    }
    std::printf("  held under an unlisted holder: freed after %d ticks (+0x44 %d)\n", freed_after,
                freed_44);
    EXPECT(freed_after >= 1 && freed_after <= 32);
    EXPECT_EQ(freed_44 & 0xF, 0);
    EXPECT(w.movement().record_done(r));
    EXPECT_EQ(e.marker1, 0u);
}

GOC_TEST(fixes_custody_records_and_contest) {
    FgCustody lt, command;
    const int r = fg_custody(28, 0, lt, true, false, true);
    if (r == -2) return;
    EXPECT_EQ(r, 0);
    EXPECT(lt.victim_held && lt.reset_held);
    EXPECT_EQ(lt.reset_records, 1);
    EXPECT(lt.reset_escort != 0);
    EXPECT(lt.freed_after < 0);
    EXPECT_EQ(fg_custody(30, 0, command, false, false, true), 0);
    EXPECT(command.victim_held);
    EXPECT_EQ(command.records_victim, 1);
    FgHood strong;
    EXPECT_EQ(fg_hood(1, 0, 255, 0, strong, false, 8, true), 0);
    EXPECT(strong.hood_seized);
    EXPECT(strong.phase != 3);
    EXPECT(!strong.hood_held);
}
