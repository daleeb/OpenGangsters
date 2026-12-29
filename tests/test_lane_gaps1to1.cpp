// Lane gaps1to1 (the 1:1 gaps inventory, "## 1:1 gaps (inventory 2026-12-10)"): retail-rule
// pins for the rows the lane closed.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/fire/fire_system.h"
#include "core/map/gang_host.h"
#include "core/move/civilian_director.h"
#include "core/rng/rng.h"
#include "core/police/justice.h"
#include "core/sim/keeper_record.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/police/witness.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CapturedOrder;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// staging: gang g's armory emptied but for `tommy` / `shotgun` guns, every
// gang person unarmed; returns the persons the 0x6DBFE0 walk lists (armed by a discovery pass
// with no guns: each node takes the pistol fallback, 0x6DCFB2).
std::vector<std::size_t> arm_nodes(World& w, std::size_t g) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    for (int s = 0; s < World::kArmorySlots; ++s) w.debug_set_armory(g, s, 0);
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g)) e.weapon = 0;
    w.debug_arm_dispatched(g, {});
    std::vector<std::size_t> nodes;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang == static_cast<int>(g) &&
            all[i].weapon == 9)
            nodes.push_back(i);
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g)) e.weapon = 0;
    return nodes;
}

bool linked(const Entity& a, std::size_t ai, const Entity& b, std::size_t bi) {
    return a.head_index1 == bi + 1 || b.head_index1 == ai + 1 ||
           a.crew_leader_index1 == bi + 1 || b.crew_leader_index1 == ai + 1;
}

}  // namespace

// 0x6DBFE0 scores each listed man (the +0x88 danger + Firearms +0xB3, +20
// for a lieutenant), sorts the list ASCENDING (0x6DD1E0 with ecx = the pivot) and
// hands the guns out in that order, 10 -> 3 -> 1 -> 2 -> 9 off local copies. So the
// man with the lowest score takes the first gun counted and the next one the second;
// a man's handed order raises his score by its danger (0x494410's switch + 0x567660).
GOC_TEST(gaps1to1_ai_arming_hands_the_guns_out_lowest_score_first) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t g = 1;
    const std::vector<std::size_t> nodes = arm_nodes(*w, g);
    EXPECT(nodes.size() >= 3);
    if (nodes.size() < 3) return;
    // Two listed men with no crew link between them.
    std::size_t x = SIZE_MAX, y = SIZE_MAX;
    for (std::size_t a = 0; a < nodes.size() && x == SIZE_MAX; ++a)
        for (std::size_t b = 0; b < nodes.size(); ++b) {
            if (a == b || linked(all[nodes[a]], nodes[a], all[nodes[b]], nodes[b])) continue;
            x = nodes[a];
            y = nodes[b];
            break;
        }
    EXPECT(x != SIZE_MAX);
    if (x == SIZE_MAX) return;
    for (const std::size_t i : nodes) all[i].firearms = 200;
    all[x].firearms = 0;
    all[y].firearms = 0;
    w->debug_set_armory(g, goc::core::gun_armory_slot(3), 1);   // one tommy gun
    w->debug_set_armory(g, goc::core::gun_armory_slot(2), 1);   // one shotgun
    // y's handed Kill (kind 0x17 +30, then the territory class): his score passes x's.
    CapturedOrder c;
    c.unit_index1 = static_cast<std::uint32_t>(y) + 1;
    c.order.kind = static_cast<OrderKind>(0x17);
    c.order.crew = 1;
    w->debug_arm_dispatched(g, {c});
    EXPECT_EQ(static_cast<int>(all[x].weapon), 3);   // the lowest score: the first gun counted
    EXPECT_EQ(static_cast<int>(all[y].weapon), 2);   // the next: the shotgun
    for (const std::size_t i : nodes)
        if (i != x && i != y) EXPECT_EQ(static_cast<int>(all[i].weapon), 9);   // spent: pistol
    // The gang's dwords are inventory levels: the hand-out moves only its local copies.
    EXPECT_EQ(w->armory(g)[goc::core::gun_armory_slot(3)], 1);
    EXPECT_EQ(w->armory(g)[goc::core::gun_armory_slot(2)], 1);
}

// The walk is the command's lists (+0xFC / +0x11C lieutenants, their +0x114,
// +0x1C0 heads and schedule rows): the command is on none and is not armed, and a
// gang man no list reaches keeps the gun he has (the old recode armed every gang man).
GOC_TEST(gaps1to1_ai_arming_arms_the_listed_men_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t g = 1;
    const std::vector<std::size_t> nodes = arm_nodes(*w, g);
    EXPECT(!nodes.empty());
    const std::uint32_t boss1 = w->designated_boss_index1(g);
    EXPECT(boss1 != 0);
    if (boss1 == 0) return;
    EXPECT(std::find(nodes.begin(), nodes.end(), boss1 - 1) == nodes.end());
    w->debug_arm_dispatched(g, {});
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || all[i].gang != static_cast<int>(g)) continue;
        const bool node = std::find(nodes.begin(), nodes.end(), i) != nodes.end();
        EXPECT_EQ(static_cast<int>(all[i].weapon), node ? 9 : 0);
    }
}

namespace {

// A gang hood on the street and a walking civilian 3..8 cells from him (after 300 ticks).
bool pick_man_and_civilian(World& w, std::size_t& man, std::size_t& civ) {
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
        if (all[p.entity].marker1 != 0 || !all[p.entity].on_map()) continue;
        civ = p.entity;
    }
    if (civ == SIZE_MAX) return false;
    auto& am = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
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

goc::core::CrimeEvent staged_crime(std::uint32_t serial, std::uint8_t owner, std::size_t witness,
                                   std::size_t suspect) {
    goc::core::CrimeEvent c;
    c.serial = serial;
    c.owner = owner;
    c.suspicion = 100;
    c.witnesses = {static_cast<std::uint32_t>(witness) + 1};
    c.suspects = {static_cast<std::uint32_t>(suspect) + 1};
    return c;
}

const goc::core::CrimeEvent* crime_of(const World& w, std::uint32_t serial) {
    for (const goc::core::CrimeEvent& c : w.justice().crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

// Run a taken Bribe on a witness civilian with three crimes listing him
// (police A, police B, F.B.I. C, in docket order); `a_ours` makes A's suspect one of ours.
// Returns false when the scene gives no pair.
bool bribe_witness(bool a_ours, World& w, std::size_t& civ) {
    for (int i = 0; i < 300; ++i) w.debug_run_ticks(1);
    std::size_t man = 0;
    if (!pick_man_and_civilian(w, man, civ)) return false;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const int g = all[man].gang;
    std::size_t rival = SIZE_MAX, mate = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive || all[i].gang < 0) continue;
        if (all[i].gang != g && rival == SIZE_MAX) rival = i;
        if (all[i].gang == g && i != man && mate == SIZE_MAX) mate = i;
    }
    if (rival == SIZE_MAX || mate == SIZE_MAX) return false;
    all[man].intelligence = 250;
    all[man].intimidation = 250;
    all[civ].attitude_hostility[static_cast<std::size_t>(g)] = 40;
    all[civ].attitude_fear[static_cast<std::size_t>(g)] = 255;
    all[civ].case_witness_mark = 1;
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    auto& crimes = w.justice().crimes_mutable();
    crimes.push_back(staged_crime(0x7F000001u, 0, civ, a_ours ? mate : rival));
    crimes.push_back(staged_crime(0x7F000002u, 0, civ, mate));
    crimes.push_back(staged_crime(0x7F000003u, 1, civ, mate));
    goc::core::Order o;
    o.kind = OrderKind::BribePerson;
    o.target_index1 = static_cast<std::uint32_t>(civ) + 1;
    o.target_id = all[civ].id;
    o.money = 10;
    w.orders().clear(man);
    w.orders().assign(man, o);
    for (int t = 0; t < 4000 && w.orders().queue(man)->has_current(); ++t) w.debug_run_ticks(1);
    return (all[civ].bribed_mask & (1u << static_cast<unsigned>(g))) != 0;   // taken
}

}  // namespace

