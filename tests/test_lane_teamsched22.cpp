// Lane TEAMSCHED round 22 (2026-12-18), the boarding handshake of a gang crew
// (0x4C5940 goal 10 per +0x114 man, 0x4C3DD0 case 10 the head's wait, 0x4C9A60 case 6 the
// arrival relay, 0x611300 the start gate) - -TEAMSCHED round 22.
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

bool ts22_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> ts22_world() {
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

EntityStore& ts22_store(goc::core::World& w) { return const_cast<EntityStore&>(w.entities()); }

int ts22_cheb(int c0, int r0, int c1, int r1) {
    return std::max(std::abs(c0 - c1), std::abs(r0 - r1));
}

// A walkable gang person near (c, r), bound to the movement and order systems.
std::size_t ts22_spawn(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    EntityStore& ents = ts22_store(w);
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
bool ts22_stage(goc::core::World& w, int far, Crew& c) {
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
        const int d = ts22_cheb(gd.hq_col, gd.hq_row, cc, cr);
        if (d >= 40 && d <= 120) {
            c.dest_c = gd.hq_col;
            c.dest_r = gd.hq_row;
            break;
        }
    }
    if (c.dest_c < 0) return false;
    c.lead = ts22_spawn(w, gang, 28, cc, cr);
    c.near_m = ts22_spawn(w, gang, 29, cc, cr);
    c.far_m = ts22_spawn(w, gang, 29, cc + far, cr);
    if (c.lead == SIZE_MAX || c.near_m == SIZE_MAX || c.far_m == SIZE_MAX) return false;
    auto& es = ts22_store(w);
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

// 0x4C5940 gives every man of the head's +0x114 list his own goal 10 wherever he is (no
// reach test), and 0x4C3DD0 case 10 holds the head at his door until every follower's
// goal is past phase 1. The old board_passengers took only the men within two cells at the moment
// the head's door opened and left the rest walking. 0x6152B0 (L620) then closes every door and
// 0x611300 keeps the car still until every part's phase is back at -1.
GOC_TEST(teamsched22_w51_492_far_member_walks_to_the_door_and_rides_and_the_car_waits_for_closed_doors) {
    if (!ts22_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts22_world();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Crew c;
    EXPECT(ts22_stage(*w, 9, c));
    if (c.car == SIZE_MAX || c.far_m == SIZE_MAX) return;
    const auto& all = w->entities().all();
    const int c0 = all[c.car].fine_col, r0 = all[c.car].fine_row;
    const int s0 = all[c.car].sub_x, s1 = all[c.car].sub_y;
    bool far_walked_riding = false, near_aboard_first = false;
    bool all_aboard_when_driving = false, moved_checked = false, moved_closed = true;
    bool door_opened = false;
    int t = 0;
    for (; t < 6000; ++t) {
        w->debug_run_ticks(1);
        if (w->driving().riding(c.far_m) && !all[c.far_m].aboard &&
            ts22_cheb(all[c.far_m].fine_col, all[c.far_m].fine_row, c0, r0) >= 3)
            far_walked_riding = true;
        if (all[c.near_m].aboard && !all[c.far_m].aboard) near_aboard_first = true;
        const Entity& car = all[c.car];
        for (std::size_t i = 0; i < car.aux_n && i < car.aux_phase.size(); ++i)
            if (car.aux_phase[i] > 0) door_opened = true;
        const bool moved = car.fine_col != c0 || car.fine_row != r0 || car.sub_x != s0 ||
                           car.sub_y != s1;
        if (moved && !moved_checked) {
            moved_checked = true;
            all_aboard_when_driving =
                all[c.lead].aboard && all[c.near_m].aboard && all[c.far_m].aboard;
            for (std::size_t i = 0; i < car.aux_n && i < car.aux_phase.size(); ++i)
                if (car.aux_phase[i] != -1) moved_closed = false;
            break;
        }
    }
    std::printf("  car left after %d ticks (far walked while riding %d, near first %d)\n", t,
                far_walked_riding ? 1 : 0, near_aboard_first ? 1 : 0);
    EXPECT(moved_checked);
    EXPECT(door_opened);               // the part model ran: a door swung open on the way
    EXPECT(far_walked_riding);
    EXPECT(near_aboard_first);
    EXPECT(all_aboard_when_driving);   // no car start until the far man is in
    EXPECT(moved_closed);              // 0x611300: no move with a part not closed
}

// 0x4C3DD0 0x4C9A60 case 6: at the arrival every rider's goal 10 goes to
// phase 3 and he steps out at his own door; the head's set-down waits while any follower's goal is
// still goal 10, so the head steps out last. The old alight_passengers set every rider down on a
// kerb ring in the head's own set-down call.
GOC_TEST(teamsched22_w51_492_head_steps_out_after_every_rider) {
    if (!ts22_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = ts22_world();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Crew c;
    EXPECT(ts22_stage(*w, 4, c));
    if (c.car == SIZE_MAX || c.far_m == SIZE_MAX) return;
    const auto& all = w->entities().all();
    int t = 0;
    while (!(all[c.lead].aboard && all[c.near_m].aboard && all[c.far_m].aboard) && t < 6000) {
        w->debug_run_ticks(1);
        ++t;
    }
    EXPECT(all[c.lead].aboard && all[c.near_m].aboard && all[c.far_m].aboard);
    bool head_out_first = false, riders_out = false;
    t = 0;
    while (w->driving().riding(c.lead) && t < 30000) {
        w->debug_run_ticks(1);
        ++t;
        if (!all[c.lead].aboard && (all[c.near_m].aboard || all[c.far_m].aboard))
            head_out_first = true;
        if (!all[c.near_m].aboard && !all[c.far_m].aboard) riders_out = true;
    }
    std::printf("  ride ended after %d ticks\n", t);
    EXPECT(!w->driving().riding(c.lead));
    EXPECT(!head_out_first);
    EXPECT(riders_out);
    EXPECT(!all[c.near_m].aboard && !all[c.far_m].aboard);
    EXPECT(all[c.near_m].on_map() && all[c.far_m].on_map());
    EXPECT_EQ(all[c.near_m].vehicle_index1, 0u);
    EXPECT_EQ(all[c.far_m].vehicle_index1, 0u);
}
