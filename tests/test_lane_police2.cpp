// Lane police2 (1.4),
//  (POLICE2).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/police/police_squad.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/setup_cover.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
using namespace goc::core;

bool p2_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> p2_scene(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / name, std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t p2_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

const Order* p2_find_order(const World& w, std::size_t who, OrderKind k) {
    const OrderQueue* q = const_cast<World&>(w).orders().queue(who);
    if (!q) return nullptr;
    if (q->current() && q->current()->kind == k) return q->current();
    for (const Order& o : q->pending())
        if (o.kind == k) return &o;
    return nullptr;
}

}  // namespace

// (a): the kind-41 bribe of the mayor heads for the class-0x20 person's +0x3E / +0x3F
// (0x75F940 phase 0 @0x75F9C3-@0x75F9DE): the scenario's org person (0x44C4B0), and after an
// election the winner's, whom 0x5A18C0 copies whole (0x4BD310).
GOC_TEST(police2_mayor_bribe_heads_for_the_mayor_persons_home) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = p2_human(*w);
    const std::uint32_t law1 = w->gangs()[g].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    const auto& mp = w->scenario_extras().mayor_person;
    EXPECT(mp.has_value());
    if (!mp) return;
    const World::OfficialPost post = w->official_post(World::kOfficialMayor);
    std::printf("  mayor person home (%u,%u), City Hall post (%d,%d)\n", mp->home_col,
                mp->home_row, post.col, post.row);
    const_cast<std::vector<GangDef>&>(w->gangs())[g].cash = 10000000;
    EXPECT(w->bribe_official(g, World::BribeTarget::Mayor));
    const Order* o = p2_find_order(*w, law1 - 1, OrderKind::BribeOfficial);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT_EQ(static_cast<int>(o->dest_col), static_cast<int>(mp->home_col));
    EXPECT_EQ(static_cast<int>(o->dest_row), static_cast<int>(mp->home_row));
    // A seated winner: his home.
    auto& all = w->entities_mutable().all_mutable();
    std::size_t judge = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && judge == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21) judge = i;
    EXPECT(judge != SIZE_MAX);
    if (judge == SIZE_MAX) return;
    all[judge].home_col = 7;
    all[judge].home_row = 9;
    w->politics().mayor_org = true;
    w->politics().mayor_person_index1 = static_cast<std::uint32_t>(judge) + 1;
    int hc = -1, hr = -1;
    w->mayor_home(hc, hr);
    EXPECT_EQ(hc, 7);
    EXPECT_EQ(hr, 9);
    w->orders().clear(law1 - 1);
    EXPECT(w->bribe_official(g, World::BribeTarget::Mayor));
    o = p2_find_order(*w, law1 - 1, OrderKind::BribeOfficial);
    EXPECT(o != nullptr);
    if (o) {
        EXPECT_EQ(static_cast<int>(o->dest_col), 7);
        EXPECT_EQ(static_cast<int>(o->dest_row), 9);
    }
}

// (b): the lawyer's travel takes his own car slot +0xEC (0x75EC00 -> 0x75ED20), the
// last car given (0x531CF0 overwrites the slot), wherever it stands: no fetch radius.
GOC_TEST(police2_lawyer_drives_his_own_car_from_afar) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = p2_human(*w);
    const std::uint32_t law1 = w->gangs()[g].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    auto& all = w->entities_mutable().all_mutable();
    auto& mv = w->movement();
    std::vector<std::size_t> cars;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Vehicle && all[i].alive && all[i].gang == static_cast<int>(g))
            cars.push_back(i);
    if (cars.empty()) { std::printf("  (skipped: no gang car)\n"); return; }
    Entity& law = all[law1 - 1];
    if (!mv.walkable(law.fine_col, law.fine_row)) {
        bool moved = false;
        for (int r = 1; r < 6 && !moved; ++r)
            for (int dy = -r; dy <= r && !moved; ++dy)
                for (int dx = -r; dx <= r && !moved; ++dx)
                    if (mv.walkable(law.fine_col + dx, law.fine_row + dy)) {
                        law.fine_col = static_cast<std::uint16_t>(law.fine_col + dx);
                        law.fine_row = static_cast<std::uint16_t>(law.fine_row + dy);
                        moved = true;
                    }
    }
    // Park the car on a reachable street cell more than 45 cells (the team pick's radius) from him.
    const int fw = static_cast<int>(w->grid()->fine_width());
    const int fh = static_cast<int>(w->grid()->fine_height());
    int cc = -1, cr = -1;
    for (int y = 0; y < fh && cc < 0; y += 3)
        for (int x = 0; x < fw && cc < 0; x += 3) {
            if (std::max(std::abs(x - law.fine_col), std::abs(y - law.fine_row)) < 60) continue;
            if (!mv.walkable(x, y) || !mv.reachable(law.fine_col, law.fine_row, x, y)) continue;
            cc = x;
            cr = y;
        }
    EXPECT(cc >= 0);
    if (cc < 0) return;
    Entity& car = all[cars[0]];
    car.fine_col = static_cast<std::uint16_t>(cc);
    car.fine_row = static_cast<std::uint16_t>(cr);
    car.car_holder1 = law1;
    car.driver_index1 = 0;
    std::uint32_t top = 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle) top = std::max(top, e.car_seq);
    car.car_seq = top + 1;
    // The dest: across the map from the car.
    const int dc = cc > fw / 2 ? 5 : fw - 5, dr = cr > fh / 2 ? 5 : fh - 5;
    // The team pick (0x4BFE00's stand-in) finds nothing within its radius.
    EXPECT(!w->driving().maybe_start_journey(w->entities_mutable(), law1 - 1,
                                             static_cast<std::uint16_t>(dc),
                                             static_cast<std::uint16_t>(dr), mv));
    EXPECT(w->driving().maybe_start_own_car_journey(w->entities_mutable(), law1 - 1,
                                                    static_cast<std::uint16_t>(dc),
                                                    static_cast<std::uint16_t>(dr), mv));
    EXPECT_EQ(all[law1 - 1].vehicle_index1, static_cast<std::uint32_t>(cars[0]) + 1);
}