// 0x4DD6A0 case 0x10 (@0x4DD7A8-@0x4DD7F4) strikes a witness off the FIRST
// police-docket crime listing him (0x579470 on city+0x29C; the F.B.I. docket 0x4F8620 only when
// none) and only when that crime has a suspect of the briber's faction (0x724D50); 0x723BB0 cuts
// its value by a fifth and clears his witness mark (0x5DDD50). The other crimes keep him.
GOC_TEST(gaps1to1_bribe_strikes_the_witness_off_the_first_police_crime_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t civ = SIZE_MAX;
    const bool taken = bribe_witness(true, *w, civ);
    EXPECT(taken);
    if (!taken) return;
    const auto* a = crime_of(*w, 0x7F000001u);
    const auto* b = crime_of(*w, 0x7F000002u);
    const auto* c = crime_of(*w, 0x7F000003u);
    EXPECT(a && b && c);
    if (!a || !b || !c) return;
    EXPECT(a->witnesses.empty());
    EXPECT_EQ(a->suspicion, 80);
    EXPECT_EQ(b->witnesses.size(), std::size_t{1});
    EXPECT_EQ(b->suspicion, 100);
    EXPECT_EQ(c->witnesses.size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(w->entities().all()[civ].case_witness_mark), 0);
}

// ... and when that first police crime names no suspect of the briber's faction, nothing is struck
// (a later crime that does is not searched).
GOC_TEST(gaps1to1_bribe_keeps_the_witness_when_the_first_crime_is_not_ours) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t civ = SIZE_MAX;
    const bool taken = bribe_witness(false, *w, civ);
    EXPECT(taken);
    if (!taken) return;
    for (const std::uint32_t serial : {0x7F000001u, 0x7F000002u, 0x7F000003u}) {
        const auto* k = crime_of(*w, serial);
        EXPECT(k != nullptr);
        if (!k) continue;
        EXPECT_EQ(k->witnesses.size(), std::size_t{1});
        EXPECT_EQ(k->suspicion, 100);
    }
    EXPECT_EQ(static_cast<int>(w->entities().all()[civ].case_witness_mark), 1);
}

// The premises damage twin 0x6EE290 maxes the repair pool with
// quote * mm * skill * (rand % 21 + 80) / 63000, the quote 0x403A67 = 0x5271C0(2, illegal type)
// on the premises cell: the type-2 order quote at its land value, floored by the cell's
// vt+0xE0(15) = 0x6ED570 -> 0x527530 (the block's empty-land quote). A molotov with no perp:
// mm 6, skill 32.
GOC_TEST(gaps1to1_premises_damage_pool_takes_the_order_quote_5271c0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid() || !w->economy() || !w->econ_state()) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    goc::core::Cell* prem = nullptr;
    for (auto& c : cells) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.premises && c.premises->ill_type <= 14 && c.premises->ill_type != 2 &&
            c.premises->ill_type != 8 && c.closed_weeks == 0) {
            prem = &c;
            break;
        }
    }
    EXPECT(prem != nullptr);
    if (!prem) return;
    prem->premises->pool = 0;
    const int quote = w->economy()->quote_order_money(
        2, prem->premises->ill_type, prem->land_value,
        w->economy()->quote_empty_land(prem->land_value));
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w->grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w->entities());
    fc.econ = const_cast<goc::data::EconState*>(w->econ_state());
    fc.economy = w->economy();
    fc.justice = &w->justice();
    goc::core::DefaultRng rng(99);
    w->fire().cell_violence_event(fc, prem->fine_col, prem->fine_row, /*molotov*/ 2, 0, rng);
    const auto pool = static_cast<long long>(prem->premises->pool);
    bool fits = false;
    for (int r = 80; r <= 100; ++r)
        if (pool == static_cast<long long>(quote) * 6 * 32 * r / 63000) fits = true;
    std::printf("  ill %u lv %d quote %d pool %lld\n", prem->premises->ill_type,
                prem->land_value, quote, pool);
    EXPECT(quote > 0);
    EXPECT(fits);
}

namespace {

struct DrawCount final : goc::core::IRng {
    goc::core::Msvc1998Rng inner;
    std::uint64_t draws = 0;
    explicit DrawCount(std::uint32_t s) : inner(s) {}
    std::uint32_t next_u32() override {
        ++draws;
        return inner.next_u32();
    }
    void seed(std::uint32_t s) override { inner.seed(s); }
};

}  // namespace

// 0x4E0AB0 sets the new kind-16 order's target to his Pos, moves it
// by 0x60B2D0(the HQ, 15) at most 15 cells toward the HQ, decides the car / walk against that
// point (0x4C5810), then targets the HQ: the trip comes first, the exec's own decision against
// the HQ after it.
GOC_TEST(gaps1to1_rtb_trip_is_the_60b2d0_point_fifteen_cells_toward_the_hq) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t man = SIZE_MAX;
    int hc = -1, hr = -1;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang < 0 ||
            e.gang > 3 || (e.raw_tag != 28 && e.raw_tag != 29))
            continue;
        const auto& gd = w->gangs()[static_cast<std::size_t>(e.gang)];
        if (gd.hq_col < 0) continue;
        const int dx = gd.hq_col - e.fine_col, dy = gd.hq_row - e.fine_row;
        if (dx * dx + dy * dy < 30 * 30) continue;
        man = i;
        hc = gd.hq_col;
        hr = gd.hq_row;
    }
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    EXPECT(goctest::link_test_man(*w, man));
    const int c0 = all[man].fine_col, r0 = all[man].fine_row;
    goc::core::DefaultRng rng(5);
    w->orders().return_to_base(man, w->movement(), w->entities_mutable(), rng);
    const auto* q = w->orders().queue(man);
    EXPECT(q && q->has_current());
    if (!q || !q->has_current()) return;
    const goc::core::Order o = *q->current();   // a copy: the exec clears the trip later
    EXPECT(o.kind == OrderKind::ReturnToBase);
    EXPECT_EQ(static_cast<int>(o.dest_col), hc);   // the target is the HQ
    EXPECT_EQ(static_cast<int>(o.dest_row), hr);
    EXPECT(o.door_col < 0xFFFE);                    // the trip point is held
    if (o.door_col >= 0xFFFE) return;
    const double trip = std::hypot(o.door_col - c0, o.door_row - r0);
    const double left = std::hypot(hc - o.door_col, hr - o.door_row);
    const double whole = std::hypot(hc - c0, hr - r0);
    std::printf("  man (%d,%d) hq (%d,%d) trip (%u,%u): %.1f cells, %.1f left of %.1f\n", c0,
                r0, hc, hr, o.door_col, o.door_row, trip, left, whole);
    EXPECT(trip >= 13.0 && trip <= 17.0);           // 15 cells, the snap 0x608B00 aside
    EXPECT(left <= whole - 12.0);                   // toward the HQ
    // The trip is walked first; once spent the exec takes the HQ.
    for (int t = 0; t < 6000; ++t) {
        w->debug_run_ticks(1);
        const auto* qq = w->orders().queue(man);
        if (!qq || !qq->has_current() || qq->current()->kind != OrderKind::ReturnToBase) break;
        if (qq->current()->door_col == 0xFFFF) {
            std::printf("  trip spent at tick %d at (%u,%u)\n", t, all[man].fine_col,
                        all[man].fine_row);
            EXPECT(std::hypot(all[man].fine_col - o.door_col, all[man].fine_row - o.door_row) <
                   std::hypot(all[man].fine_col - c0, all[man].fine_row - r0) + 3.0);
            return;
        }
    }
    EXPECT(false);   // the trip never ended
}

