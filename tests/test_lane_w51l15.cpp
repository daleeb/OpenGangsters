// L15 (orders).. Pins.
//   042 the targeted Recruit's offer test reads the target's own hostility (0x4CF0A0)
//   043 the Bomb / Torch success gate (0x4DFB70 / 0x4E03F0) and the 0x4C64C0 tip-off
//   044 team +0x19C is the last 0x4917D0 run's count
//   045 the keeper's +0x20 channel (Cell::occ_crime): seed, drift 0x5A40E0, tip-off read
//   046 / 047 a seized accountant / lawyer / constable submits at once; the specialist's car goes
//   048 the Kill search asks with the team's best Intimidation (0x4E1F00)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool w15_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> w15_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    return w;
}

std::vector<Entity>& w15_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

goc::core::CityGrid& w15_grid(World& w) {
    return *const_cast<goc::core::CityGrid*>(w.grid());
}

// A keeper's master cell: a type-3 business master the keeper runs (class 15).
Cell* w15_keeper_master(World& w) {
    for (Cell& c : w15_grid(w).cells_mutable())
        if (c.type == 3 && c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            goc::core::keeper_is_class15(c))
            return &c;
    return nullptr;
}

std::size_t w15_person(World& w, int raw_tag, int gang, std::size_t skip = SIZE_MAX) {
    auto& all = w15_people(w);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == raw_tag && (gang < -1 || all[i].gang == gang))
            return i;
    return SIZE_MAX;
}

}  // namespace

// ---- ---------------------------------------------------------------------------

GOC_TEST(w51_048_kill_ask_takes_the_team_best) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& all = w15_people(*w);
    int bc = -1, br = -1;
    for (const Cell& c : w15_grid(*w).cells())
        if (c.type == 3 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            (c.biz_kind == 57 || c.biz_kind == 91)) {
            bc = c.fine_col;
            br = c.fine_row;
            break;
        }
    EXPECT(bc >= 0);
    if (bc < 0) return;
    const std::size_t asker = w15_person(*w, 29, 0);
    const std::size_t man = w15_person(*w, 29, 1);
    const std::size_t occ = w15_person(*w, 29, 2);
    const std::size_t mate = w15_person(*w, 29, 3);
    EXPECT(asker != SIZE_MAX && man != SIZE_MAX && occ != SIZE_MAX && mate != SIZE_MAX);
    if (asker == SIZE_MAX || man == SIZE_MAX || occ == SIZE_MAX || mate == SIZE_MAX) return;
    // The occupant is a free class 29 in the man's cell whose two resistances are equal.
    all[occ].gang = -1;
    all[occ].fine_col = all[man].fine_col = static_cast<std::uint16_t>(bc);
    all[occ].fine_row = all[man].fine_row = static_cast<std::uint16_t>(br);
    all[man].stealth = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        all[occ].attitude_hostility[g] = 128;
        all[occ].attitude_fear[g] = 128;
    }
    all[asker].intimidation = 0;
    all[asker].squad.clear();
    const auto ask = [&] {
        return w->orders().debug_kill_search_ask(all[asker], bc, br, all[man], w->entities());
    };
    EXPECT_EQ(ask(), 0);                       // a solo asker with 0
    all[mate].intimidation = 60;
    all[asker].squad = {static_cast<std::uint32_t>(mate) + 1};
    EXPECT_EQ(ask(), 2);                       // the team's best 60 >= 48, an exact cell
    all[mate].intimidation = 30;
    EXPECT_EQ(ask(), 1);                       // 30 > 16 only
    all[mate].alive = false;                   // no life test (0x4E1F00)
    all[mate].intimidation = 60;
    EXPECT_EQ(ask(), 2);
}

// ---- -----------------------------------------------------------------