// 0x5BB630's eleven planes and states from the member rows' booked orders,
// then 0x688BA0's footprints; Kidnap / Assault / Kill with no dest stay dim; the lawyer's own
// list is not a member row.
GOC_TEST(police2_employ_police_types_follow_the_booked_crimes) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = p2_human(*w);
    const auto& gd = w->gangs()[g];
    const auto& all = w->entities().all();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == static_cast<int>(g) &&
            all[i].raw_tag == 31)
            lt = i;
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX || gd.attorney_index1 == 0) return;
    const int fw = static_cast<int>(w->grid()->fine_width());
    // A street cell (type 0): its footprint is itself.
    int sc = -1, sr = -1;
    for (int r = 0; r < static_cast<int>(w->grid()->fine_height()) && sc < 0; ++r)
        for (int c = 0; c < fw && sc < 0; ++c) {
            const Cell* cl = w->grid()->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            if (cl && cl->type == 0 && c > 20 && r > 20) { sc = c; sr = r; }
        }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    Order raid;
    raid.kind = OrderKind::Raid;
    raid.dest_col = static_cast<std::uint16_t>(sc);
    raid.dest_row = static_cast<std::uint16_t>(sr);
    raid.crew = 1;
    w->plan_append(g, lt, raid);
    Order kid;   // no dest: dim
    kid.kind = OrderKind::Kidnap;
    kid.crew = 1;
    w->plan_append(g, lt, kid);
    Order amb;   // a block bitmap: the inner 3x3 of the block
    amb.kind = OrderKind::Ambush;
    amb.crew = 1;
    amb.area.resize(static_cast<std::uint16_t>(w->grid()->width()),
                    static_cast<std::uint16_t>(w->grid()->height()));
    amb.area.set(2, 3);
    w->plan_append(g, lt, amb);
    Order torch = raid;   // on the lawyer: not a member row
    torch.kind = OrderKind::TorchBusiness;
    w->plan_append(g, gd.attorney_index1 - 1, torch);
    const goc::game::EmployPoliceTypes ep = goc::game::employ_police_types(*w, g);
    EXPECT(ep.live[4]);
    EXPECT(!ep.live[3]);
    EXPECT(ep.live[5]);
    EXPECT(!ep.live[10]);
    for (int t : {0, 1, 2, 6, 7, 8, 9}) EXPECT(!ep.live[static_cast<std::size_t>(t)]);
    const auto at = [&](int t, int c, int r) {
        return ep.plane[static_cast<std::size_t>(t)][static_cast<std::size_t>(r) * fw + c] != 0;
    };
    EXPECT(at(4, sc, sr));
    EXPECT(!at(4, sc + 1, sr));
    EXPECT(at(5, 11, 16));
    EXPECT(at(5, 13, 18));
    EXPECT(!at(5, 10, 15));
    EXPECT(!at(5, 14, 19));
}

