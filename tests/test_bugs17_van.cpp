// The export van after a week's end.
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/move/driving.h"
#include "core/move/traffic.h"
#include "core/move/vehicle_aux.h"
#include "core/orders/order_system.h"
#include "core/police/police_squad.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/hire_page.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::GangDef;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::SupplyContract;
using goc::core::TrafficSystem;
using goc::core::World;

namespace {

std::unique_ptr<World> b79_scene(const char* name) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) return nullptr;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

}  // namespace

namespace {
// A van whose export was cut off by the week's end is one of the city's again (only with Fix Original Bugs: the
// original drops it, 0x41E260).
void b79_van_case(bool fix) {
    auto w = b79_scene("Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    if (!w->grid() || !w->traffic().retail_mover()) { EXPECT(false); return; }
    w->set_fix_original_bugs(fix);
    w->set_planning_enabled(false);
    w->debug_run_ticks(1);
    int g = 0;
    for (std::size_t i = 0; i < w->gangs().size(); ++i)
        if (w->gangs()[i].human) g = static_cast<int>(i);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* wh = nullptr;
    int door_c = -1, door_r = -1;
    for (Cell& c : grid->cells_mutable()) {
        if (c.type != 6) continue;
        for (int dy = -1; dy <= 1 && door_c < 0; ++dy)
            for (int dx = -1; dx <= 1 && door_c < 0; ++dx)
                if (w->movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    door_c = c.fine_col + dx;
                    door_r = c.fine_row + dy;
                }
        if (door_c >= 0) {
            wh = &c;
            break;
        }
    }
    EXPECT(wh != nullptr);
    if (!wh) return;
    wh->biz_stock_liquor = 200;
    wh->biz_stock_stolen = 0;
    wh->biz_stock_cfeit = 0;
    auto& gd = const_cast<GangDef&>(w->gangs()[static_cast<std::size_t>(g)]);
    gd.depot.contracts.clear();
    w->debug_export_week_start(static_cast<std::size_t>(g), wh->fine_col, wh->fine_row);
    w->debug_ledger_flush(static_cast<std::size_t>(g));
    EXPECT_EQ(gd.depot.contracts.size(), std::size_t{1});
    if (gd.depot.contracts.size() != 1) return;
    const SupplyContract item = gd.depot.contracts[0];
    const std::size_t van = item.truck1 - 1;
    auto& tr = const_cast<TrafficSystem&>(w->traffic());
    {
        const goc::core::VehicleMoverState* m = tr.truck_mover(van);
        EXPECT(m != nullptr);
        if (!m) return;
        EXPECT((m->flags54 & 4u) == 0);   // a van is not mounted until the Export takes it
        EXPECT(!m->nodes.empty() && m->nodes.front().kind == 2 && m->nodes.front().word8 == 0);
    }

    auto& ents = const_cast<EntityStore&>(w->entities());
    Entity e;
    e.id = 0xEE7B0000u;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = g;
    e.loyalty = 200;
    e.fine_col = static_cast<std::uint16_t>(door_c);
    e.fine_row = static_cast<std::uint16_t>(door_r);
    e.sub_x = 48;
    e.sub_y = 48;
    ents.add(e);
    w->movement().bind(ents);
    w->orders().bind(ents, /*preserve=*/true);
    const std::size_t hood = ents.size() - 1;
    Order o;
    o.kind = OrderKind::ExportGoods;
    o.dest_col = wh->fine_col;
    o.dest_row = wh->fine_row;
    w->orders().assign(hood, o);


    int moves = 0, t = 0;
    for (; t < 20000 && moves < 5; ++t) {
        const Entity before = w->entities().all()[van];
        w->debug_run_ticks(1);
        const Entity& v = w->entities().all()[van];
        std::uint32_t car1 = 0;
        if (w->driving().riding(hood) && w->driving().car_goal_sub_state(hood, &car1) == 2 &&
            (v.fine_col != before.fine_col || v.fine_row != before.fine_row)) ++moves;
    }
    EXPECT_EQ(moves, 5);
    const auto wk = w->week();
    w->scheduler().set_paused(false);
    w->set_ticks_per_week(1);
    for (int k = 0; k < 50 && w->week() == wk; ++k) w->advance(w->scheduler().tick_seconds());
    w->set_ticks_per_week(1000000);
    const bool listed = std::find(tr.van_list().begin(), tr.van_list().end(), static_cast<std::uint32_t>(van)) != tr.van_list().end();
    EXPECT_EQ(listed, fix);
    if (!fix) return;
    EXPECT(tr.truck_mover(van) && (tr.truck_mover(van)->flags54 & 4u) == 0);
    int cells = 0;
    std::pair<int, int> at{-1, -1};
    for (int k = 0; k < 6000; ++k) {
        w->debug_run_ticks(1);
        const Entity& v = w->entities().all()[van];
        const std::pair<int, int> p{v.fine_col, v.fine_row};
        if (p != at) {
            ++cells;
            at = p;
        }
    }
    EXPECT(cells > 10);
}
}  // namespace


GOC_TEST(b79_an_export_van_drives_on_next_week) { b79_van_case(true); }
GOC_TEST(b79_the_original_loses_the_van) { b79_van_case(false); }

// B78: at the week's end 0x7425E0 takes every squad's car off the map first, the squads' that stay on, too.
GOC_TEST(b78_a_squad_gives_its_car_back_at_the_weeks_end) {
    auto w = b79_scene("Scene1");
    if (!w) return;
    w->set_planning_enabled(false);
    w->debug_run_ticks(1);
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& squads = w->police_squads();
    std::uint32_t head = 0;
    for (std::size_t i = 0; i < ents.size() && !head; ++i) {
        const auto h = static_cast<std::uint32_t>(i) + 1;
        if (ents.all()[i].raw_tag == 17 && ents.all()[i].alive && !squads.find(h) &&
            goc::core::promote_to_squad_head(ents, squads, i, goc::core::SquadList::Guard))
            head = h;
    }
    EXPECT(head != 0);
    if (!head) return;
    Order o;
    o.kind = OrderKind::GuardLocation;
    o.dest_col = ents.all()[head - 1].fine_col;
    o.dest_row = ents.all()[head - 1].fine_row;
    w->orders().assign(head - 1, o);
    w->debug_issue_investigation_car(head);
    const std::uint32_t car = squads.find(head) ? squads.find(head)->car_index1 : 0;
    EXPECT(car != 0 && ents.all()[car - 1].alive);
    if (car == 0) return;
    w->scheduler().set_paused(false);
    const auto week = w->week();
    w->debug_run_ticks(200);
    w->set_ticks_per_week(1);
    for (int j = 0; j < 50 && w->week() == week; ++j) w->advance(w->scheduler().tick_seconds());
    EXPECT(w->week() != week);
    const auto* s = squads.find(head);
    std::printf("  the squad is there: %d\n", s != nullptr);
    EXPECT(s != nullptr);                          // it stays on
    EXPECT(!s || s->car_index1 != car || !ents.all()[car - 1].alive);
}