namespace {

struct KidnapRun {
    bool seized = false;
    bool failed = false;
    int ticks = 0;
    std::size_t abductions = 0;
};

KidnapRun w15_kidnap(World& w, int victim_tag, std::size_t* victim_out, std::size_t* captor_out) {
    KidnapRun r;
    auto& all = w15_people(w);
    const std::size_t captor = w15_person(w, 29, 0);
    std::size_t victim = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != captor && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16 && w.orders().queue(i)) {
            victim = i;
            break;
        }
    if (captor == SIZE_MAX || victim == SIZE_MAX) return r;
    *victim_out = victim;
    *captor_out = captor;
    all[victim].raw_tag = static_cast<std::uint8_t>(victim_tag);
    all[victim].gang = 1;
    all[captor].intimidation = 0;   // a roll would never win
    for (int rr = 1; rr <= 4; ++rr)
        for (int dy = -rr; dy <= rr; ++dy)
            for (int dx = -rr; dx <= rr; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rr) continue;
                if (all[victim].fine_col == all[captor].fine_col + dx &&
                    all[victim].fine_row == all[captor].fine_row + dy)
                    continue;
                if (w.movement().walkable(all[captor].fine_col + dx, all[captor].fine_row + dy) &&
                    all[victim].fine_col == all[victim].fine_col) {
                    all[victim].fine_col = static_cast<std::uint16_t>(all[captor].fine_col + dx);
                    all[victim].fine_row = static_cast<std::uint16_t>(all[captor].fine_row + dy);
                    rr = 5;
                    dy = 5;
                    break;
                }
            }
    Order o;
    o.kind = OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    o.money = 500;
    w.orders().clear_feedback();
    w.orders().clear(captor);
    w.orders().assign(captor, o);
    for (; r.ticks < 600; ++r.ticks) {
        w.debug_run_ticks(1);
        if (all[victim].arrested) {
            r.seized = true;
            break;
        }
        for (const auto& fb : w.orders().feedback())
            if (fb.kind == OrderKind::Kidnap) r.failed = true;
        if (r.failed) break;
    }
    r.abductions = w.orders().abductions().size();
    return r;
}

}  // namespace

GOC_TEST(w51_046_kidnap_accountant_and_lawyer_submit_and_the_car_goes) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const int tag : {26, 27}) {
        auto w = w15_scene1();
        EXPECT(w != nullptr);
        if (!w) return;
        std::size_t v = SIZE_MAX, c = SIZE_MAX;
        auto& all = w15_people(*w);
        // A gang car held by the specialist before the grab (+0xAC / +0xEC).
        std::size_t car = SIZE_MAX;
        for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
            if (all[i].kind == EntityKind::Vehicle && all[i].alive && all[i].gang >= 0 &&
                all[i].raw_tag == 12)
                car = i;
        EXPECT(car != SIZE_MAX);
        const KidnapRun r = w15_kidnap(*w, tag, &v, &c);
        EXPECT(v != SIZE_MAX);
        if (v == SIZE_MAX) return;
        (void)car;
        std::printf("  tag %d: seized %d failed %d after %d ticks\n", tag, r.seized ? 1 : 0,
                    r.failed ? 1 : 0, r.ticks);
        EXPECT(r.seized);
        EXPECT(!r.failed);
        EXPECT_EQ(r.abductions, 1u);
        EXPECT_EQ(all[v].escort_officer, static_cast<std::uint32_t>(c) + 1);
    }
    // The car: held by the victim before the grab, on no list after it.
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& all = w15_people(*w);
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Vehicle && all[i].alive && all[i].gang >= 0 &&
            all[i].raw_tag == 12)
            car = i;
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    std::size_t v = SIZE_MAX, c = SIZE_MAX;
    // Seed the holder after the helper picks the victim (it reassigns the tag only).
    const std::size_t captor = w15_person(*w, 29, 0);
    std::size_t victim = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != captor && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16 && w->orders().queue(i)) {
            victim = i;
            break;
        }
    EXPECT(victim != SIZE_MAX);
    if (victim == SIZE_MAX) return;
    all[car].car_holder1 = static_cast<std::uint32_t>(victim) + 1;
    const KidnapRun r = w15_kidnap(*w, 26, &v, &c);
    EXPECT(r.seized);
    EXPECT_EQ(v, victim);
    EXPECT_EQ(all[car].car_holder1, Entity::kCarNoList);
}

GOC_TEST(w51_047_kidnap_constable_has_no_roll) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    std::size_t v = SIZE_MAX, c = SIZE_MAX;
    const KidnapRun r = w15_kidnap(*w, 17, &v, &c);
    std::printf("  tag 17: seized %d failed %d after %d ticks\n", r.seized ? 1 : 0,
                r.failed ? 1 : 0, r.ticks);
    EXPECT(r.seized);   // retail has no vt+0x130 here: the recode's old 8-miss roll is gone
    EXPECT(!r.failed);
}

// ---- -----------------------------------------------------------------