// 0x74A090 accepted drops the squad head's +0xC0 crime only when one of its
// suspects is of the lawyer's gang (0x724D50): state 3, +0x28 := 1.
GOC_TEST(police2_employ_police_consent_drops_the_squads_crime) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = p2_human(*w);
    const std::uint32_t law1 = w->gangs()[g].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    auto& ents = w->entities_mutable();
    auto& all = ents.all_mutable();
    std::vector<std::size_t> cops;
    std::size_t mine = SIZE_MAX, rival = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 17 && e.squad_index1 == 0 && cops.size() < 2) cops.push_back(i);
        if (e.raw_tag == 29 && e.gang == static_cast<int>(g) && mine == SIZE_MAX) mine = i;
        if (e.raw_tag == 29 && e.gang >= 0 && e.gang != static_cast<int>(g) && rival == SIZE_MAX)
            rival = i;
    }
    if (cops.size() < 2 || mine == SIZE_MAX || rival == SIZE_MAX) {
        std::printf("  (skipped: no cast)\n");
        return;
    }
    auto& sq = w->police_squads();
    sq.pool().push_back(static_cast<std::uint32_t>(cops[0]) + 1);
    sq.pool().push_back(static_cast<std::uint32_t>(cops[1]) + 1);
    EXPECT(promote_to_squad_head(ents, sq, cops[0], SquadList::Investigation));
    EXPECT(squad_add_member(ents, sq, cops[0], cops[1]));
    DefaultRng rng(7);
    const std::uint32_t c_rival = w->justice().file_crime(
        0x1A, ents, rival, 0, all[rival].fine_col, all[rival].fine_row, w->grid(), rng);
    const std::uint32_t c_mine = w->justice().file_crime(
        0x1A, ents, mine, 0, all[mine].fine_col, all[mine].fine_row, w->grid(), rng);
    EXPECT(c_rival != 0 && c_mine != 0);
    PoliceSquad* q = sq.find(static_cast<std::uint32_t>(cops[0]) + 1);
    EXPECT(q != nullptr);
    if (!q) return;
    const auto state_of = [&](std::uint32_t serial) {
        for (const CrimeEvent& c : w->justice().crimes())
            if (c.serial == serial) return static_cast<int>(c.state);
        return -1;
    };
    q->crime_serial = c_rival;
    const int before = state_of(c_rival);
    w->employ_police_drop(law1 - 1, cops[0]);
    EXPECT_EQ(state_of(c_rival), before);   // no suspect of g: kept
    q->crime_serial = c_mine;
    w->employ_police_drop(law1 - 1, cops[0]);
    EXPECT_EQ(state_of(c_mine), static_cast<int>(CrimeState::Dropped));
    for (const CrimeEvent& c : w->justice().crimes())
        if (c.serial == c_mine) EXPECT_EQ(c.grace, 1);
}

// ---- Round 2 ------------------------------------------------------------------------------

namespace {

// A sim stream that counts its draws.
struct P2CountRng final : goc::core::IRng {
    DefaultRng inner{11};
    int draws = 0;
    std::uint32_t next_u32() override {
        ++draws;
        return inner.next_u32();
    }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

bool p2_pavement_spot(const goc::core::CityGrid& g, int c, int r) {
    if (c < 0 || r < 0) return false;
    const Cell* cl = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    return cl != nullptr && cl->type == 0 && cl->shape <= 0x36u && (cl->attr & 1u) != 0;
}

}  // namespace

// (round 2): the election's new org copies the winner's name bytes +0x3C / +0x3D and
// the +0x28 gender / ethnic bits (0x5A18C0), so the mayor's name is the winner's.
GOC_TEST(police2_new_mayor_takes_the_winners_name) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t a1 = w->debug_mint_official(false);
    const std::uint32_t j = w->debug_mint_official(false);
    EXPECT(a1 != 0 && j != 0);
    if (!a1 || !j) return;
    Entity& e = w->entities_mutable().all_mutable()[j - 1];
    e.ethnic = 3;
    e.first_name = 17;
    e.second_name = 29;
    e.gender = 2;
    auto& p = w->politics();
    p.principal_a_index1 = a1;
    p.principal_b_index1 = j;
    p.principal_a_is_mayor = false;
    p.race_extras.fill(-1);
    p.tallies.fill(0);
    p.tallies[1] = 60;
    p.race_phase = 6;
    w->debug_election_resolve();
    EXPECT_EQ(p.mayor_person_index1, j);
    const World::OfficialPerson m = w->official_person(World::kOfficialMayor);
    EXPECT_EQ(static_cast<int>(m.ethnic), 3);
    EXPECT_EQ(static_cast<int>(m.first), 17);
    EXPECT_EQ(static_cast<int>(m.second), 29);
    EXPECT_EQ(static_cast<int>(m.female), 1);
}