// Every person's vt+0x80 ends in 0x5D7110's rand(0x296) while his goal list
// holds a goal (0x6F65C0 / 0x519470 test +0x54 first). The record join 0x5DD870 pushes the Stop
// and runs vt+0x80 (@0x5DD8FD), so a hood draws exactly what a civilian draws.
GOC_TEST(gaps1to1_vt80_a_hood_joining_a_record_draws_like_a_civilian) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    for (int i = 0; i < 50; ++i) w->debug_run_ticks(1);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t civ = SIZE_MAX, hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.marker1 != 0) continue;
        if (e.raw_tag == 16 && civ == SIZE_MAX) civ = i;
        if ((e.raw_tag == 28 || e.raw_tag == 29) && e.gang >= 0 && hood == SIZE_MAX) hood = i;
    }
    EXPECT(civ != SIZE_MAX && hood != SIZE_MAX);
    if (civ == SIZE_MAX || hood == SIZE_MAX) return;
    auto& mv = w->movement();
    mv.ensure_agent(civ);
    mv.ensure_agent(hood);
    const int col = all[civ].fine_col, row = all[civ].fine_row;
    goc::core::DefaultRng mk(3);
    const std::uint32_t ra = mv.record_new(goc::core::MovementSystem::kRecordOrder, col, row, 48,
                                           48, mk);
    goc::core::DefaultRng mk2(3);
    const std::uint32_t rb = mv.record_new(goc::core::MovementSystem::kRecordOrder, col, row, 48,
                                           48, mk2);
    DrawCount a(77), b(77);
    mv.record_join_5DD870(all, civ, ra, 0, a);
    mv.record_join_5DD870(all, hood, rb, 0, b);
    std::printf("  civilian %llu draws, hood %llu draws\n",
                static_cast<unsigned long long>(a.draws), static_cast<unsigned long long>(b.draws));
    EXPECT(a.draws >= 1);
    EXPECT_EQ(b.draws, a.draws);
}

// The card's Security (+0x160) is the cell's vt+0xE4 = 0x524720: the persons on
// the cell of its faction (the racket owner, else a gang occupier, else 15: the police classes
// 0x11..0x14 count), at most 15.
GOC_TEST(gaps1to1_security_counts_the_cell_persons_of_its_faction) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    auto& all = w->entities_mutable().all_mutable();
    const auto occupied = [&](const goc::core::Cell& c) {
        for (const Entity& e : all)
            if (e.kind == EntityKind::Person && e.on_map() && e.fine_col == c.fine_col &&
                e.fine_row == c.fine_row)
                return true;
        return false;
    };
    goc::core::Cell* biz = nullptr;
    for (auto& c : cells)
        if (c.type == 3 && !c.premises && c.racket_gang < 0 && c.runner_gang < 0 && !occupied(c)) {
            biz = &c;
            break;
        }
    EXPECT(biz != nullptr);
    if (!biz) return;
    std::vector<std::size_t> cops, men;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        if (e.raw_tag == 17 && cops.size() < 2) cops.push_back(i);
        if ((e.raw_tag == 28 || e.raw_tag == 29) && e.gang == 1 && men.size() < 3) men.push_back(i);
    }
    EXPECT(cops.size() == 2 && men.size() == 3);
    if (cops.size() != 2 || men.size() != 3) return;
    EXPECT_EQ(w->cell_security_524720(biz->fine_col, biz->fine_row), 0);
    for (const std::size_t i : cops) {
        all[i].fine_col = biz->fine_col;
        all[i].fine_row = biz->fine_row;
    }
    for (const std::size_t i : men) {
        all[i].fine_col = biz->fine_col;
        all[i].fine_row = biz->fine_row;
    }
    // No racket, no gang occupier: faction 15, the two constables.
    EXPECT_EQ(w->cell_security_524720(biz->fine_col, biz->fine_row), 2);
    // Gang 1's racket: its three men, not the police.
    biz->racket_gang = 1;
    EXPECT_EQ(w->cell_security_524720(biz->fine_col, biz->fine_row), 3);
    biz->racket_gang = 2;
    EXPECT_EQ(w->cell_security_524720(biz->fine_col, biz->fine_row), 0);
}

// (closed as retail): a death booked on a building prints 0x59A510's
// "%s, killed in the fire %s %s" with L2 = 0x5954E0(cell, 2): the building's vt+0xFC(2) =
// 0x526A40 phrase ("at the ..."), then L1.
GOC_TEST(gaps1to1_deaths_line_prints_the_building_phrase_l2) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    // The Economics rows 0x526A40 reads (the file's own columns), as the app wires them.
    std::ifstream ef(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", std::ios::binary);
    EXPECT(static_cast<bool>(ef));
    if (!ef) return;
    const std::vector<std::uint8_t> eraw{std::istreambuf_iterator<char>(ef),
                                         std::istreambuf_iterator<char>()};
    const auto edec = goc::data::xtx_decode(eraw);
    const auto econ = goc::data::EconomicsTable::parse(std::string(edec.begin(), edec.end()));
    EXPECT(econ.has_value());
    if (!econ) return;
    w->set_economics_table(&*econ);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0 &&
            all[i].raw_tag == 16)
            civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    const goc::core::Cell* site = nullptr;
    for (const auto& c : w->grid()->cells())
        if (c.type >= 1 && c.type <= 10 && c.master_col == 0xFFFF && c.fine_col < 256 &&
            c.fine_row < 256 &&
            !w->news_context_line(c.fine_col, c.fine_row, 2).empty()) {
            site = &c;
            break;
        }
    EXPECT(site != nullptr);
    if (!site) return;
    all[civ].fine_col = site->fine_col;
    all[civ].fine_row = site->fine_row;
    w->debug_kill_person(static_cast<std::uint32_t>(civ) + 1, 1);   // cause 1: the fire
    w->debug_news_at_rollover();
    const auto& lines = w->news_death_lines();
    EXPECT_EQ(lines.size(), std::size_t{2});
    if (lines.size() != 2) return;
    const std::string want = w->news_person_name(static_cast<std::uint32_t>(civ) + 1) +
                             ", killed in the fire " +
                             w->news_context_line(site->fine_col, site->fine_row, 2) + " " +
                             w->news_location_l1(site->fine_col, site->fine_row);
    std::printf("  %s\n", lines[1].c_str());
    EXPECT(lines[1] == want);
}

// staging: a road cell; on it a looker of gang `lg` (class 29) and a group
// of gang `tg`: a head (class 28 / 31) and `men` class-29 men whose +0xBC is the head (every
// other man of that head released). Faces unknown to the looker's gang, so the ring look adds
// no slot of its own. Returns {looker, head, men...} or empty.
namespace {
std::vector<std::size_t> shoot_stage(World& w, int men) {
    auto& all = w.entities_mutable().all_mutable();
    const auto* grid = w.grid();
    if (!grid) return {};
    int lg = -1, tg = -1;
    std::size_t looker = SIZE_MAX, head = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && head == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 28 && e.gang >= 0 &&
            e.crew_leader_index1 == 0)
            head = i, tg = e.gang;
    }
    for (std::size_t i = 0; i < all.size() && looker == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 && e.gang >= 0 &&
            e.gang != tg)
            looker = i, lg = e.gang;
    }
    if (head == SIZE_MAX || looker == SIZE_MAX) return {};
    std::vector<std::size_t> crew;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        if (e.head_index1 == head + 1) e.head_index1 = 0;
        if (static_cast<int>(crew.size()) < men && e.alive && e.raw_tag == 29 && e.gang == tg)
            crew.push_back(i);
    }
    if (static_cast<int>(crew.size()) < men) return {};
    int rc = -1, rr = -1;
    for (std::uint32_t r = 10; r < grid->fine_height() && rc < 0; ++r)
        for (std::uint32_t c = 10; c < grid->fine_width() && rc < 0; ++c)
            if (const auto* cl = grid->at(c, r); cl && cl->type == 0)
                rc = static_cast<int>(c), rr = static_cast<int>(r);
    if (rc < 0) return {};
    std::vector<std::size_t> out{looker, head};
    for (std::size_t m : crew) {
        all[m].head_index1 = static_cast<std::uint32_t>(head) + 1;
        out.push_back(m);
    }
    for (std::size_t i : out) {
        Entity& e = all[i];
        e.fine_col = static_cast<std::uint16_t>(rc);
        e.fine_row = static_cast<std::uint16_t>(rr);
        e.sub_x = 48;
        e.sub_y = 48;
        e.identity_known_mask = 0;
        e.threat_count = 0;
        for (auto& c : e.seen_cooldown) c = 0;
    }
    w.set_relation(static_cast<std::size_t>(lg), static_cast<std::size_t>(tg), -2);   // war
    return out;
}
}  // namespace

