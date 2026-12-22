// Lane TEAMSCHED round 24 (2026-12-18): the set-down at the door point (0x4C3DD0 case 3
// -> 0x402F54 / 0x615140) - -TEAMSCHED round 24.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/driving.h"
#include "core/move/vehicle_aux.h"
#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;

namespace {

bool ts24_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> ts24_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    // The part table (regrade12's synthetic one, offsets one cell east / west): a door on each side.
    goc::core::VehicleAuxTable t;
    t.max.resize(64);
    t.off.resize(64);
    for (std::size_t ty = 0; ty < t.max.size(); ++ty) {
        t.max[ty].assign(2, std::vector<std::uint8_t>(16, 4));
        t.off[ty] = {std::vector<goc::core::VehicleAuxTable::Off>(16, {96, 0}),
                     std::vector<goc::core::VehicleAuxTable::Off>(16, {-96, 0})};
    }
    w.set_vehicle_aux_table(std::move(t));
    return w;
}

EntityStore& ts24_store(goc::core::World& w) { return const_cast<EntityStore&>(w.entities()); }

int ts24_cheb(int c0, int r0, int c1, int r1) {
    return std::max(std::abs(c0 - c1), std::abs(r0 - r1));
}

// A walkable gang person near (c, r), bound to the movement and order systems.
std::size_t ts24_spawn(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    EntityStore& ents = ts24_store(w);
    Entity e;
    e.id = 0xEE240000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;
    e.gang = gang;
    e.sub_x = 48;
    e.sub_y = 48;
    e.loyalty = 200;
    bool ok = false;
    for (int rad = 0; rad <= 8 && !ok; ++rad)
        for (int dy = -rad; dy <= rad && !ok; ++dy)
            for (int dx = -rad; dx <= rad && !ok; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w.movement().walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    ok = true;
                }
            }
    if (!ok) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

struct Crew {
    std::size_t car = SIZE_MAX, lead = SIZE_MAX, near_m = SIZE_MAX, far_m = SIZE_MAX;
    int dest_c = -1, dest_r = -1;
};

// A head (class 28) and two men (class 29): one beside the car, one `far` cells off; the head's
// GoTo to a rival HQ 40..120 cells away sends the crew in the head's car.
bool ts24_stage(goc::core::World& w, int far, Crew& c) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].alive &&
            all[i].gang >= 0 && all[i].driver_index1 == 0) {
            c.car = i;
            break;
        }
    if (c.car == SIZE_MAX) return false;
    const int gang = all[c.car].gang;
    const int cc = all[c.car].fine_col, cr = all[c.car].fine_row;
    for (std::size_t g = 0; g < w.gangs().size(); ++g) {
        const auto& gd = w.gangs()[g];
        if (static_cast<int>(g) == gang || gd.hq_col < 0) continue;
        const int d = ts24_cheb(gd.hq_col, gd.hq_row, cc, cr);
        if (d >= 40 && d <= 120) {
            c.dest_c = gd.hq_col;
            c.dest_r = gd.hq_row;
            break;
        }
    }
    if (c.dest_c < 0) return false;
    c.lead = ts24_spawn(w, gang, 28, cc, cr);
    c.near_m = ts24_spawn(w, gang, 29, cc, cr);
    c.far_m = ts24_spawn(w, gang, 29, cc + far, cr);
    if (c.lead == SIZE_MAX || c.near_m == SIZE_MAX || c.far_m == SIZE_MAX) return false;
    auto& es = ts24_store(w);
    es.all_mutable()[c.car].car_holder1 = static_cast<std::uint32_t>(c.lead) + 1;
    es.all_mutable()[c.lead].car_slot1 = static_cast<std::uint32_t>(c.car) + 1;
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 3;
    o.dest_col = static_cast<std::uint16_t>(c.dest_c);
    o.dest_row = static_cast<std::uint16_t>(c.dest_r);
    w.orders().assign(c.lead, o);
    w.orders().form_squad(c.lead,
                          {static_cast<std::uint32_t>(c.near_m) + 1,
                           static_cast<std::uint32_t>(c.far_m) + 1},
                          es);
    return true;
}

}  // namespace