// (round 2): the spiral the lawyer seeds at the officer. 0x60BE40 draws once
// (0x27C); 0x608B00 moves a Pos off a building onto the nearest 0x609060 cell (sub 48 / 48 kept
// when that quadrant is walkable); each 0x60BAB0 point is a street cell of shape <= 0x36 with the
// pavement bit, at most a few cells from the seed.
GOC_TEST(police2_employ_police_spiral_points_are_pavement_round_the_officer) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    const goc::core::CityGrid& g = *w->grid();
    auto& mv = w->movement();
    // A building cell with a street within 3 cells.
    int bc = -1, br = -1;
    for (int y = 10; y < static_cast<int>(g.fine_height()) - 10 && bc < 0; ++y)
        for (int x = 10; x < static_cast<int>(g.fine_width()) - 10 && bc < 0; ++x) {
            const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type < 1 || c->type > 11) continue;
            bool near = false;
            for (int d = -3; d <= 3 && !near; ++d)
                near = p2_pavement_spot(g, x + d, y) || p2_pavement_spot(g, x, y + d);
            if (near) { bc = x; br = y; }
        }
    EXPECT(bc >= 0);
    if (bc < 0) return;
    P2CountRng rng;
    MovementSystem::SpotRing ring;
    MovementSystem::spiral_seed(ring, bc, br, 48, 48, rng);
    EXPECT_EQ(rng.draws, 1);
    EXPECT_EQ(ring.side, 0);
    EXPECT_EQ(ring.axis, 0);
    mv.spot_ring_snap(ring, rng);
    const Cell* sc = g.at(static_cast<std::uint32_t>(ring.col), static_cast<std::uint32_t>(ring.row));
    EXPECT(sc != nullptr && sc->type == 0 && (sc->attr & 1u) != 0 && sc->shape != 54);
    EXPECT(std::max(std::abs(ring.col - bc), std::abs(ring.row - br)) <= 3);
    int last_c = -1, last_r = -1, last_x = -1, last_y = -1;
    for (int k = 0; k < 6; ++k) {
        int c = 0, r = 0, sx = 0, sy = 0;
        const int before = rng.draws;
        mv.spot_ring_next(ring, rng, c, r, sx, sy);
        EXPECT_EQ(rng.draws - before, 2);   // 0x27A, 0x27B
        EXPECT(p2_pavement_spot(g, c, r));
        EXPECT(sx >= 0 && sx < 96 && sy >= 0 && sy < 96);
        EXPECT(std::max(std::abs(c - bc), std::abs(r - br)) <= 6);
        EXPECT(!(c == last_c && r == last_r && sx == last_x && sy == last_y));
        last_c = c; last_r = r; last_x = sx; last_y = sy;
    }
}