// 0x6F76B0(a2) phase A. A class-29 target's group is his +0xBC: the head
// first, then the head's +0x114 men in list order, each that passes the looker's vt+0x44; they
// fill the threat slots (count in two bits), and the a2 = 0 pick then takes the nearest kept
// slot (all at distance 0: the first, the head).
GOC_TEST(gaps1to1_shoot_pick_seeds_the_targets_group_head_first) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::vector<std::size_t> st = shoot_stage(*w, 2);
    EXPECT_EQ(st.size(), std::size_t{4});
    if (st.size() != 4) return;
    const std::size_t looker = st[0], head = st[1], m1 = st[2], m2 = st[3];
    const std::uint32_t got = w->shoot_pick_6F76B0(looker, static_cast<std::uint32_t>(m2) + 1);
    const Entity& l = w->entities().all()[looker];
    std::printf("  slots %u: %u %u %u, pick %u (head %zu)\n", l.threat_count & 3u, l.threat[0],
                l.threat[1], l.threat[2], got, head + 1);
    EXPECT_EQ(static_cast<int>(l.threat_count & 3u), 3);
    EXPECT_EQ(l.threat[0], static_cast<std::uint32_t>(head) + 1);
    EXPECT_EQ(l.threat[1], static_cast<std::uint32_t>(m1) + 1);
    EXPECT_EQ(l.threat[2], static_cast<std::uint32_t>(m2) + 1);
    EXPECT_EQ(got, static_cast<std::uint32_t>(head) + 1);
}

// The slot loop takes four men and the count bits wrap (3 + 1 = 0), as the
// look's own store: a group of four leaves no slot, and the pick finds nobody.
GOC_TEST(gaps1to1_shoot_pick_a_fourth_man_wraps_the_slot_count) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::vector<std::size_t> st = shoot_stage(*w, 3);
    EXPECT_EQ(st.size(), std::size_t{5});
    if (st.size() != 5) return;
    const std::uint32_t got = w->shoot_pick_6F76B0(st[0], static_cast<std::uint32_t>(st[1]) + 1);
    const Entity& l = w->entities().all()[st[0]];
    EXPECT_EQ(static_cast<int>(l.threat_count & 3u), 0);
    EXPECT_EQ(got, 0u);
}

// 0x6F22D0 goal 3 leaves a dead target to the update whose ++(+0x44) is a
// multiple of 8, and then replaces him by 0x404EB2(him), a man of his group: the Shoot order
// stays and its target moves to the head. Before, the goal ended at once.
GOC_TEST(gaps1to1_shoot_goal_replaces_a_dead_target_from_his_group) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::vector<std::size_t> st = shoot_stage(*w, 2);
    EXPECT_EQ(st.size(), std::size_t{4});
    if (st.size() != 4) return;
    const std::size_t looker = st[0], head = st[1], m2 = st[3];
    auto combat = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(combat.has_value());
    if (!combat) return;
    w->set_combat_tables(&*combat);
    auto& all = w->entities_mutable().all_mutable();
    all[looker].weapon = 1;
    all[m2].alive = false;
    goc::core::Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(m2) + 1;
    o.target_id = all[m2].id;
    w->orders().assign(looker, o, false);
    std::uint32_t seen = 0;
    bool ended = false;
    for (int t = 0; t < 40 && seen == 0 && !ended; ++t) {
        w->debug_run_ticks(1);
        const auto* q = w->orders().queue(looker);
        const goc::core::Order* c = q ? q->current() : nullptr;
        if (!c || c->kind != OrderKind::Shoot) ended = true;
        else if (c->target_index1 != static_cast<std::uint32_t>(m2) + 1) seen = c->target_index1;
    }
    std::printf("  target -> %u (head %zu), ended %d\n", seen, head + 1, ended ? 1 : 0);
    EXPECT(!ended);
    EXPECT_EQ(seen, static_cast<std::uint32_t>(head) + 1);
}

// Task 13 Sell Business 0x6918C0. Over the command's +0x1DC (the type-3 / 9
// masters it occupies), a business whose Economics record reads 100 * CityCapacity /
// NumberPresent < 110 is listed; the listed ones whose week's profit (+0x56) is below 0 are
// sold through 0x6D8E60 (the sale value banked, a fresh keeper). A record at 110 or more keeps its
// business off the list; no listed business: the task returns 0.
GOC_TEST(gaps1to1_task13_sells_the_listed_loss_makers_under_110_percent) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    auto& econ = const_cast<goc::data::EconState&>(*w->econ_state());
    auto& all = w->entities_mutable().all_mutable();
    const std::size_t g = 2;
    for (goc::core::Cell& c : grid.cells_mutable())
        if ((c.type == 3 || c.type == 9) && c.runner_gang == static_cast<int>(g))
            goc::core::set_gang_host(grid, c, -1);
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang == static_cast<int>(g))
            hood = i;
    std::vector<goc::core::Cell*> biz;
    for (goc::core::Cell& c : grid.cells_mutable()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.premises ||
            c.runner_gang >= 0 || c.biz_kind >= econ.records.size())
            continue;
        if (!biz.empty() && biz[0]->biz_kind == c.biz_kind) continue;
        if ((c.fine_col % 5u) == 2u && (c.fine_row % 5u) == 2u) continue;
        biz.push_back(&c);
        if (biz.size() == 2) break;
    }
    EXPECT(hood != SIZE_MAX);
    EXPECT_EQ(biz.size(), std::size_t{2});
    if (hood == SIZE_MAX || biz.size() != 2) return;
    for (goc::core::Cell* c : biz) {
        goc::core::set_gang_host(grid, *c, static_cast<int>(g));
        c->runner_entity = static_cast<std::uint32_t>(hood) + 1;
        c->biz_profit = -5;
    }
    auto& ra = econ.records[biz[0]->biz_kind];
    auto& rb = econ.records[biz[1]->biz_kind];
    ra.number_present = 640;
    ra.city_capacity = 698;   // 100 * 698 / 640 = 109: listed
    rb.number_present = 640;
    rb.city_capacity = 704;   // 110: off the list
    const int value = w->sale_value_at(biz[0]->fine_col, biz[0]->fine_row, true);
    const std::int64_t cash0 = w->gangs()[g].cash;
    EXPECT(w->debug_ai_sell_business(g));
    std::printf("  sold (%u,%u) for %d; (%u,%u) kept at 110%%\n", biz[0]->fine_col,
                biz[0]->fine_row, value, biz[1]->fine_col, biz[1]->fine_row);
    EXPECT_EQ(biz[0]->runner_gang, -1);
    EXPECT_EQ(biz[0]->runner_entity, 0u);
    EXPECT_EQ(biz[1]->runner_gang, static_cast<int>(g));
    EXPECT_EQ(w->gangs()[g].cash, cash0 + value);
    // A gang-hosted cell (no posted man: the command occupies it) is listed but 0x6D8E60 refuses
    // it (its occupier is not a class-28 man of the seller); the task still returns 2.
    rb.city_capacity = 600;
    biz[1]->runner_entity = 0;
    EXPECT(w->debug_ai_sell_business(g));
    EXPECT_EQ(biz[1]->runner_gang, static_cast<int>(g));
    biz[1]->runner_entity = static_cast<std::uint32_t>(hood) + 1;
    // Listed but earning: kept, and the task still returns 2.
    ra.city_capacity = 600;
    rb.city_capacity = 600;
    biz[1]->biz_profit = 3;
    EXPECT(w->debug_ai_sell_business(g));
    EXPECT_EQ(biz[1]->runner_gang, static_cast<int>(g));
    // Nothing under 110: 0.
    rb.city_capacity = 900;
    EXPECT(!w->debug_ai_sell_business(g));
}

