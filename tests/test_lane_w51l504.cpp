// W51L504 pins: (0x615B90's weekly re-seat, the persistent target +0x12C, the walker stop
// block gone) and (A heading +0x4A / +0x4B, B the 0x615140 door point, C the loaded part
// block). Retail anchors are in the test bodies.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/move/vehicle_aux.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// Every draw returns `value`; counts them. `first_n` draws return `first_value` instead.
class ScriptRng : public goc::core::IRng {
public:
    explicit ScriptRng(std::uint32_t value, int first_n = 0, std::uint32_t first_value = 0)
        : value_(value), first_n_(first_n), first_value_(first_value) {}
    std::uint32_t next_u32() override {
        const std::uint32_t v = draws < first_n_ ? first_value_ : value_;
        ++draws;
        return v;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::uint32_t value_;
    int first_n_;
    std::uint32_t first_value_;
};

// The target +0x12C. Re-pinned at the flip (gaptraffic r12): the retail mover's own (the reseat
// reads it there) and its agent mirror.
void set_target(goc::core::TrafficSystem& t, std::size_t k, std::uint16_t col, std::uint16_t row) {
    t.set_car_target(k, col, row);
    auto& tg = t.car_mover_mutable(k).target;
    tg.col = col;
    tg.row = row;
}

void clear_targets(goc::core::TrafficSystem& t) {
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) set_target(t, k, 0xFFFF, 0xFFFF);
}

// The reseat's other draws (gaptraffic r12): 0x615B90 L94 calls 0x6145C0 (thunk 0x403012), which
// draws rand(0x2F2) for a new stop-short gap when the rebuilt lookahead finds no leader. Counted
// after the walk over the cars whose tag is `tag` (0 = every car).
int no_leader_draws(const goc::core::TrafficSystem& t, const goc::core::EntityStore& es, std::uint8_t tag = 0) {
    const goc::core::TrafficMoverWorld* rw = t.retail_mover_world();
    if (!rw) return 0;
    int n = 0;
    for (std::size_t k = 0; k < t.vehicle_count() && k < rw->leaders().size(); ++k)
        // r18 / r19 re-stage: 0x65FA00 walks no gang or police car (on the mover since rounds 18 / 19).
        if (rw->leaders()[k] < 0 && !(t.car_is_gang(k) || t.car_is_police(k)) && (tag == 0 || es.all()[t.car_entity(k)].raw_tag == tag)) ++n;
    return n;
}

bool mounted(const goc::core::TrafficSystem& t, std::size_t k) { return (t.car_mover(k).flags54 & 4u) != 0; }

// The first cell whose shape (+0x29) is `shape`, type 0 (a road-net cell, so 0x607B10 does not
// leave the sub draw early), not holding a car.
bool find_cell(const goc::core::CityGrid& g, int shape, int& col, int& row) {
    for (std::uint32_t r = 8; r + 8 < g.fine_height(); ++r)
        for (std::uint32_t c = 8; c + 8 < g.fine_width(); ++c) {
            const goc::core::Cell* cell = g.at(c, r);
            if (cell && cell->type == 0 && cell->shape == shape) {
                col = static_cast<int>(c);
                row = static_cast<int>(r);
                return true;
            }
        }
    return false;
}

}  // namespace