namespace {

struct StrikeSetup {
    Cell* keeper = nullptr;
    std::size_t perp = SIZE_MAX;
    std::size_t cop = SIZE_MAX;
    Order o;
};

StrikeSetup w15_strike(World& w) {
    StrikeSetup s;
    s.keeper = w15_keeper_master(w);
    s.perp = w15_person(w, 29, 0);
    if (!s.keeper || s.perp == SIZE_MAX) return s;
    s.cop = w15_person(w, 29, 2, s.perp);
    auto& all = w15_people(w);
    if (s.cop == SIZE_MAX) return s;
    all[s.cop].raw_tag = 17;   // a constable on the struck cell
    all[s.cop].gang = -1;
    all[s.cop].fine_col = s.keeper->fine_col;
    all[s.cop].fine_row = s.keeper->fine_row;
    s.o.kind = OrderKind::BombBusiness;
    s.o.dest_col = s.keeper->fine_col;
    s.o.dest_row = s.keeper->fine_row;
    return s;
}

}  // namespace

GOC_TEST(w51_043_bomb_gate_quarters_police_torch_takes_the_full_byte) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    StrikeSetup s = w15_strike(*w);
    EXPECT(s.keeper && s.perp != SIZE_MAX && s.cop != SIZE_MAX);
    if (!s.keeper || s.perp == SIZE_MAX || s.cop == SIZE_MAX) return;
    auto& all = w15_people(*w);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    goc::core::DefaultRng rng(7);
    all[s.cop].police_stats[0] = 255;
    // Bomb: 255 >> 2 = 63 against Explosives (+0xB1, skills_aux[3]).
    all[s.perp].skills_aux[3] = 63;
    EXPECT(w->orders().debug_strike_gate(s.perp, s.o, true, ents, rng));
    all[s.perp].skills_aux[3] = 62;
    EXPECT(!w->orders().debug_strike_gate(s.perp, s.o, true, ents, rng));
    // Torch: the full byte against Arson (+0xAC, skills_aux[0]).
    s.o.kind = OrderKind::TorchBusiness;
    all[s.perp].skills_aux[0] = 254;
    EXPECT(!w->orders().debug_strike_gate(s.perp, s.o, false, ents, rng));
    all[s.perp].skills_aux[0] = 255;
    EXPECT(w->orders().debug_strike_gate(s.perp, s.o, false, ents, rng));
}

GOC_TEST(w51_043_strike_gate_ignores_own_gang_and_command_and_off_map_fails) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    StrikeSetup s = w15_strike(*w);
    if (!s.keeper || s.perp == SIZE_MAX || s.cop == SIZE_MAX) return;
    auto& all = w15_people(*w);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    goc::core::DefaultRng rng(7);
    all[s.cop].raw_tag = 29;   // one of the perp's own gang: counts nothing
    all[s.cop].gang = all[s.perp].gang;
    all[s.cop].stealth = 255;
    all[s.perp].skills_aux[3] = 0;
    EXPECT(w->orders().debug_strike_gate(s.perp, s.o, true, ents, rng));
    all[s.cop].gang = (all[s.perp].gang + 1) % 4;   // a rival: his Stealth counts
    EXPECT(!w->orders().debug_strike_gate(s.perp, s.o, true, ents, rng));
    // Off the map: a fail with no tip-off.
    Order off = s.o;
    off.dest_col = 60000;
    off.dest_row = 60000;
    const std::size_t crimes0 = w->justice().crimes().size();
    EXPECT(!w->orders().debug_strike_gate(s.perp, off, true, ents, rng));
    EXPECT_EQ(w->justice().crimes().size(), crimes0);
}

GOC_TEST(w51_043_045_failed_strike_tips_off_on_the_keepers_crime_channel_over_200) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    StrikeSetup s = w15_strike(*w);
    if (!s.keeper || s.perp == SIZE_MAX || s.cop == SIZE_MAX) return;
    auto& all = w15_people(*w);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    goc::core::DefaultRng rng(7);
    const auto G = static_cast<std::size_t>(all[s.perp].gang);
    all[s.cop].police_stats[0] = 255;
    all[s.perp].skills_aux[3] = 0;   // the gate fails
    // Hostility 255 / fear 0 does NOT tip him off: the byte read is +0x20.
    s.keeper->occ_hostility[G] = 255;
    s.keeper->occ_fear[G] = 0;
    s.keeper->occ_crime[G] = 200;
    s.keeper->occ_tip_marks = 0;
    std::size_t crimes0 = w->justice().crimes().size();
    EXPECT(!w->orders().debug_strike_gate(s.perp, s.o, true, ents, rng));
    EXPECT_EQ(w->justice().crimes().size(), crimes0);
    EXPECT_EQ(static_cast<int>(s.keeper->occ_tip_marks), 0);
    s.keeper->occ_crime[G] = 201;
    crimes0 = w->justice().crimes().size();
    EXPECT(!w->orders().debug_strike_gate(s.perp, s.o, true, ents, rng));
    EXPECT_EQ(w->justice().crimes().size(), crimes0 + 1);
    EXPECT((s.keeper->occ_tip_marks & (1u << G)) != 0);
}