// orders_police_patrol_beats (lane gaps1to1 r3): the beat Patrol's leg point is 0x4D9280's (thunk
// 0x40617C from the Patrol exec 0x4CEF70 L49): blocks drawn until one of the beat's bits is set,
// then cells inside that block until one is walkable. Every leg the beat man walks ends in a set
// block of his section-15 beat; the exec's old 16-try cap fell back to a cell within
// patrol_radius of the anchor, off the beat.
GOC_TEST(gaps1to1_patrol_beat_legs_end_in_set_blocks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& all = w->entities().all();
    std::size_t sgt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && sgt == SIZE_MAX; ++i) {
        const auto* q = w->orders().queue(i);
        if ((all[i].raw_tag == 17 || all[i].raw_tag == 18) && all[i].patrol_area &&
            !all[i].patrol_area->bits.empty() && q && q->has_current() &&
            q->current()->kind == OrderKind::Patrol)
            sgt = i;
    }
    EXPECT(sgt != SIZE_MAX);
    if (sgt == SIZE_MAX) return;
    int legs = 0, off = 0, last_c = -1, last_r = -1;
    for (int t = 0; t < 3000; ++t) {
        w->debug_run_ticks(1);
        const auto& e = w->entities().all()[sgt];
        const auto* q = w->orders().queue(sgt);
        if (!q || !q->has_current() || q->current()->kind != OrderKind::Patrol) continue;
        const auto wp = w->movement().walk_probe(sgt);
        if (!wp.has_agent || !wp.directed) continue;
        if (wp.dest_col == last_c && wp.dest_row == last_r) continue;
        last_c = wp.dest_col;
        last_r = wp.dest_row;
        ++legs;
        if (!e.patrol_area->has(wp.dest_col / 5, wp.dest_row / 5)) {
            if (off == 0)
                std::printf("  tick %d: leg to (%d,%d), block (%d,%d) not in the beat\n", t + 1,
                            last_c, last_r, last_c / 5, last_r / 5);
            ++off;
        }
    }
    std::printf("  %d legs, %d off the beat\n", legs, off);
    EXPECT(legs > 0);
    EXPECT_EQ(off, 0);
}

namespace {
// staging: a gang man of Scene1 with an agent, standing on a walkable cell,
// with no current order (no executor re-aims his walk), and a building cell within 8 cells whose
// door the scan finds (MovementSystem::door_start).
bool entry_stage(World& w, std::size_t& man, int& bc, int& br) {
    auto& mv = w.movement();
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.gang > 3) continue;
        const auto* q = w.orders().queue(i);
        if (q && q->has_current()) continue;
        if (!mv.walk_probe(i).has_agent || !mv.walkable(e.fine_col, e.fine_row)) continue;
        for (int r = 2; r <= 8; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    const int c = e.fine_col + dx, rr = e.fine_row + dy;
                    if (!mv.building_cell(c, rr) || !mv.door_start(c, rr)) continue;
                    man = i;
                    bc = c;
                    br = rr;
                    // 0x4C3DD0's idle arm (vt+0x4C of class 28 / 31 only; merge 195) sends
                    // an orderless man home and cancels his goto. The staged man is a hood (class 29), whose
                    // vt+0x4C is not 0x4C3DD0, so the test's own goto stands.
                    w.entities_mutable().all_mutable()[i].raw_tag = 29;
                    EXPECT(goctest::link_test_man(w, i));
                    return true;
                }
    }
    return false;
}
}  // namespace

// (stage 1): 0x564060's destination arm: a destination inside a
// building (0x6064C0) is routed to its door point (0x6071E0) and the last goal, 0x565120 from the
// door onto the destination's own Pos6, takes him ONTO the built cell. The recode's walk ended
// on the door point's cell.
GOC_TEST(gaps1to1_entry_walk_ends_on_the_building_cell) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t man = 0;
    int bc = 0, br = 0;
    EXPECT(entry_stage(*w, man, bc, br));
    auto& mv = w->movement();
    EXPECT(mv.order_goto(man, bc, br));
    mv.set_dest_sub(man, 48, 48);
    bool on_street_before = false;
    int t = 0;
    for (; t < 3000 && !mv.goto_done(man); ++t) {
        w->debug_run_ticks(1);
        const Entity& e = w->entities().all()[man];
        if (!mv.building_cell(e.fine_col, e.fine_row)) on_street_before = true;
    }
    const Entity& e = w->entities().all()[man];
    std::printf("  ticks %d: (%d,%d) sub (%d,%d), building (%d,%d)\n", t, e.fine_col, e.fine_row,
                e.sub_x, e.sub_y, bc, br);
    EXPECT(on_street_before);
    EXPECT(mv.goto_arrived(man));
    EXPECT_EQ(static_cast<int>(e.fine_col), bc);
    EXPECT_EQ(static_cast<int>(e.fine_row), br);
    EXPECT_EQ(static_cast<int>(e.sub_x), 48);
    EXPECT_EQ(static_cast<int>(e.sub_y), 48);
}

// (the start arm): a walk that starts inside a building walks out to its
// door point (0x564060 L74's 0x565120, the first goal), one stride at a time; the recode set him
// down at the door point in one step.
GOC_TEST(gaps1to1_entry_walk_out_of_a_building_has_no_set_down) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t man = 0;
    int bc = 0, br = 0;
    EXPECT(entry_stage(*w, man, bc, br));
    auto& mv = w->movement();
    const int sc = w->entities().all()[man].fine_col, sr = w->entities().all()[man].fine_row;
    mv.order_goto(man, bc, br);
    mv.set_dest_sub(man, 48, 48);
    for (int t = 0; t < 3000 && !mv.goto_done(man); ++t) w->debug_run_ticks(1);
    EXPECT(mv.building_cell(w->entities().all()[man].fine_col, w->entities().all()[man].fine_row));
    mv.order_goto(man, sc, sr);
    int max_jump = 0, t = 0;
    for (; t < 3000 && !mv.goto_done(man); ++t) {
        const Entity a = w->entities().all()[man];
        w->debug_run_ticks(1);
        const Entity& b = w->entities().all()[man];
        const int jump = std::abs((b.fine_col - a.fine_col) * 96 + b.sub_x - a.sub_x) +
                         std::abs((b.fine_row - a.fine_row) * 96 + b.sub_y - a.sub_y);
        max_jump = std::max(max_jump, jump);
    }
    const Entity& e = w->entities().all()[man];
    std::printf("  out in %d ticks to (%d,%d), largest step %d px\n", t, e.fine_col, e.fine_row,
                max_jump);
    EXPECT(mv.goto_arrived(man));
    EXPECT(!mv.building_cell(e.fine_col, e.fine_row));
    EXPECT(max_jump <= 30);
}