// 0x615B90: a car with a target is set down at it, subs and heading by the cell's +0x29
// code (0 / 8 (52, 48) n/2; 1 / 9 (44, 48) 0; 2 / A (48, 52) 3n/4; 3 / B (48, 44) n/4), its route
// freed; rand 0x275 / 0x276 draw before the stop draw 0x2F4 (L104).
GOC_TEST(w51_k21_reseat_moves_car_to_target_seat) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    EXPECT(t.vehicle_count() > 1);
    const std::size_t nc = t.vehicle_count() - (t.gang_car_count() + t.police_car_count());   // r18: 0x65FA00 walks no gang car
    struct Want { int shape, sx, sy, heading; };
    const Want wants[4] = {{0, 52, 48, 8}, {1, 44, 48, 0}, {2, 48, 52, 12}, {3, 48, 44, 4}};
    for (const Want& wn : wants) {
        int c = 0, r = 0;
        if (!find_cell(*w->grid(), wn.shape, c, r)) { EXPECT(false); continue; }
        clear_targets(t);
        set_target(t, 0, static_cast<std::uint16_t>(c), static_cast<std::uint16_t>(r));
        ScriptRng zero(0);   // 0x275 / 0x276 -> 72; 0x2F4 % 7 == 0 -> stopped
        t.weekly_reseat_walk(store, zero);
        const auto& e = store.all()[t.car_entity(0)];
        EXPECT_EQ(static_cast<int>(e.fine_col), c);
        EXPECT_EQ(static_cast<int>(e.fine_row), r);
        EXPECT_EQ(static_cast<int>(e.sub_x), wn.sx);
        EXPECT_EQ(static_cast<int>(e.sub_y), wn.sy);
        EXPECT_EQ(static_cast<int>(e.facing), wn.heading);
        EXPECT_EQ(static_cast<int>(e.heading_off), 0);
        EXPECT(t.car_stopped(0) != mounted(t, 0));   // 0x615B90 L96: a mounted car never stops
        EXPECT(t.car_mover(0).nodes.empty());
        // 2 sub draws + 1 stop draw for car 0, one stop draw for every other car, and 0x6145C0's
        // gap draw for every car with no leader.
        EXPECT_EQ(zero.draws, static_cast<int>(nc) + 2 + no_leader_draws(t, store));
    }
}

// 0x615B90 L47 / L104: no target (+0x12C = -1) -> the car stays where it is, one draw.
GOC_TEST(w51_k21_reseat_no_target_stays_one_draw) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    clear_targets(t);
    const std::vector<goc::core::Entity> before = store.all();
    std::vector<bool> was_stopped;   // a stopped car that rolls "go" is anchored on its lane (CHOICE)
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) was_stopped.push_back(t.car_stopped(k));
    ScriptRng one(1);   // 1 % 7 != 0: nobody stops
    t.weekly_reseat_walk(store, one);
    EXPECT_EQ(one.draws, static_cast<int>(t.vehicle_count() - (t.gang_car_count() + t.police_car_count())) + no_leader_draws(t, store));
    EXPECT_EQ(t.stopped_count(), std::size_t{0});
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) {
        const auto& a = before[t.car_entity(k)];
        const auto& b = store.all()[t.car_entity(k)];
        EXPECT(a.fine_col == b.fine_col && a.fine_row == b.fine_row);
        if (!was_stopped[k]) EXPECT(a.sub_x == b.sub_x && a.sub_y == b.sub_y);
    }
}

// 0x65FA00 @0x660408-0x6604FA: the van list (tag 12) is walked before the car list (tag 13).
GOC_TEST(w51_k21_walk_order_vans_then_cars) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    clear_targets(t);
    // r18 re-stage: the gang cars (after the ambient ones on the mover's list) are not on the
    // city's lists 0x65FA00 walks. gaptraffic r21 re-stage: pass 1 walks the van list +0x23C itself
    // (TrafficSystem::van_list, @0x660408), so the old fixture's retag of the last car into a van
    // (a class change no retail object makes; that car was on neither list after it) is gone: the
    // vans of +0x23C must all be walked before any car of +0x25C.
    const int vans = static_cast<int>(t.van_list().size());
    EXPECT(vans > 0);
    // Pass 1's draws: a roll per van plus 0x6145C0's gap draw per van with no leader (gaptraffic r12),
    // counted on a copy (the walk's leaders do not depend on the draws).
    int pass1 = vans, mounted_vans = 0;
    {
        goc::core::TrafficSystem t2 = t;
        goc::core::EntityStore s2 = store;
        ScriptRng dry(1);
        t2.weekly_reseat_walk(s2, dry);
        pass1 += no_leader_draws(t2, s2, 12);
    }
    for (std::size_t k = 0; k < t.vehicle_count(); ++k)
        if (!(t.car_is_gang(k) || t.car_is_police(k)) && store.all()[t.car_entity(k)].raw_tag == 12 && mounted(t, k)) ++mounted_vans;
    ScriptRng rng(1, pass1, 0);   // pass 1's draws all 0 (the vans stop), the rest do not
    t.weekly_reseat_walk(store, rng);
    int stopped_vans = 0, stopped_cars = 0;
    for (std::size_t k = 0; k < t.vehicle_count(); ++k) {
        if (!t.car_stopped(k) || (t.car_is_gang(k) || t.car_is_police(k))) continue;
        (store.all()[t.car_entity(k)].raw_tag == 12 ? stopped_vans : stopped_cars)++;
    }
    EXPECT_EQ(stopped_vans, vans - mounted_vans);
    EXPECT_EQ(stopped_cars, 0);
}

