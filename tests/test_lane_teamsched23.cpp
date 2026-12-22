// Lane TEAMSCHED round 23 (2026-12-18): rest, the head's per-tick door re-close
// (0x4C3DD0 case 2, @0x4C4591-@0x4C45CA) - -TEAMSCHED round 23.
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

bool ts23_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> ts23_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    // The part table (regrade12's synthetic one): four door frames, a door on each side.
    goc::core::VehicleAuxTable t;
    t.max.resize(64);
    t.off.resize(64);
    for (std::size_t ty = 0; ty < t.max.size(); ++ty) {
        t.max[ty].assign(2, std::vector<std::uint8_t>(16, 4));
        t.off[ty] = {std::vector<goc::core::VehicleAuxTable::Off>(16, {10, 10}),
                     std::vector<goc::core::VehicleAuxTable::Off>(16, {-10, -10})};
    }
    w.set_vehicle_aux_table(std::move(t));
    return w;
}

EntityStore& ts23_store(goc::core::World& w) { return const_cast<EntityStore&>(w.entities()); }

int ts23_cheb(int c0, int r0, int c1, int r1) {
    return std::max(std::abs(c0 - c1), std::abs(r0 - r1));
}

// A walkable gang person near (c, r), bound to the movement and order systems.
std::size_t ts23_spawn(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    EntityStore& ents = ts23_store(w);
    Entity e;
    e.id = 0xEE220000u + static_cast<std::uint32_t>(ents.size());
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
bool ts23_stage(goc::core::World& w, int far, Crew& c) {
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
        const int d = ts23_cheb(gd.hq_col, gd.hq_row, cc, cr);
        if (d >= 40 && d <= 120) {
            c.dest_c = gd.hq_col;
            c.dest_r = gd.hq_row;
            break;
        }
    }
    if (c.dest_c < 0) return false;
    c.lead = ts23_spawn(w, gang, 28, cc, cr);
    c.near_m = ts23_spawn(w, gang, 29, cc, cr);
    c.far_m = ts23_spawn(w, gang, 29, cc + far, cr);
    if (c.lead == SIZE_MAX || c.near_m == SIZE_MAX || c.far_m == SIZE_MAX) return false;
    auto& es = ts23_store(w);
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

// 0x4C3DD0 case 2 (@0x4C4591-@0x4C45CA): while his goal 10 is in phase 2 the head's update calls
// 0x6152B0 (every part's dir := -1) each tick unless he is a captive. A door left swinging open
// on the car (here forced open once the car is moving) is shut again on the next tick.
GOC_TEST(teamsched23_w51_492_head_recloses_every_door_each_drive_tick) {
    if (!ts23_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts23_world();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Crew c;
    EXPECT(ts23_stage(*w, 2, c));
    if (c.car == SIZE_MAX || c.far_m == SIZE_MAX) return;
    const auto& all = w->entities().all();
    const int c0 = all[c.car].fine_col, r0 = all[c.car].fine_row;
    int t = 0;
    bool moving = false;
    for (; t < 6000 && !moving; ++t) {
        w->debug_run_ticks(1);
        moving = all[c.car].fine_col != c0 || all[c.car].fine_row != r0;
    }
    EXPECT(moving);
    if (!moving || all[c.car].aux_n == 0xFF || all[c.car].aux_n == 0) return;
    EXPECT(w->driving().riding(c.lead));
    ts23_store(*w).all_mutable()[c.car].aux_dir[0] = 1;   // a door starts to swing open
    w->debug_run_ticks(1);
    EXPECT(all[c.car].aux_dir[0] != 1);
}