// Stage 2 (lane gaps1to1 r5): the civilian errand machine walks in and out.
// 0x5D2740 L484 runs the entry walk 0x401B5E = 0x568870 case 0 from the door point onto the
// building cell (code 2 while it runs), and the errand 0x5D25A0's walk leaves through the door by
// 0x564060's start arm (L74's 0x565120): no civilian moves between a building cell and the street
// faster than a stride. The recode set them down on the building cell and back on the door point.
// A start with no door on it or its master keeps the named set-down (0x564060 then routes from
// inside, which the recode's planner cannot) and is counted apart.
GOC_TEST(gaps1to1_entry_civilians_walk_into_and_out_of_buildings) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& civ = w->civilians();
    const auto& mv = w->movement();
    const std::size_t n = civ.civilian_count();
    EXPECT(n > 0);
    std::vector<Entity> last(n);
    for (std::size_t k = 0; k < n; ++k) last[k] = w->entities().all()[civ.probe(k).entity];
    int entry_walks = 0, onto = 0, out_of = 0, jumps = 0, doorless = 0;
    for (int t = 0; t < 2500; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t k = 0; k < n && k < civ.civilian_count(); ++k) {
            const auto p = civ.probe(k);
            const Entity& b = w->entities().all()[p.entity];
            const Entity a = last[k];
            last[k] = b;
            if (p.walking && p.code == 2) ++entry_walks;
            if (!a.on_map() || !b.on_map()) continue;
            const bool ia = mv.building_cell(a.fine_col, a.fine_row);
            const bool ib = mv.building_cell(b.fine_col, b.fine_row);
            if (ia == ib) continue;
            if (ib) ++onto; else ++out_of;
            const int d = std::abs((b.fine_col - a.fine_col) * 96 + b.sub_x - a.sub_x) +
                          std::abs((b.fine_row - a.fine_row) * 96 + b.sub_y - a.sub_y);
            if (d > 30 && ia && !mv.door_start(a.fine_col, a.fine_row)) {
                ++doorless;   // no door on the start or its master: the named set-down
            } else if (d > 30) {
                if (jumps < 5)
                    std::printf("  civ %zu jump %d px (%d,%d)->(%d,%d) code %u walking %d\n", k, d,
                                a.fine_col, a.fine_row, b.fine_col, b.fine_row, p.code,
                                p.walking ? 1 : 0);
                ++jumps;
            }
        }
    }
    std::printf("  %zu civilians: entry-walk updates %d, steps onto a building %d, out %d, "
                "jumps > 30 px %d (doorless set-downs %d)\n", n, entry_walks, onto, out_of, jumps,
                doorless);
    EXPECT(entry_walks > 0);
    EXPECT(onto > 0);
    EXPECT(out_of > 0);
    EXPECT_EQ(jumps, 0);
}

// Stage 2: a hood's errand 0x5D25A0 (CivilianDirector::person_errand) from
// inside a building walks out through the door the scan found (0x564060's start arm), one stride
// at a time; the recode set him down on the door point.
GOC_TEST(gaps1to1_entry_person_errand_walks_out_of_the_building) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t man = 0;
    int bc = 0, br = 0;
    EXPECT(entry_stage(*w, man, bc, br));
    auto& mv = w->movement();
    mv.order_goto(man, bc, br);
    mv.set_dest_sub(man, 48, 48);
    for (int t = 0; t < 3000 && !mv.goto_done(man); ++t) w->debug_run_ticks(1);
    Entity& e = w->entities_mutable().all_mutable()[man];
    EXPECT(mv.building_cell(e.fine_col, e.fine_row));
    const int ic = e.fine_col, ir = e.fine_row, isx = e.sub_x, isy = e.sub_y;
    bool started = false;
    for (std::uint32_t seed = 1; seed < 64 && !started; ++seed) {
        goc::core::DefaultRng rng(seed);
        started = w->civilians().person_errand(e, man, mv, rng);
    }
    EXPECT(started);
    if (!started) return;
    EXPECT_EQ(static_cast<int>(e.fine_col), ic);   // no set-down at the call
    EXPECT_EQ(static_cast<int>(e.fine_row), ir);
    EXPECT_EQ(static_cast<int>(e.sub_x), isx);
    EXPECT_EQ(static_cast<int>(e.sub_y), isy);
    int max_jump = 0, t = 0;
    bool out = false;
    for (; t < 600 && !out; ++t) {
        const Entity a = w->entities().all()[man];
        w->debug_run_ticks(1);
        const Entity& b = w->entities().all()[man];
        max_jump = std::max(max_jump,
                            std::abs((b.fine_col - a.fine_col) * 96 + b.sub_x - a.sub_x) +
                                std::abs((b.fine_row - a.fine_row) * 96 + b.sub_y - a.sub_y));
        out = !mv.building_cell(b.fine_col, b.fine_row);
    }
    std::printf("  out of (%d,%d) after %d ticks, largest step %d px\n", ic, ir, t, max_jump);
    EXPECT(out);
    EXPECT(max_jump <= 30);
}

// S0 / S1: the draw trace wraps the stream without moving it (the stream's state
// after N ticks is the same traced or not), and the per-actor entry points (step_slot /
// step_agent / update_one, the passes' bodies) tag each draw with its man and its pass; a draw
// outside them is untagged. Each pass is one man at a time, so a tagged run never interleaves
// two men inside one pass (the per-system structure S2 will fold into one update per man).
GOC_TEST(gaps1to1_peractor_draw_trace_forwards_the_stream_and_tags_the_actor) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto a = world_of("Scene1");
    auto b = world_of("Scene1");
    if (!a || !b) { std::printf("  (skipped: no Scene1)\n"); return; }
    if (a->debug_rng_state() == 0) { std::printf("  (skipped: no stream state)\n"); return; }
    b->enable_draw_trace(true);
    EXPECT(b->draw_trace() != nullptr && b->draw_trace()->empty());
    EXPECT_EQ(a->debug_rng_state(), b->debug_rng_state());
    a->debug_run_ticks(120);
    b->debug_run_ticks(120);
    EXPECT_EQ(a->debug_rng_state(), b->debug_rng_state());
    const auto* t = b->draw_trace();
    EXPECT(t != nullptr && !t->empty());
    if (!t) return;
    std::size_t by_sys[16] = {};
    std::size_t untagged_actor = 0, tagged_without_actor = 0;
    for (const auto& d : *t) {
        ++by_sys[static_cast<int>(d.sys)];
        if (d.sys == goc::core::DrawSys::None && d.actor != 0) ++untagged_actor;
        if (d.sys != goc::core::DrawSys::None && d.actor == 0) ++tagged_without_actor;
    }
    std::printf("  %zu draws in 120 ticks: none %zu, exec %zu, walk %zu, civilian %zu\n", t->size(),
                by_sys[0], by_sys[1], by_sys[2], by_sys[3]);
    EXPECT_EQ(untagged_actor, 0u);
    EXPECT_EQ(tagged_without_actor, 0u);
    EXPECT(by_sys[2] > 0);   // the walkers draw (the jitter, the plans)
    // Switching it off hands the plain stream back, unchanged.
    const std::uint64_t s = b->debug_rng_state();
    b->enable_draw_trace(false);
    EXPECT(b->draw_trace() == nullptr);
    EXPECT_EQ(b->debug_rng_state(), s);
}

// The list snapshot 0x6D93B0 walks (the F.B.I. street flagging's men,
// 0x4F5AE0) is the HQ move's roster with the +0x1BC list between +0x15C and the
// lieutenants: nothing twice, the roster's own order kept, the extra men only posted / owner men.
GOC_TEST(gaps1to1_gang_snapshot_is_the_roster_with_the_posted_list_after_the_parked) {
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    const auto& all = w->entities().all();
    std::size_t checked = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        const std::vector<std::size_t> snap = w->debug_gang_snapshot_6d93b0(g);
        const std::vector<std::size_t> roster = w->debug_hq_move_roster(g);
        std::vector<std::size_t> sorted = snap;
        std::sort(sorted.begin(), sorted.end());
        EXPECT(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
        // the roster keeps its relative order inside the snapshot
        std::vector<std::size_t> in_snap;
        for (const std::size_t i : snap)
            if (std::find(roster.begin(), roster.end(), i) != roster.end()) in_snap.push_back(i);
        EXPECT(in_snap == roster);
        // every extra is an alive man of the gang, not the command
        for (const std::size_t i : snap)
            if (std::find(roster.begin(), roster.end(), i) == roster.end()) {
                EXPECT(all[i].kind == EntityKind::Person && all[i].alive);
                EXPECT_EQ(all[i].gang, static_cast<int>(g));
            }
        checked += snap.size();
    }
    EXPECT(checked > 0);
}