// (round 2): the consent 0x74A090 gives the squad head and each of its +0x98
// men 0x407068 (to his spiral point) over 0x402DB0(0, 12000, lawyer) over 0x407068 (back to where he
// stood), on top of his own order; the timed wait runs down by the speed step and pops.
// 0x74A090: walking back uncovers an already-issued walk.
// A new goto to the same site would discard the partly consumed lane.
GOC_TEST(ext5_employ_return_restores_mid_lane_after_save) {
    if (!p2_install()) { std::puts("  (skipped: no install)"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    const auto& all = w->entities().all();
    std::size_t i = 0;
    while (i < all.size() && (all[i].raw_tag != 18 || !all[i].on_map() || !all[i].alive)) ++i;
    EXPECT(i < all.size());
    if (i == all.size()) return;
    auto& os = w->orders();
    os.clear(i);
    w->movement().ensure_agent(i);
    auto parked = std::make_shared<InterruptedWalk>();
    parked->leg_active = true;
    parked->chase_col = parked->chase_row = 0xFFFF;
    auto& walk = parked->walk;
    walk.directed = true;
    walk.dest_col = all[i].fine_col;
    walk.dest_row = all[i].fine_row;
    walk.dest_sx = 72;
    walk.dest_sy = 48;
    walk.lane.push_back({48, 48, 0, 1});
    walk.lane.push_back({72, 48, 1, 0});
    walk.lane_at = 1;
    Order wait;
    wait.kind = OrderKind::Stand;
    wait.flags = kOrderAutoIssued;
    wait.money = 1;
    os.assign(i, wait);
    Order host;
    host.kind = OrderKind::GoTo;
    host.flags = kOrderAutoIssued;
    host.dest_col = walk.dest_col;
    host.dest_row = walk.dest_row;
    host.dest_sub_x = walk.dest_sx;
    host.interrupted = parked;
    os.assign(i, host);
    const char* file = "ext5_parked_walk.gocs";
    const bool saved = save_world_state(*w, "Scene1", file);
    EXPECT(saved);
    if (!saved) return;
    auto loaded = p2_scene("Scene1.dat");
    const bool ok = loaded && load_world_state(*loaded, "Scene1", file);
    std::remove(file);
    EXPECT(ok);
    if (!ok) return;
    const auto* q = loaded->orders().queue(i);
    EXPECT(q && q->pending_count() == 1u && q->pending().front().interrupted);
    if (!q || !q->pending_count() || !q->pending().front().interrupted) return;
    const auto& before = q->pending().front().interrupted->walk;
    EXPECT_EQ(before.lane_at, 1u);
    EXPECT_EQ(before.lane.size(), 2u);
    Msvc1998Rng rng;
    loaded->orders().step_person(i, loaded->movement(), loaded->entities_mutable(), rng);
    q = loaded->orders().queue(i);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::GoTo && !q->current()->interrupted);
    EXPECT(loaded->movement().goto_active(i));
    const auto lane = loaded->movement().lane_of(i);
    EXPECT_EQ(lane.size(), 2u);
    if (lane.size() == 2u) EXPECT_EQ(lane.back().sx, 72);
    OrderQueue cleared;
    host.flags |= kOrderReport;
    cleared.assign(host);
    cleared.suspend_current();
    EXPECT(!cleared.pending().empty() && !cleared.pending().front().interrupted);
}

GOC_TEST(police2_employ_police_squad_stands_beside_the_lawyer) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_ticks(600);   // the beats leave their stations
    auto& ents = w->entities_mutable();
    const goc::core::CityGrid& grid = *w->grid();
    int g = -1;
    for (std::size_t k = 0; k < w->gangs().size() && k < 4; ++k)
        if (w->gangs()[k].active && !w->gangs()[k].human) {
            g = static_cast<int>(k);
            break;
        }
    std::size_t head = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size() && head == SIZE_MAX; ++i) {
        const Entity& p = ents.all()[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.raw_tag != 18) continue;
        const Cell* c = grid.at(p.fine_col, p.fine_row);
        if (c != nullptr && c->type == 0) head = i;
    }
    if (head == SIZE_MAX || g < 0) { std::printf("  (skipped: no squad head)\n"); return; }
    // Give the head a member (a free constable) so the +0x98 walk is exercised.
    auto& sq = w->police_squads();
    std::size_t mem = SIZE_MAX;
    if (PoliceSquad* q = sq.find(static_cast<std::uint32_t>(head) + 1); q && q->members.empty()) {
        for (std::size_t i = 0; i < ents.all().size() && mem == SIZE_MAX; ++i) {
            const Entity& p = ents.all()[i];
            if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 17 &&
                p.squad_index1 == 0 && i != head)
                mem = i;
        }
        if (mem != SIZE_MAX) {
            sq.pool().push_back(static_cast<std::uint32_t>(mem) + 1);
            if (!squad_add_member(ents, sq, head, mem)) mem = SIZE_MAX;
        }
    } else if (q && !q->members.empty()) {
        mem = q->members.front() - 1;
    }
    Entity law;
    law.id = 0xEE600000u + static_cast<std::uint32_t>(ents.size());
    law.kind = EntityKind::Person;
    law.raw_tag = 27;
    law.source_section = 0xFF;
    law.gang = g;
    law.loyalty = 200;
    law.fine_col = ents.all()[head].fine_col;
    law.fine_row = ents.all()[head].fine_row;
    ents.add(law);
    const std::size_t li = ents.size() - 1;
    w->orders().bind(ents, true);
    auto& all = ents.all_mutable();
    const auto G = static_cast<std::size_t>(g);
    for (Entity& p : all)
        if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
            p.attitude_hostility[G] = 128;
            p.attitude_fear[G] = 128;
        }
    w->movement().set_pinned(head, true);   // the lawyer's own cell holds him: the first search
    Order o;
    o.kind = OrderKind::EmployPolice;
    o.area.resize(static_cast<std::uint16_t>(grid.width()), static_cast<std::uint16_t>(grid.height()));
    o.area.set(all[li].fine_col / 5, all[li].fine_row / 5);
    w->orders().clear(li);
    w->orders().assign(li, o);
    const int hc = all[head].fine_col, hr = all[head].fine_row;
    bool consented = false;
    for (int t = 0; t < 3000 && !consented; ++t) {
        w->debug_run_ticks(1);
        const OrderQueue* lq = w->orders().queue(li);
        consented = lq && lq->has_current() && lq->current()->phase() == 1;
    }
    EXPECT(consented);
    if (!consented) return;
    w->movement().set_pinned(head, false);
    const auto check_stand = [&](std::size_t man, int oc, int orow) {
        const OrderQueue* q = w->orders().queue(man);
        EXPECT(q != nullptr && q->has_current());
        if (!q || !q->has_current()) return;
        const Order* cur = q->current();
        EXPECT(cur->kind == OrderKind::GoTo);
        EXPECT(p2_pavement_spot(grid, cur->dest_col, cur->dest_row));
        EXPECT(q->pending().size() >= 2u);
        if (q->pending().size() < 2u) return;
        const Order& st = q->pending()[0];
        EXPECT(st.kind == OrderKind::Stand);
        EXPECT_EQ(st.money, 12000);
        EXPECT_EQ(st.target_index1, static_cast<std::uint32_t>(li) + 1);
        if (q->pending_count() > 2u) EXPECT(q->pending()[2].interrupted != nullptr);
        const Order& bk = q->pending()[1];
        EXPECT(bk.kind == OrderKind::GoTo);
        EXPECT_EQ(static_cast<int>(bk.dest_col), oc);
        EXPECT_EQ(static_cast<int>(bk.dest_row), orow);
    };
    check_stand(head, hc, hr);
    if (mem != SIZE_MAX) check_stand(mem, all[mem].fine_col, all[mem].fine_row);
    // The walk ends and the timer runs down by the speed step.
    int t = 0;
    for (; t < 4000; ++t) {
        const OrderQueue* q = w->orders().queue(head);
        if (q && q->has_current() && q->current()->kind == OrderKind::Stand) break;
        w->debug_run_ticks(1);
    }
    const OrderQueue* hq = w->orders().queue(head);
    EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::Stand);
    if (!hq || !hq->has_current() || hq->current()->kind != OrderKind::Stand) return;
    // Lane squads r17 re-pin (0x74A090 L72 / L100): the wait is goal 12 (Slot::stop12, case 0xC),
    // so the count runs in the slot (the Stand's money is its push value, then 0), not in the order.
    w->debug_run_ticks(2);
    int m0 = 0;
    std::uint32_t tg0 = 0;
    EXPECT(w->orders().stop12_of(head, m0, tg0));
    EXPECT_EQ(tg0, static_cast<std::uint32_t>(li) + 1);
    w->debug_run_ticks(50);
    hq = w->orders().queue(head);
    EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::Stand);
    int m1 = 0;
    std::uint32_t tg1 = 0;
    EXPECT(w->orders().stop12_of(head, m1, tg1));
    EXPECT(m1 < m0);
    // CHECKS14 GOAL-TIMER-CADENCE: retail runs the goal down once per PERSON update, not per sim
    // tick: 0x5D2740 case 0xC `+8 -= tickScale (city+0x16D8)` is reached from vt+0x4C only
    // (0x6F22D0 case 0xC -> LABEL_964 0x405795 -> 0x460AE0 -> 0x402A4F -> 0x5D26C0 -> 0x5D2740;
    // the constable's 0x516A70 calls 0x402A4F too), and 0x663EF0 calls vt+0x4C only when the
    // heavy flag city+0x86F8 is set (@0x664312-@0x66431A, flipped @0x664CDF / @0x664CEB): every
    // other 30 ms tick. So 50 sim ticks at scale 1 take exactly 25, and the 12000 wait lasts
    // 24000 sim ticks, as in retail.
    EXPECT_EQ(m0 - m1, 25);
    std::printf("  head on his point after %d ticks, wait %d -> %d\n", t, m0, m1);
}