// 0x611300 @0x61151E-0x61152A: a stopped vehicle returns before the part stepper (L268).
GOC_TEST(w51_k21_stopped_car_parts_frozen) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    clear_targets(t);
    // gaptraffic r12: an unmounted car (0x615B90 L96 never stops a mounted one).
    std::size_t k0 = 0;
    while (k0 + 1 < t.vehicle_count() && mounted(t, k0)) ++k0;
    std::printf("  car %zu (car 0 mounted %d)\n", k0, mounted(t, 0) ? 1 : 0);
    const auto& e0 = store.all()[t.car_entity(k0)];
    goc::core::VehicleAuxTable tab;
    tab.max.assign(e0.sprite_row + 1u, {});
    tab.max[e0.sprite_row].assign(1, std::vector<std::uint8_t>(16, 3));
    w->set_vehicle_aux_table(tab);
    auto& e = store.all_mutable()[t.car_entity(k0)];
    goc::core::aux_init(e, tab);
    ScriptRng zero(0);   // everything stops
    t.weekly_reseat_walk(store, zero);
    EXPECT(t.car_stopped(k0));
    e.aux_dir[0] = 1;
    w->step_vehicle_aux();
    EXPECT_EQ(static_cast<int>(e.aux_phase[0]), -1);
    ScriptRng one(1);    // everything rolls clear
    t.weekly_reseat_walk(store, one);
    EXPECT(!t.car_stopped(k0));
    e.aux_dir[0] = 1;
    w->step_vehicle_aux();
    EXPECT_EQ(static_cast<int>(e.aux_phase[0]), 0);
}

// The walkers carry no stop bit any more: the weekly walk draws only for the vehicle lists
// (retail's walkers are not on city+0x23C / +0x25C; 0x615B90 is a vehicle vt+0x34).
GOC_TEST(w51_k21_no_walker_draws) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    clear_targets(t);
    ScriptRng one(1);
    t.weekly_reseat_walk(store, one);
    EXPECT_EQ(one.draws, static_cast<int>(t.vehicle_count() - (t.gang_car_count() + t.police_car_count())) + no_leader_draws(t, store));
}

// GOCS v186: every car's target and the heading offsets ride the save.
GOC_TEST(w51_k21_target_survives_save_v186) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    clear_targets(t);
    set_target(t, 1, 123, 77);
    const std::uint32_t off_idx = t.car_entity(2);
    store.all_mutable()[off_idx].heading_off = 3;
    const std::string tmp = goctest::temp_fixture("goc_w51l504_v186");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(static_cast<int>(w2->traffic().car_target_col(1)), 123);
    EXPECT_EQ(static_cast<int>(w2->traffic().car_target_row(1)), 77);
    EXPECT_EQ(static_cast<int>(w2->traffic().car_target_col(0)), 0xFFFF);
    EXPECT_EQ(static_cast<int>(w2->entities().all()[off_idx].heading_off), 3);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x610430 the +0x12C read: a stock van loads its part block (count 2 or 3, phases
// -1, dirs 0); the rail kinds load count 0; the stock +0x12C targets are in range or 0xFFFF.
GOC_TEST(w51_pcore_aux_block_and_target_loaded) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& g = *w->grid();
    int vans = 0, rails = 0, targets = 0;
    for (const auto& e : w->entities().all()) {
        if (e.kind != goc::core::EntityKind::Vehicle) continue;
        if (e.source_section == 14 && e.raw_tag == 12) {
            ++vans;
            EXPECT(e.aux_n == 2 || e.aux_n == 3);
            for (std::size_t i = 0; i < e.aux_n; ++i) {
                EXPECT_EQ(static_cast<int>(e.aux_phase[i]), -1);
                EXPECT_EQ(static_cast<int>(e.aux_dir[i]), 0);
            }
        }
        if (e.source_section == 14 && (e.raw_tag == 8 || e.raw_tag == 9)) {
            ++rails;
            EXPECT_EQ(static_cast<int>(e.aux_n), 0);
        }
        if (e.source_section == 14 && (e.raw_tag == 12 || e.raw_tag == 13) &&
            e.target_col != 0xFFFF && e.target_row != 0xFFFF) {
            ++targets;
            EXPECT(e.target_col < g.fine_width() && e.target_row < g.fine_height());
        }
        EXPECT_EQ(static_cast<int>(e.heading_off), 0);   // every stock vehicle loads +0x4B = 0
    }
    EXPECT(vans > 0);
    EXPECT(rails > 0);
    std::printf("  scene1: %d vans, %d rail records, %d vehicles with a stored target\n", vans, rails,
                targets);
}