// S2 (0x663EF0): the heavy tick runs one vt+0x4C per actor, so one man's
// draws (his brain, his executor, his walk step with its route and vt+0x80 draws, his tail act and
// the free hood's errand roll) are ONE contiguous run of the shared stream: inside a tick no man's
// draws appear again after another man's.
GOC_TEST(gaps1to1_r11_one_mans_draws_are_one_run_inside_a_heavy_tick) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    w->enable_draw_trace(true);
    std::size_t ticks_multi = 0, split_men = 0, draws = 0;
    for (int t = 0; t < 80; ++t) {
        w->clear_draw_trace();
        w->debug_run_ticks(1);
        const auto* tr = w->draw_trace();
        if (!tr) break;
        std::vector<std::uint32_t> runs;   // the actor of each run of tagged person-update draws
        for (const auto& d : *tr) {
            switch (d.sys) {
                case goc::core::DrawSys::Exec: case goc::core::DrawSys::Walk:
                case goc::core::DrawSys::Civilian: case goc::core::DrawSys::Spy:
                case goc::core::DrawSys::TailAct: case goc::core::DrawSys::HoodWander:
                    ++draws;
                    if (runs.empty() || runs.back() != d.actor) runs.push_back(d.actor);
                    break;
                default: break;
            }
        }
        std::vector<std::uint32_t> sorted = runs;
        std::sort(sorted.begin(), sorted.end());
        for (std::size_t k = 1; k < sorted.size(); ++k)
            if (sorted[k] == sorted[k - 1]) ++split_men;   // a man with two runs in one tick
        if (runs.size() > 1) ++ticks_multi;
    }
    std::printf("  %zu person-update draws, %zu ticks with several men drawing, %zu split men\n", draws,
                ticks_multi, split_men);
    EXPECT(draws > 0);
    EXPECT(ticks_multi > 0);
    EXPECT_EQ(split_men, 0u);
}

// S5 / (round 12): the gang men's update order is 0x6D7C80's list order
// (accountant, lawyer, +0x13C, +0x15C, each lieutenant with his men and each head's crew inside him, then
// +0x1BC), derived from a cache that is rebuilt only when the roster changes, not per tick.
GOC_TEST(gaps1to1_r12_gang_men_update_in_0x6D7C80_order_from_a_cached_roster) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    const auto& all = w->entities().all();
    std::size_t checked_gangs = 0, crew_checked = 0;
    const std::vector<std::size_t> full = w->debug_person_update_order();
    std::vector<std::size_t> pos(all.size(), SIZE_MAX);
    for (std::size_t k = 0; k < full.size(); ++k) pos[full[k]] = k;
    for (std::size_t g = 0; g < 4; ++g) {
        const std::vector<std::size_t> ord = w->debug_gang_update_order(g);
        if (ord.empty()) continue;
        ++checked_gangs;
        // the gang's order is a subsequence of the frame's order, after the command
        std::size_t last = 0;
        for (const std::size_t i : ord) {
            EXPECT(pos[i] != SIZE_MAX);
            EXPECT(pos[i] >= last);
            last = pos[i];
        }
        // the accountant / lawyer first (0x6D7C80), a head's crew after the head (inside him, 0x496DF0)
        const std::uint32_t acc1 = w->gangs()[g].accountant_index1;
        if (acc1 != 0 && std::find(ord.begin(), ord.end(), acc1 - 1) != ord.end()) EXPECT_EQ(ord.front(), acc1 - 1);
        std::size_t at = 0;
        for (const std::size_t i : ord) {
            const auto& e = all[i];
            if (e.head_index1 != 0 && e.head_index1 != i + 1) {
                const std::size_t h = e.head_index1 - 1;
                const auto hp = std::find(ord.begin(), ord.end(), h);
                if (hp != ord.end()) {
                    EXPECT(static_cast<std::size_t>(hp - ord.begin()) < at);
                    ++crew_checked;
                }
            }
            ++at;
        }
    }
    EXPECT(checked_gangs > 0);
    // cached: 60 ticks with no roster change rebuild far fewer times than ticks x gangs
    const std::uint32_t r0 = w->debug_gang_order_rebuilds();
    for (int t = 0; t < 60; ++t) w->debug_run_ticks(1);
    const std::uint32_t rebuilds = w->debug_gang_order_rebuilds() - r0;
    std::printf("  %zu gangs, %zu crew men after their head, %u rebuilds in 60 ticks\n", checked_gangs, crew_checked, rebuilds);
    EXPECT(rebuilds < 60);
}

// (round 13, GOCS v280 placeholder): the keeper's +0x44 byte. 0x5A1580 zeroes it, 0x5A2CD0's first
// draw rand(0x1B9) rolls it, 0x5A40A0 does ++(+0x44) once per tick and plays its look on (+0x44 & 0x3F) == 0.
// The recode keeps the byte as Cell::occ_phase = byte - the keepers' tick count at the make.
namespace {
struct SeqR13 final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return v[i++ % v.size()]; }
    void seed(std::uint32_t) override {}
};
}  // namespace

GOC_TEST(gaps1to1_r13_a_made_keeper_phase_is_its_init2_draw) {
    SeqR13 rng;
    rng.v = {0x1A7, 5, 7, 0, 0, 129, 99, 200, 1, 3, 2};   // the first draw (0x1B9) & 0xFF = 0xA7
    goc::core::PersonInitCtx ctx{rng};
    goc::core::Cell c;
    goc::core::make_kitchen_keeper_55E8B0(c, ctx);   // generation: serial 0
    EXPECT_EQ(static_cast<int>(c.occ_phase_set), 1);
    EXPECT_EQ(static_cast<int>(c.occ_phase), 0xA7);
    // made at serial 300 (a churn / sale mid-game): 0x5A40A0 has stepped it 300 ticks less than the serial
    SeqR13 rng2;
    rng2.v = rng.v;
    goc::core::PersonInitCtx ctx2{rng2};
    goc::core::Cell d;
    goc::core::make_kitchen_keeper_55E8B0(d, ctx2, 300);
    EXPECT_EQ(static_cast<int>(static_cast<std::uint8_t>(d.occ_phase + 300)), 0xA7);
    // the keeper's death clears the record (the next one is made anew)
    d.occ_phase_set = 0;
    EXPECT_EQ(static_cast<int>(d.occ_phase_set), 0);
}

GOC_TEST(gaps1to1_r13_the_keeper_looks_on_the_ticks_its_own_byte_hits_a_multiple_of_64) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    std::size_t ci = SIZE_MAX;
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (cells[i].occupied && cells[i].occ_phase_set) { ci = i; break; }
    EXPECT(ci != SIZE_MAX);
    if (ci == SIZE_MAX) return;
    std::size_t authored = 0, distinct_bytes[256] = {};
    for (const goc::core::Cell& c : cells)
        if (c.occupied && c.occ_phase_set) { ++authored; ++distinct_bytes[c.occ_phase]; }
    std::size_t kinds = 0;
    for (const std::size_t n : distinct_bytes) kinds += n != 0;
    std::printf("  %zu scenario keepers carry their authored byte, %zu distinct values\n", authored, kinds);
    EXPECT(kinds > 1);   // section 5 sub-list 8 / section 15 tag 15 carry each keeper's own +0x44 (0x44CC60)
    cells[ci].occ_phase = 0x35;
    int looks = 0, passes = 0;
    for (int calls = 0; calls < 20000 && passes < 140; ++calls) {
        const std::uint64_t s0 = w->witnesses().serial();
        goc::core::MarkerWitness& m = w->witnesses().keeper(ci);
        m.pending1 = 1;           // a mailbox the keeper clears when it plays vt+0x58 (code 22 has no handler)
        m.pending_code = 22;
        w->debug_run_ticks(1);
        if (w->witnesses().serial() == s0) continue;   // not a heavy tick: no keeper pass
        ++passes;
        const goc::core::MarkerWitness& k = w->witnesses().keeper(ci);
        const std::uint8_t byte = static_cast<std::uint8_t>(0x35 + w->witnesses().serial());
        EXPECT_EQ(static_cast<int>(k.tick), static_cast<int>(byte));
        const bool looked = k.pending1 == 0;
        EXPECT_EQ(looked, ((byte & 0x3F) == 0));
        looks += looked;
    }
    EXPECT(passes == 140);
    EXPECT(looks == 2 || looks == 3);   // 140 ticks hold 2 or 3 multiples of 64
}