GOC_TEST(w51_045_scene1_l8_keepers_seed_crime) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const auto master_at = [&](int c, int r) -> const Cell* {
        const Cell* x = w->grid()->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
            x = w->grid()->at(x->master_col, x->master_row);
        return x;
    };
    const Cell* a = master_at(111, 92);   // keeper 15977 (the L8 file values)
    const Cell* b = master_at(108, 91);   // keeper 15402
    EXPECT(a && b);
    if (!a || !b) return;
    const std::uint8_t ea[4] = {126, 95, 141, 116};
    const std::uint8_t eb[4] = {92, 142, 162, 165};
    for (int g = 0; g < 4; ++g) {
        EXPECT_EQ(static_cast<int>(a->occ_crime[g]), static_cast<int>(ea[g]));
        EXPECT_EQ(static_cast<int>(b->occ_crime[g]), static_cast<int>(eb[g]));
    }
}

GOC_TEST(w51_045_drift_quarter_step_with_the_8_bit_wrap) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* k = w15_keeper_master(*w);
    EXPECT(k != nullptr);
    if (!k) return;
    auto& grid = w15_grid(*w);
    // Gang 0 holds the keeper's block, the others do not (the c18b keeper 15402 / 13291 shapes).
    if (auto* cl = grid.block_claims_mutable(k->fine_col / 5u, k->fine_row / 5u)) {
        (*cl)[0] = 1;
        (*cl)[1] = (*cl)[2] = (*cl)[3] = 0;
    }
    // Every other keeper is left alone by this check: only k is read back.
    k->occ_hostility[0] = 3;   k->occ_fear[0] = 154;  k->occ_crime[0] = 25;    // own turf
    k->occ_hostility[1] = 0;   k->occ_fear[1] = 138;  k->occ_crime[1] = 34;
    k->occ_hostility[2] = 88;  k->occ_fear[2] = 122;  k->occ_crime[2] = 114;
    k->occ_hostility[3] = 73;  k->occ_fear[3] = 139;  k->occ_crime[3] = 66;
    w->keeper_crime_drift();
    EXPECT_EQ(static_cast<int>(k->occ_crime[0]), 76);    // 25 + (230 - 25) / 4
    EXPECT_EQ(static_cast<int>(k->occ_crime[2]), 114);   // 114 + (111 - 114) / 4, C division
    EXPECT_EQ(static_cast<int>(k->occ_crime[3]), 69);    // 66 + (79 - 66) / 4
    w->keeper_crime_drift();
    EXPECT_EQ(static_cast<int>(k->occ_crime[0]), 114);   // 76 + (230 - 76) / 4
    EXPECT_EQ(static_cast<int>(k->occ_crime[3]), 71);    // 69 + (79 - 69) / 4
}

GOC_TEST(w51_045_044_gocs_round_trip_and_stamp) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(goc::core::current_save_version() >= 130u);
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* k = w15_keeper_master(*w);
    EXPECT(k != nullptr);
    if (!k) return;
    const std::uint32_t kc = k->fine_col, kr = k->fine_row;
    k->occ_crime[0] = 11;
    k->occ_crime[1] = 22;
    k->occ_crime[2] = 33;
    k->occ_crime[3] = 255;
    const std::size_t lt = w15_person(*w, 28, -2);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    w15_people(*w)[lt].lt_bombs_counted = 3;
    const std::string tmp = (fs::temp_directory_path() / "w51l15_gocs.sav").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = w15_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const Cell* k2 = w2->grid()->at(kc, kr);
    EXPECT(k2 != nullptr);
    if (k2) {
        EXPECT_EQ(static_cast<int>(k2->occ_crime[0]), 11);
        EXPECT_EQ(static_cast<int>(k2->occ_crime[1]), 22);
        EXPECT_EQ(static_cast<int>(k2->occ_crime[2]), 33);
        EXPECT_EQ(static_cast<int>(k2->occ_crime[3]), 255);
    }
    EXPECT_EQ(w2->entities().all()[lt].lt_bombs_counted, 3);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- ---------------------------------------------------------------------------

namespace {

std::size_t w15_head(World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 28) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (!w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (e.crew_leader_index1 != 0 || e.custody || e.arrested || e.aboard) continue;
        if (!w.orders().queue(i)) continue;
        return i;
    }
    return SIZE_MAX;
}

Order w15_bomb(const World& w, std::size_t unit) {
    Order o;
    o.kind = OrderKind::BombBusiness;
    o.dest_col = w.entities().all()[unit].fine_col;
    o.dest_row = w.entities().all()[unit].fine_row;
    return o;
}

}  // namespace