// (round 11): 0x75E0E0 L99 pushes Stop(0, rand(0x1A0) % 160 + 160,
// the officer) under the walk to the lawyer's spiral point: goal 12, so he faces the officer and
// draws at each animation loop (0x5D2740 case 0xC), and the order tick enlists once it pops.
GOC_TEST(fightgroup_goal12_lawyer_employ_police_stop_faces_the_officer_75E0E0) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_ticks(600);   // the beats leave their stations
    auto& ents = w->entities_mutable();
    const goc::core::CityGrid& grid = *w->grid();
    int g = -1;
    for (std::size_t k = 0; k < w->gangs().size() && k < 4; ++k)
        if (w->gangs()[k].active && !w->gangs()[k].human) {
            g = static_cast<int>(k);
            break;
        }
    std::size_t head = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size() && head == SIZE_MAX; ++i) {
        const Entity& p = ents.all()[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.raw_tag != 18) continue;
        const Cell* c = grid.at(p.fine_col, p.fine_row);
        if (c != nullptr && c->type == 0) head = i;
    }
    if (head == SIZE_MAX || g < 0) { std::printf("  (skipped: no squad head)\n"); return; }
    // Give the head a member (a free constable) so the +0x98 walk is exercised.
    auto& sq = w->police_squads();
    std::size_t mem = SIZE_MAX;
    if (PoliceSquad* q = sq.find(static_cast<std::uint32_t>(head) + 1); q && q->members.empty()) {
        for (std::size_t i = 0; i < ents.all().size() && mem == SIZE_MAX; ++i) {
            const Entity& p = ents.all()[i];
            if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 17 &&
                p.squad_index1 == 0 && i != head)
                mem = i;
        }
        if (mem != SIZE_MAX) {
            sq.pool().push_back(static_cast<std::uint32_t>(mem) + 1);
            if (!squad_add_member(ents, sq, head, mem)) mem = SIZE_MAX;
        }
    } else if (q && !q->members.empty()) {
        mem = q->members.front() - 1;
    }
    Entity law;
    law.id = 0xEE600000u + static_cast<std::uint32_t>(ents.size());
    law.kind = EntityKind::Person;
    law.raw_tag = 27;
    law.source_section = 0xFF;
    law.gang = g;
    law.loyalty = 200;
    law.fine_col = ents.all()[head].fine_col;
    law.fine_row = ents.all()[head].fine_row;
    ents.add(law);
    const std::size_t li = ents.size() - 1;
    w->orders().bind(ents, true);
    auto& all = ents.all_mutable();
    const auto G = static_cast<std::size_t>(g);
    for (Entity& p : all)
        if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
            p.attitude_hostility[G] = 128;
            p.attitude_fear[G] = 128;
        }
    w->movement().set_pinned(head, true);   // the lawyer's own cell holds him: the first search
    Order o;
    o.kind = OrderKind::EmployPolice;
    o.area.resize(static_cast<std::uint16_t>(grid.width()), static_cast<std::uint16_t>(grid.height()));
    o.area.set(all[li].fine_col / 5, all[li].fine_row / 5);
    w->orders().clear(li);
    w->orders().assign(li, o);
    bool consented = false;
    for (int t = 0; t < 3000 && !consented; ++t) {
        w->debug_run_ticks(1);
        const OrderQueue* lq = w->orders().queue(li);
        consented = lq && lq->has_current() && lq->current()->phase() == 1;
    }
    EXPECT(consented);
    if (!consented) return;
    w->movement().set_pinned(head, false);
    int c0 = 0;
    std::uint32_t t0 = 0;
    EXPECT(w->orders().stop12_of(li, c0, t0));
    const OrderQueue* lq0 = w->orders().queue(li);
    EXPECT(lq0 && lq0->has_current());
    if (!lq0 || !lq0->has_current()) return;
    EXPECT_EQ(t0, lq0->current()->target_index1);
    EXPECT(c0 >= 160 && c0 <= 319);
    int loops = 0, faced = 0, bad = 0, updates = 0;
    bool popped = false;
    for (int t = 0; t < 12000 && !popped; ++t) {
        int a = 0;
        std::uint32_t b = 0;
        const bool on0 = w->orders().stop12_of(li, a, b);
        const Entity before = all[li];
        const Entity off0 = (b != 0 && b <= all.size()) ? all[b - 1] : Entity{};
        w->debug_run_ticks(1);
        int a1 = 0;
        std::uint32_t b1 = 0;
        const bool on1 = w->orders().stop12_of(li, a1, b1);
        if (on0 && !on1) { popped = true; break; }
        if (!on0 || !on1 || a1 == a) continue;
        ++updates;
        if (before.frame == 0 && before.fine_col == all[li].fine_col &&
            before.fine_row == all[li].fine_row) {
            ++loops;
            const Entity& h = all[b - 1];
            if (h.fine_col == off0.fine_col && h.fine_row == off0.fine_row &&
                h.sub_x == off0.sub_x && h.sub_y == off0.sub_y) {
                const int dx = (static_cast<int>(h.fine_col) - before.fine_col) * 96 + h.sub_x -
                               before.sub_x;
                const int dy = (static_cast<int>(h.fine_row) - before.fine_row) * 96 + h.sub_y -
                               before.sub_y;
                std::uint8_t fc = before.facing, flip = 0;
                goc::core::MovementSystem::face_toward(dx, dy, w->movement().row_facings(before),
                                                       fc, flip);
                if (all[li].facing == fc) ++faced; else ++bad;
            }
            const int act = all[li].action;
            if (act != 2 && act != 4 && act != 5) ++bad;
        }
    }
    std::printf("  lawyer's Stop: updates %d, loops %d, faced %d, bad %d, popped %d\n", updates,
                loops, faced, bad, popped ? 1 : 0);
    EXPECT(popped);
    EXPECT(updates >= 40);
    EXPECT(loops > 0);
    EXPECT_EQ(bad, 0);
}