// 0x4C3DD0 case 3 (decompile): once his door is open the head is set at the door's point
// 0x615140 (0x402F54(door), then vt+4), the car's Pos plus the part's offset at the car's facing:
// here one cell east or west of the parked car, the car's own subs. The recode set a gang head
// on a kerb ring (sub 48 / 48) and only a police squad head at his door point.
GOC_TEST(teamsched24_w51_504_a_gang_head_is_set_down_at_his_door_point) {
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts24_world();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Crew c;
    EXPECT(ts24_stage(*w, 2, c));
    if (c.car == SIZE_MAX || c.far_m == SIZE_MAX) return;
    const auto& all = w->entities().all();
    int t = 0;
    while (!all[c.lead].aboard && t < 6000) {
        w->debug_run_ticks(1);
        ++t;
    }
    EXPECT(all[c.lead].aboard);
    t = 0;
    while (w->driving().riding(c.lead) && t < 30000) {
        w->debug_run_ticks(1);
        ++t;
    }
    EXPECT(!w->driving().riding(c.lead));
    const Entity& car = all[c.car];
    const Entity& h = all[c.lead];
    const int ccol = car.fine_col, crow = car.fine_row;
    int walkable_doors = 0;
    bool at_a_door = false;
    for (int dx : {1, -1}) {
        if (!w->movement().walkable(ccol + dx, crow)) continue;
        ++walkable_doors;
        if (h.fine_col == ccol + dx && h.fine_row == crow && h.sub_x == car.sub_x &&
            h.sub_y == car.sub_y)
            at_a_door = true;
    }
    std::printf("  car (%d,%d) subs (%d,%d), head (%d,%d) subs (%d,%d), walkable doors %d\n", ccol,
                crow, car.sub_x, car.sub_y, h.fine_col, h.fine_row, h.sub_x, h.sub_y,
                walkable_doors);
    if (walkable_doors == 0) { std::printf("  (skipped: no walkable door cell at the parking spot)\n"); return; }
    EXPECT(at_a_door);
}

// Isolate the class updates on a live phase-2 journey. The car is reached via
// the head's +B8 for a constable, and a class-19 agent fails the class-17 test.
GOC_TEST(teamsched25_rider_position_checks_the_class_and_the_heads_car) {
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts24_world();
    EXPECT(w.has_value());
    if (!w) return;
    Crew c;
    const bool staged = ts24_stage(*w, 2, c);
    EXPECT(staged);
    if (!staged) return;
    EntityStore& es = ts24_store(*w);
    auto& all = es.all_mutable();
    for (int t = 0; t < 6000 && !all[c.lead].aboard; ++t) w->debug_run_ticks(1);
    EXPECT_EQ(w->driving().car_goal_sub_state(c.near_m), 2);
    EXPECT_EQ(w->driving().car_goal_sub_state(c.far_m), 2);
    Entity& officer = all[c.near_m];
    Entity& agent = all[c.far_m];
    officer.raw_tag = 17;
    agent.raw_tag = 19;
    const auto car = all[c.car];
    const auto other = static_cast<std::uint8_t>(car.sub_x == 1 ? 2 : 1);
    officer.sub_x = other;
    agent.sub_x = other;
    w->driving().tick(es, w->movement());
    EXPECT_EQ(officer.fine_col, car.fine_col);
    EXPECT_EQ(officer.fine_row, car.fine_row);
    EXPECT_EQ(officer.sub_x, car.sub_x);
    EXPECT_EQ(officer.sub_y, car.sub_y);
    EXPECT_EQ(agent.sub_x, other);
}

// 0x4C42A6: cancelling a living member's goal while boarding leaves the head
// at the door. Removing that member from the live list releases the hold.
GOC_TEST(teamsched25_no_member_goal_holds_a_head_at_his_door) {
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts24_world();
    EXPECT(w.has_value());
    if (!w) return;
    Crew c;
    const bool staged = ts24_stage(*w, 2, c);
    EXPECT(staged);
    if (!staged) return;
    auto& drive = w->driving();
    auto& es = ts24_store(*w);
    for (int i = 0; i < 6000 && !drive.riding(c.far_m); ++i) w->debug_run_ticks(1);
    EXPECT(drive.riding(c.far_m));
    drive.end_ride(es, c.far_m, w->movement());
    for (int i = 0; i < 6000 && (drive.car_goal_sub_state(c.lead) != 1 ||
         drive.car_goal_sub_state(c.near_m) != 2); ++i) w->debug_run_ticks(1);
    EXPECT_EQ(drive.car_goal_sub_state(c.near_m), 2);
    for (int t = 0; t < 32; ++t) drive.tick(es, w->movement());
    EXPECT_EQ(drive.car_goal_sub_state(c.lead), 1);
    EXPECT(!drive.riding(c.far_m));
    w->orders().leave_squads(c.far_m, es);
    drive.tick(es, w->movement());
    EXPECT_EQ(drive.car_goal_sub_state(c.lead), 2);
}