namespace {
goc::core::VehicleAuxTable two_part_table(std::uint16_t type) {
    goc::core::VehicleAuxTable t;
    t.max.assign(type + 1u, {});
    t.off.assign(type + 1u, {});
    t.max[type].assign(2, std::vector<std::uint8_t>(16, 4));
    t.off[type].assign(2, std::vector<goc::core::VehicleAuxTable::Off>(16));
    return t;
}
}  // namespace

// 0x615410: the side axis is x when the heading +0x4A is 0 or n/2, the offsets are read at
// the facing +0x0E. A car with facing 3 and +0x4B = 3 has heading 0.
GOC_TEST(w51_door_axis_reads_heading) {
    auto t = two_part_table(5);
    t.off[5][0][3] = {10, 0};    // part 0 on the +x side at facing 3
    t.off[5][1][3] = {-10, 0};   // part 1 on the -x side
    goc::core::Entity car;
    car.kind = goc::core::EntityKind::Vehicle;
    car.sprite_row = 5;
    car.fine_col = 20;
    car.fine_row = 20;
    car.sub_x = 48;
    car.sub_y = 48;
    car.facing = 3;
    car.heading_off = 3;
    EXPECT_EQ(static_cast<int>(goc::core::vehicle_heading(car, 16)), 0);
    goc::core::Entity person;
    person.fine_col = 21;   // east of the car: +x
    person.fine_row = 20;
    person.sub_x = 48;
    person.sub_y = 48;
    EXPECT_EQ(static_cast<int>(goc::core::aux_pick_door(car, person, t)), 0);
    goc::core::Entity west = person;
    west.fine_col = 19;
    car.aux_cursor = 0;
    EXPECT_EQ(static_cast<int>(goc::core::aux_pick_door(car, west, t)), 1);
    // The same car without the offset has heading 3: the y axis, offsets 0 -> the fallback arm.
    car.heading_off = 0;
    car.aux_cursor = 0;
    EXPECT_EQ(static_cast<int>(goc::core::vehicle_heading(car, 16)), 3);
    EXPECT_EQ(static_cast<int>(goc::core::aux_pick_door(car, person, t)), 1);
}

// 0x615140 0x609170: the car's Pos6 plus the door part's offset bytes, normalised.
GOC_TEST(w51_door_point_615140) {
    auto t = two_part_table(5);
    t.off[5][1][4] = {40, -60};
    goc::core::Entity car;
    car.kind = goc::core::EntityKind::Vehicle;
    car.sprite_row = 5;
    car.fine_col = 30;
    car.fine_row = 40;
    car.sub_x = 48;
    car.sub_y = 48;
    car.facing = 4;
    goc::core::aux_init(car, t);
    const auto p = goc::core::door_point_615140(car, 1, t);
    EXPECT_EQ(p.col, 30);
    EXPECT_EQ(p.row, 39);
    EXPECT_EQ(p.sub_x, 88);
    EXPECT_EQ(p.sub_y, 84);
    const auto q = goc::core::door_point_615140(car, 2, t);   // door >= count: the car's Pos6
    EXPECT(q.col == 30 && q.row == 40 && q.sub_x == 48 && q.sub_y == 48);
    const auto r = goc::core::door_point_615140(car, 0xFF, t);
    EXPECT(r.col == 30 && r.row == 40);
}