GOC_TEST(gaps1to1_r13_the_keeper_byte_round_trips_a_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    auto w2 = world_of("Scene1");
    if (!w || !w2) { std::printf("  (skipped: no Scene1)\n"); return; }
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    std::vector<std::size_t> ks;
    for (std::size_t i = 0; i < cells.size() && ks.size() < 3; ++i)
        if (cells[i].occupied) ks.push_back(i);
    EXPECT(ks.size() == 3);
    if (ks.size() < 3) return;
    cells[ks[0]].occ_phase = 0xC9;
    cells[ks[0]].occ_phase_set = 1;
    cells[ks[1]].occ_phase = 0x00;   // a set byte of 0 is a byte (retail's ctor value), not "unset"
    cells[ks[1]].occ_phase_set = 1;
    cells[ks[2]].occ_phase_set = 0;  // no byte on record: the stand-in phase
    const std::string tmp = goctest::temp_fixture("goc_g13_keeper_phase");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto& c2 = const_cast<goc::core::CityGrid*>(w2->grid())->cells_mutable();
    c2[ks[0]].occ_phase = 1;   // the fresh world holds the scenario's bytes; the save's must replace them
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& c3 = w2->grid()->cells();
    EXPECT_EQ(static_cast<int>(c3[ks[0]].occ_phase), 0xC9);
    EXPECT_EQ(static_cast<int>(c3[ks[0]].occ_phase_set), 1);
    EXPECT_EQ(static_cast<int>(c3[ks[1]].occ_phase), 0);
    EXPECT_EQ(static_cast<int>(c3[ks[1]].occ_phase_set), 1);
    EXPECT_EQ(static_cast<int>(c3[ks[2]].occ_phase_set), 0);
    EXPECT_EQ(goc::core::current_save_version(), 308u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// S3 (round 13): 0x663EF0 walks +0x4, the spies +0x144, +0x44, the D.A.s +0x104, the
// judges +0xE4, the free hoods +0x64, ... +0x2EC4, then the commands: a spy updates before a D.A., a D.A. before a
// judge, a judge before a free hood, and every free hood before any gang command.
GOC_TEST(gaps1to1_r13_spies_then_das_then_judges_then_hoods_then_the_commands) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    const auto& all = w->entities().all();
    std::vector<char> hood(all.size(), 0);
    const std::vector<std::size_t> ord = w->debug_person_update_order();   // hood list: none staged
    std::vector<std::size_t> pos(all.size(), 0);
    for (std::size_t k = 0; k < ord.size(); ++k) pos[ord[k]] = k;
    std::size_t last_da = 0, first_judge = SIZE_MAX, last_judge = 0, first_cmd = SIZE_MAX, nda = 0, nj = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person) continue;
        if (all[i].raw_tag == 22) { last_da = std::max(last_da, pos[i]); ++nda; }
        if (all[i].raw_tag == 21) { first_judge = std::min(first_judge, pos[i]); last_judge = std::max(last_judge, pos[i]); ++nj; }
        if (all[i].raw_tag == 30) first_cmd = std::min(first_cmd, pos[i]);
    }
    std::printf("  %zu D.A.s, %zu judges\n", nda, nj);
    EXPECT(nda > 0 && nj > 0);
    EXPECT(last_da < first_judge);
    EXPECT(last_judge < first_cmd);
    // the spies precede the first D.A.
    for (const auto& sp : w->spy_patrol().spies())
        if (sp.entity_index < all.size())
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].raw_tag == 22) { EXPECT(pos[sp.entity_index] < pos[i]); break; }
}

// 0x568870 0x5658B0 0x6F22D0:
// replacing a dead goal target must leave the Kill order's own
// target intact. Check the two words on the same update.
GOC_TEST(gaps1to1_shoot_kill_host_keeps_its_original_target) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::vector<std::size_t> st = shoot_stage(*w, 2);
    EXPECT_EQ(st.size(), std::size_t{4});
    if (st.size() != 4) return;
    const std::size_t looker = st[0], head = st[1], m2 = st[3];
    auto combat = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(combat.has_value());
    if (!combat) return;
    w->set_combat_tables(&*combat);
    auto& all = w->entities_mutable().all_mutable();
    all[looker].weapon = 1;
    goc::core::Order o;
    o.kind = OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(m2) + 1;
    o.target_id = all[m2].id;
    w->orders().assign(looker, o, false);
    for (int k = 0; k < 30 && !w->orders().kill_shoot_goal(looker); ++k)
        w->debug_run_ticks(1);
    std::uint32_t t1 = 0;
    EXPECT(w->orders().kill_shoot_goal(looker, &t1));
    EXPECT_EQ(t1, o.target_index1);
    all[m2].alive = false;
    all[looker].look_tick = 7;
    w->debug_run_street_looks();
    EXPECT(w->orders().kill_shoot_goal(looker, &t1));
    EXPECT_EQ(t1, static_cast<std::uint32_t>(head) + 1);
    const auto* q = w->orders().queue(looker);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::KillPerson &&
           q->current()->target_index1 == o.target_index1);
    const std::string temp = goctest::temp_fixture("goc_kill_shoot_target");
    EXPECT(goc::core::save_world_state(*w, "Scene1", temp));
    w->orders().clear(looker);
    EXPECT(goc::core::load_world_state(*w, "Scene1", temp));
    t1 = 0;
    EXPECT(w->orders().kill_shoot_goal(looker, &t1));
    EXPECT_EQ(t1, static_cast<std::uint32_t>(head) + 1);
    std::remove(temp.c_str());
}

// B52: a man cuffed while his Kill order was shooting: the mark goes with the order (its kind is changed in place), so
// every save of the rest of the week loads again, as the copy for a player who comes back must.
GOC_TEST(b52_a_city_with_a_cuffed_gunman_loads_again) {
    auto w = world_of("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<std::size_t> st = shoot_stage(*w, 2);
    EXPECT_EQ(st.size(), std::size_t{4});
    if (st.size() != 4) return;
    const std::size_t looker = st[0], victim = st[3];
    const auto combat = goc::data::HitDamageTables::load_from_dir(fs::path(GOC_GAME_ROOT) / "Data");
    if (combat) w->set_combat_tables(&*combat);
    auto& all = w->entities_mutable().all_mutable();
    all[looker].weapon = 1;
    goc::core::Order o;
    o.kind = OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    o.target_id = all[victim].id;
    w->orders().assign(looker, o, false);
    for (int k = 0; k < 30 && !w->orders().kill_shoot_goal(looker); ++k) w->debug_run_ticks(1);
    EXPECT(w->orders().kill_shoot_goal(looker));
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].on_map() && all[i].raw_tag == 17) cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    all[looker].wanted = true;
    all[cop].fine_col = all[looker].fine_col;
    all[cop].fine_row = all[looker].fine_row;
    w->orders().clear(cop);
    goc::core::Order e;
    e.kind = OrderKind::ArrestEscort;
    e.flags = goc::core::kOrderAutoIssued;
    e.target_index1 = static_cast<std::uint32_t>(looker) + 1;
    e.target_id = all[looker].id;
    w->orders().assign(cop, e);
    for (int t = 0; t < 200 && !all[looker].arrested; ++t) w->debug_run_ticks(1);
    EXPECT(all[looker].arrested);
    const std::string file = goctest::temp_fixture("goc_b52");
    for (int k = 0; k < 6; ++k) {
        EXPECT(goc::core::save_world_state(*w, "Scene1", file));
        auto copy = world_of("Scene1");
        EXPECT(copy && goc::core::load_world_state(*copy, "Scene1", file));
        w->debug_run_ticks(k == 0 ? 1 : 200);
    }
    std::error_code ec;
    fs::remove(file, ec);
}