// 0x4D7B90 -> 0x568CF0. An incoming Stop has no car goal.
GOC_TEST(teamsched25_squad_stop_replaces_a_members_car_goal) {
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts24_world();
    EXPECT(w.has_value());
    if (!w) return;
    Crew c;
    const bool staged = ts24_stage(*w, 6, c);
    EXPECT(staged);
    if (!staged) return;
    for (int i = 0; i < 6000 && !w->driving().riding(c.far_m); ++i) w->debug_run_ticks(1);
    EXPECT(w->driving().riding(c.far_m));
    goc::core::DefaultRng draws(6);
    w->orders().meeting_stand_4C3DD0(c.lead, {static_cast<std::uint32_t>(c.far_m) + 1},
                                     w->movement(), draws);
    EXPECT(!w->driving().riding(c.far_m));
    EXPECT(!w->movement().goto_active(c.far_m));
    EXPECT_EQ(w->entities().all()[c.far_m].vehicle_index1, 0u);
    const auto* q = w->orders().queue(c.far_m);
    EXPECT(q && q->current() && q->current()->kind == OrderKind::Stand);
    EXPECT(w->driving().riding(c.near_m));
}

// The leader and first man each have one same-cell leg (normally unflagged,
// 0x565120). Only the leader gets the special mark. A later whole-order
// copy sees that mark, unlike the independent walk of the original man.
GOC_TEST(teamsched25_door_mark_is_shared_and_survives_a_copy_and_save) {
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts24_world();
    EXPECT(w.has_value());
    if (!w) return;
    Crew c;
    const bool staged = ts24_stage(*w, 2, c);
    EXPECT(staged);
    if (!staged) return;
    auto& drive = w->driving();
    auto& es = ts24_store(*w);
    auto& all = es.all_mutable();
    auto& move = w->movement();
    // A plain, walkable square, no auxiliary offsets in this isolated embark.
    const auto col = all[c.lead].fine_col;
    const auto row = all[c.lead].fine_row;
    for (const auto i : {c.car, c.near_m, c.far_m}) {
        all[i].fine_col = col;
        all[i].fine_row = row;
    }
    all[c.lead].sub_x = 16;
    all[c.near_m].sub_x = 24;
    all[c.far_m].sub_y = 16;
    EXPECT(drive.start_squad_ride(es, c.lead, c.car, col, row, move));
    EXPECT(drive.start_squad_man_ride(es, c.near_m, c.lead, move));
    auto first = move.board_walk_goals(c.lead);
    auto second = move.board_walk_goals(c.near_m);
    EXPECT_EQ(first.size(), 1u);
    EXPECT_EQ(second.size(), 1u);
    if (first.empty() || second.empty()) return;
    EXPECT(first.back().flag);
    EXPECT(!second.back().flag);
    struct Count final : goc::core::IRng {
        int calls = 0;
        std::uint32_t next_u32() override { ++calls; return 0; }
        void seed(std::uint32_t) override {}
    } rng;
    drive.copy_member_ride(es, c.lead, c.far_m, move, rng);
    // One unflagged Y prefix rolls, the flagged X leg contributes no roll.
    EXPECT_EQ(rng.calls, move.street_quadrant(col, row, 48, 48) ? 2 : 50);
    const auto copy = move.board_walk_goals(c.far_m);
    EXPECT(!copy.empty() && copy.back().flag);
    EXPECT(drive.fetching(c.far_m));
    const auto path = goctest::temp_fixture("goc_teamsched25_495");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto loaded = ts24_world();
    EXPECT(loaded.has_value());
    if (loaded) {
        EXPECT(goc::core::load_world_state(*loaded, "Scene1", path));
        first = loaded->movement().board_walk_goals(c.lead);
        second = loaded->movement().board_walk_goals(c.near_m);
        EXPECT(!first.empty() && first.back().flag);
        EXPECT(!second.empty() && !second.back().flag);
    }
    std::error_code ec;
    fs::remove(path, ec);

    // No prefix on the head leaves the same latch for the first eligible man.
    // Both men are already approaching this car. The new lists must replace
    // those walks, rather than keeping the old door or another copy of goal 10.
    drive.end_ride(es, c.lead, move);
    all[c.lead].sub_x = 48;
    const auto before = drive.active_journeys();
    EXPECT(drive.start_squad_ride(es, c.lead, c.car, col, row, move));
    EXPECT(drive.start_squad_man_ride(es, c.near_m, c.lead, move));
    EXPECT(drive.start_squad_man_ride(es, c.far_m, c.lead, move));
    EXPECT_EQ(drive.active_journeys(), before + 1);
    EXPECT(move.board_walk_goals(c.lead).empty());
    second = move.board_walk_goals(c.near_m);
    const auto third = move.board_walk_goals(c.far_m);
    EXPECT(!second.empty() && second.back().flag);
    EXPECT(!third.empty() && !third.back().flag);
}