// (round 2): the seed-20260715 "stuck walk" is a ride. The man boards (his walk leg
// is over, so goto_active is 0) and rides hidden while the car drives (his Pos follows the car's:
// 0x4C3DD0 case 2, reversing); the ride ends and he is set down
// at the car (phase 3).
GOC_TEST(police2_gen_arrest_walk_is_a_ride_that_moves_and_ends) {
    if (!p2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p2_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = p2_human(*w);
    const std::uint32_t law1 = w->gangs()[g].attorney_index1;
    if (law1 == 0) { std::printf("  (skipped: no lawyer)\n"); return; }
    auto& all = w->entities_mutable().all_mutable();
    auto& mv = w->movement();
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Vehicle && all[i].alive && all[i].gang == static_cast<int>(g))
            car = i;
    if (car == SIZE_MAX) { std::printf("  (skipped: no gang car)\n"); return; }
    Entity& law = all[law1 - 1];
    if (!mv.walkable(law.fine_col, law.fine_row)) {
        bool moved = false;
        for (int r = 1; r < 6 && !moved; ++r)
            for (int dy = -r; dy <= r && !moved; ++dy)
                for (int dx = -r; dx <= r && !moved; ++dx)
                    if (mv.walkable(law.fine_col + dx, law.fine_row + dy)) {
                        law.fine_col = static_cast<std::uint16_t>(law.fine_col + dx);
                        law.fine_row = static_cast<std::uint16_t>(law.fine_row + dy);
                        moved = true;
                    }
    }
    // The car on a reachable street cell a few cells away; the dest far across the map.
    int cc = -1, cr = -1;
    for (int r = 2; r < 12 && cc < 0; ++r)
        for (int dy = -r; dy <= r && cc < 0; ++dy)
            for (int dx = -r; dx <= r && cc < 0; ++dx) {
                const int x = law.fine_col + dx, y = law.fine_row + dy;
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (!mv.walkable(x, y) || !mv.reachable(law.fine_col, law.fine_row, x, y)) continue;
                cc = x;
                cr = y;
            }
    EXPECT(cc >= 0);
    if (cc < 0) return;
    Entity& c = all[car];
    c.fine_col = static_cast<std::uint16_t>(cc);
    c.fine_row = static_cast<std::uint16_t>(cr);
    c.car_holder1 = law1;
    c.driver_index1 = 0;
    std::uint32_t top = 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle) top = std::max(top, e.car_seq);
    c.car_seq = top + 1;
    // gaptraffic r20 re-stage: since r19 the lawyer's car (his +0xEC slot, 0x6D7AD0) drives
    // on the mover, so a car set down somewhere new is re-seated there as retail sets a car down:
    // vt+0x3C = 0x614E10 (the seat, its +0x2C bit 7, the mover's slots / vertex / target at the new
    // place). Was: the entity moved alone, its mover state left at the old seat.
    w->traffic_mutable().reseat_gang_car(w->entities_mutable(), car);
    const int fw = static_cast<int>(w->grid()->fine_width());
    const int fh = static_cast<int>(w->grid()->fine_height());
    const int dc = cc > fw / 2 ? 5 : fw - 5, dr = cr > fh / 2 ? 5 : fh - 5;
    w->orders().clear(law1 - 1);
    EXPECT(w->driving().maybe_start_own_car_journey(w->entities_mutable(), law1 - 1,
                                                    static_cast<std::uint16_t>(dc),
                                                    static_cast<std::uint16_t>(dr), mv));
    int boarded_at = -1, ended_at = -1, car_moves = 0, rider_moves = 0;
    int bc = -1, br = -1, lc = c.fine_col, lr = c.fine_row;
    for (int t = 0; t < 40000 && ended_at < 0; ++t) {
        w->debug_run_ticks(1);
        const Entity& p = all[law1 - 1];
        const Entity& v = all[car];
        if (boarded_at < 0 && p.aboard) {
            boarded_at = t;
            bc = p.fine_col;
            br = p.fine_row;
        }
        if (boarded_at >= 0 && p.aboard) {
            if (p.fine_col != bc || p.fine_row != br) ++rider_moves;
            if (v.fine_col != lc || v.fine_row != lr) ++car_moves;
        }
        lc = v.fine_col;
        lr = v.fine_row;
        if (boarded_at >= 0 && !w->driving().riding(law1 - 1)) ended_at = t;
    }
    std::printf("  boarded at %d, ended at %d, car cell moves %d\n", boarded_at, ended_at, car_moves);
    EXPECT(boarded_at >= 0);
    EXPECT(ended_at > boarded_at);
    EXPECT(car_moves > 0);
    EXPECT(rider_moves > 0);   // His Pos goes with the car
    EXPECT(!all[law1 - 1].aboard);
}