GOC_TEST(w51_044_19c_is_the_last_runs_count_and_minus_one_on_refusal) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    w->set_planning_enabled(true);
    w->enter_planning();
    const std::size_t lt = w15_head(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = w15_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    all[lt].lt_armory[5] = 0;
    Order o = w15_bomb(*w, lt);
    // No stick: the -6 arm ++ then -- (0x4917D0): the count is 0.
    all[lt].lt_bombs_counted = 7;
    EXPECT_EQ(w->booking_refusal(g, lt, o), goc::core::kRefusalNotEnoughBombs);
    EXPECT_EQ(all[lt].lt_bombs_counted, 0);
    // One stick: the run counts the Bomb.
    all[lt].lt_armory[5] = 1;
    EXPECT_EQ(w->booking_refusal(g, lt, o), goc::core::kRefusalNone);
    EXPECT_EQ(all[lt].lt_bombs_counted, 1);
    // The book reads the STORED count, not a recount of the booked list: with +0x19C at 5 the
    // team has no spare, so a stick moves pool -> head (a recount of the empty list would not).
    w->debug_set_armory(g, World::kArmoryBomb, 2);
    all[lt].lt_bombs_counted = 5;
    all[lt].lt_armory[5] = 1;
    w->book_team_bomb(g, lt, o);
    EXPECT_EQ(all[lt].lt_armory[5], 2);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 1);
}

GOC_TEST(w51_044_plan_remove_reruns_the_team_then_hands_back) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w15_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    w->set_planning_enabled(true);
    w->enter_planning();
    const std::size_t lt = w15_head(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = w15_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 2);
    all[lt].lt_armory[5] = 0;
    all[lt].lt_bombs_counted = 0;
    const Order o = w15_bomb(*w, lt);
    const std::size_t before = w->week_plan(g).entries.size();
    EXPECT_EQ(w->plan_assign(g, lt, o), goc::core::kRefusalNone);
    EXPECT_EQ(all[lt].lt_bombs_counted, 1);   // the booking's own run counted it
    EXPECT_EQ(all[lt].lt_armory[5], 1);
    EXPECT(w->plan_remove(g, before));
    // The cancel re-ran the team over its (empty) list: +0x19C 0, and the spare went back.
    EXPECT_EQ(all[lt].lt_bombs_counted, 0);
    EXPECT_EQ(all[lt].lt_armory[5], 0);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 2);
}

// ---- ---------------------------------------------------------------------------

GOC_TEST(w51_042_recruit_offer_reads_the_targets_hostility_not_the_cells_fear) {
    if (!w15_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool hostile : {true, false}) {
        auto w = w15_scene1();
        EXPECT(w != nullptr);
        if (!w) return;
        auto& all = w15_people(*w);
        const std::size_t rec = w15_person(*w, 29, 0);
        std::size_t tgt = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (i != rec && all[i].kind == EntityKind::Person && all[i].alive &&
                all[i].on_map() && all[i].raw_tag == 16 && w->orders().queue(i)) {
                tgt = i;
                break;
            }
        EXPECT(rec != SIZE_MAX && tgt != SIZE_MAX);
        if (rec == SIZE_MAX || tgt == SIZE_MAX) return;
        all[tgt].gang = -1;
        all[tgt].no_employer = true;   // Block 0: no employer
        all[rec].intelligence = 0;     // the gate is 128
        const auto G = static_cast<std::size_t>(all[rec].gang);
        all[tgt].attitude_hostility[G] = hostile ? 255 : 0;
        for (int dx = 1; dx <= 3; ++dx)
            if (w->movement().walkable(all[rec].fine_col + dx, all[rec].fine_row)) {
                all[tgt].fine_col = static_cast<std::uint16_t>(all[rec].fine_col + dx);
                all[tgt].fine_row = all[rec].fine_row;
                break;
            }
        Order o;
        o.kind = OrderKind::Recruit;
        o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
        w->orders().clear_feedback();
        w->orders().clear(rec);
        w->orders().assign(rec, o);
        bool refused = false;
        for (int t = 0; t < 600 && !refused; ++t) {
            w->debug_run_ticks(1);
            for (const auto& fb : w->orders().feedback())
                if (fb.kind == OrderKind::Recruit) refused = true;
            const auto* q = w->orders().queue(rec);
            if (!q || !q->has_current()) break;
        }
        std::printf("  hostility %s: refused %d\n", hostile ? "255" : "0", refused ? 1 : 0);
        EXPECT_EQ(refused, hostile);
    }
}