GOC_TEST(r7_outside_kidnap_car_redirects_before_boarding) {
    using namespace goc::core;
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts24_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->reanchor_systems();
    Crew c;
    EXPECT(ts24_stage(*w, 2, c));
    if (c.lead == SIZE_MAX) return;
    auto& es = ts24_store(*w);
    auto& all = es.all_mutable();
    auto& os = w->orders();
    auto& drive = w->driving();
    os.clear(c.lead);
    os.clear(c.near_m);
    os.clear(c.far_m);
    const auto captive = c.near_m, hood = c.far_m;
    const auto head1 = static_cast<std::uint32_t>(c.lead + 1);
    const auto victim1 = static_cast<std::uint32_t>(captive + 1);
    all[captive].raw_tag = 28;
    all[captive].gang = all[hood].gang = static_cast<std::int8_t>((all[c.lead].gang + 1) % 4);
    all[hood].head_index1 = victim1;
    all[c.lead].skills_aux[1] = 90;
    all[captive].skills_aux[1] = all[hood].skills_aux[1] = 0;
    Order grab;
    grab.kind = OrderKind::Kidnap;
    grab.target_index1 = static_cast<std::uint32_t>(hood + 1);
    grab.target_id = all[hood].id;
    grab.dest_col = static_cast<std::uint16_t>(c.dest_c);
    grab.dest_row = static_cast<std::uint16_t>(c.dest_r);
    grab.set_phase(8);
    os.assign(c.lead, grab);
    os.current_mutable(c.lead)->set_phase(8);
    for (int t = 0; t < 64 && !drive.riding(c.lead); ++t) w->debug_run_ticks(1);
    const auto* order = os.current_mutable(c.lead);
    const auto* copy = os.current_mutable(captive);
    std::printf("  car %zu captor %zu order %d phase %d target %u copy %d held %d ride %d %d\n",
                c.car,c.lead,order?int(order->kind):-1,order?order->phase():-1,
                order?order->target_index1:0,copy?int(copy->kind):-1,all[captive].arrested,
                drive.riding(c.lead),drive.riding(captive));
    EXPECT(order && order->kind == OrderKind::Kidnap && order->target_index1 == victim1);
    EXPECT(copy && copy->kind == OrderKind::ArrestEscort && copy->target_index1 == victim1);
    EXPECT(all[captive].arrested && all[captive].escort_officer == head1);
    EXPECT(drive.riding(c.lead) && drive.riding(captive) && drive.riding(hood));
    if (!drive.riding(captive)) return;
    EXPECT(all[hood].arrested);
    EXPECT_EQ(all[hood].vehicle_index1, c.car + 1);
    EXPECT_EQ(all[captive].vehicle_index1, c.car + 1);
    EXPECT_EQ(all[c.car].driver_index1, head1);
    int riding = 0;
    bool recorded = false;
    for (int tk = 0; tk < 12000 && !recorded; ++tk) {
        w->debug_run_ticks(1);
        if (drive.car_goal_sub_state(c.lead) == 2) {
            if (!riding) {
                EXPECT_EQ(drive.car_goal_sub_state(captive), 2);
                EXPECT(all[hood].aboard);
                const auto path = goctest::temp_fixture("r7_kidnap_car");
                EXPECT(save_world_state(*w, "Scene1", path));
                auto saved = ts24_world();
                EXPECT(saved.has_value());
                if (saved) {
                    EXPECT(load_world_state(*saved, "Scene1", path));
                    saved->reanchor_systems();
                    saved->debug_run_ticks(2);
                    EXPECT_EQ(saved->driving().car_goal_sub_state(captive), 2);
                    EXPECT_EQ(saved->driving().car_goal_sub_state(hood), 2);
                    EXPECT_EQ(saved->entities().all()[captive].escort_officer, head1);
                    EXPECT(!saved->orders().abductions().empty());
                }
                std::error_code ec;
                fs::remove(path, ec);
                EXPECT(all[captive].aboard && all[captive].arrested);
                EXPECT_EQ(all[c.car].driver_index1, head1);
            }
            ++riding;
        }
        for (const auto& ab : os.abductions())
            if (ab.captor_index1 == head1 && ab.captive_index1 == victim1 && ab.held)
                recorded = true;
        if (!drive.riding(c.lead) && !os.current_mutable(c.lead)) break;
    }
    std::printf("  driving %d ticks recorded %d\n", riding, recorded);
    EXPECT(riding > 0);
    EXPECT(!drive.riding(c.lead) && !drive.riding(captive) && !drive.riding(hood));
    EXPECT(!all[captive].aboard);
    EXPECT(recorded);
    w->debug_run_weekly_knowledge();
    const auto prisoner = [&](std::size_t index) {
        for (const auto& ab : os.abductions())
            if (ab.captor_index1 == head1 && ab.captive_index1 == index + 1 && ab.held &&
                ab.weeks_held == 1) return true;
        return false;
    };
    EXPECT(prisoner(captive));
    EXPECT(prisoner(hood));
}

GOC_TEST(r7_embark_unlinks_death_and_replaces_arrested_orders) {
    using namespace goc::core;
    if (!ts24_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (bool surrender : {false, true}) {
        auto w = ts24_world();
        EXPECT(w.has_value());
        if (!w) return;
        w->reanchor_systems();
        Crew c;
        const bool staged = ts24_stage(*w, 7, c);
        EXPECT(staged);
        if (!staged) return;
        auto& es = ts24_store(*w);
        auto& all = es.all_mutable();
        auto& drive = w->driving();
        const auto h1 = static_cast<std::uint32_t>(c.lead + 1);
        all[c.near_m].head_index1 = h1;
        all[c.far_m].head_index1 = h1;
        for (int i = 0; i < 6000 && drive.car_goal_sub_state(c.lead) != 1; ++i)
            w->debug_run_ticks(1);
        EXPECT_EQ(drive.car_goal_sub_state(c.lead), 1);
        EXPECT(drive.riding(c.far_m) && drive.car_goal_sub_state(c.far_m) <= 1);
        if (surrender) {
            std::size_t cop = 0;
            while (cop < all.size() && !(all[cop].raw_tag == 17 && all[cop].on_map())) ++cop;
            EXPECT(cop < all.size());
            if (cop == all.size()) return;
            auto& officer = all[cop];
            officer.fine_col = all[c.far_m].fine_col;
            officer.fine_row = all[c.far_m].fine_row;
            officer.sub_x = officer.sub_y = 48;
            officer.payroll_flags = 0;
            officer.attitude_hostility[all[c.lead].gang] = 0;
            officer.attitude_fear[all[c.lead].gang] = 0;
            all[c.lead].weapon = all[c.near_m].weapon = all[c.far_m].weapon = 0;
            all[c.far_m].wanted = true;
            w->orders().clear(cop);
            Order patrol;
            patrol.kind = OrderKind::Patrol;
            patrol.flags = kOrderAutoIssued;
            w->orders().assign(cop, patrol);
            EXPECT(w->debug_police_challenge(cop, c.far_m));
            for (auto id : {c.lead, c.far_m}) {
                EXPECT(!drive.riding(id));
                EXPECT(all[id].arrested);
                int count = 0;
                std::uint32_t target = 0;
                EXPECT(w->orders().stop12_of(id, count, target));
                EXPECT_EQ(count, 12000);
            }
            EXPECT_EQ(all[c.far_m].head_index1, h1);
        } else {
            all[c.far_m].alive = false;
        }
        bool departed = false;
        for (int tick = 0; tick < 600; ++tick) {
            w->debug_run_ticks(1);
            if (drive.car_goal_sub_state(c.lead) == 2) departed = true;
        }
        EXPECT_EQ(departed, !surrender);
        EXPECT(!drive.riding(c.far_m));
        EXPECT(drive.car_goal_sub_state(c.lead) != 1);
    }
}
