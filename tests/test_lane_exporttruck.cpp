// Lane exporttruck (1.4), the goods ledger's export deliveries.
// Static reads of (no retail run); -EXPORTTRUCK.
//
// The team commit 0x48FF60 (@0x4907CE walk, @0x490805-@0x490872) runs 0x41D830 / 0x41D930 /
// 0x41DA30 on each Export copy's tile: crates = stock / 100, the nearer of the station
// (+0x24C2) and the docks (+0x24C8) with one game draw on a tie, the stock taken, and
// 0x41DB30(tile, dest, good, crates, 1) puts them on trucks ((crates + 31) >> 5; round 21: the vans
// at the head of the van list +0x23C, then new vans). The order 0x4CB340 only drives such a truck (0x41FBD0) and unloads it
// (0x41FD70 -> 0x41E140 -> the per-good update 0x41F3D0, whose kind-8 arm books a flag-4 load
// into the sale pool +0x7C).

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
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
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> scene(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A flat 2 x 2-block grid: the station centre (2,2) type 8, a lot (7,2) type 1, a business
// master (2,7) type 3 and a type-5 tile (7,7).
CityGrid sale_grid() {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < 4; ++blk) {
        const std::uint32_t bc = blk % 2, br = blk / 2;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            if (sub == 12) {
                c.type = blk == 0 ? 8 : blk == 1 ? 1 : blk == 2 ? 3 : 5;
                if (blk == 0) c.civic_kind = 10;
            }
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return CityGrid::from_generated(2, 2, std::move(cells), {}, {});
}

SupplyContract sale_item(int good, int crates, int col, int row) {
    SupplyContract sc;
    sc.commodity = static_cast<std::uint8_t>(good);
    sc.to_sale = true;
    sc.cases = static_cast<std::uint8_t>(crates);
    sc.col = static_cast<std::uint16_t>(col);
    sc.row = static_cast<std::uint16_t>(row);
    sc.truck1 = 1;
    return sc;
}

}  // namespace

// 0x41E140 + 0x41F3D0's switch on the `to` tile for a flag-4 item: kind 8 books 100 x crates
// into the sale pool (LABEL_25, this[31 + k]); kind 1 refuses (0x10, and the second count
// books it back into the carry pool +0x64 + 4k); kind 3 needs an open front with a controller;
// any other kind keeps the goods (1, nothing booked); a released item (no truck) is 1.
GOC_TEST(exporttruck_sale_item_counts_by_the_to_tiles_kind) {
    CityGrid grid = sale_grid();
    GangDef gd;
    SupplyContract st = sale_item(0, 3, 2, 2);
    EXPECT(goc::core::goods_count(gd, 0, st, &grid, nullptr));
    EXPECT_EQ(gd.depot.for_sale[0], 300);
    EXPECT(!st.turned);

    SupplyContract lot = sale_item(1, 2, 7, 2);
    EXPECT(!goc::core::goods_count(gd, 0, lot, &grid, nullptr));
    EXPECT(lot.turned);
    EXPECT_EQ(gd.depot.carry[1], 0);
    EXPECT(goc::core::goods_count(gd, 0, lot, &grid, nullptr));   // 0x41E260: counted again
    EXPECT_EQ(gd.depot.carry[1], 200);
    EXPECT_EQ(gd.depot.for_sale[1], 0);

    SupplyContract front = sale_item(2, 1, 2, 7);
    EXPECT(!goc::core::goods_count(gd, 0, front, &grid, nullptr));   // no controller
    Cell* biz = grid.at_mutable(2, 7);
    biz->runner_entity = 1;
    SupplyContract front2 = sale_item(2, 1, 2, 7);
    EXPECT(goc::core::goods_count(gd, 0, front2, &grid, nullptr));
    EXPECT_EQ(gd.depot.for_sale[2], 100);

    const auto pools = gd.depot;
    SupplyContract other = sale_item(0, 4, 7, 7);
    EXPECT(goc::core::goods_count(gd, 0, other, &grid, nullptr));   // kind 5: kept, nothing
    EXPECT(gd.depot.for_sale == pools.for_sale && gd.depot.carry == pools.carry &&
           gd.depot.fresh == pools.fresh);
    SupplyContract gone = sale_item(0, 4, 2, 2);
    gone.released = true;
    EXPECT(goc::core::goods_count(gd, 0, gone, &grid, nullptr));
    EXPECT(gd.depot.for_sale == pools.for_sale);
}

// The export pass on a warehouse tile: whole crates leave (stock % 100 stays), one item per
// truck with good | 4, crates, from = the tile, to = the nearer anchor; 41 crates take two
// trucks of 21 and 20 (0x41DB30: n = (41 + 31) >> 5, the remainder spread +1 from the first).
GOC_TEST(exporttruck_week_start_puts_the_crates_on_trucks_for_the_nearer_end) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(1);
    int sc = -1, sr = -1, dc = -1, dr = -1;
    const bool hs = w->debug_export_anchor(false, sc, sr);
    const bool hd = w->debug_export_anchor(true, dc, dr);
    std::printf("  station %d (%d,%d), docks %d (%d,%d)\n", hs, sc, sr, hd, dc, dr);
    EXPECT(hs || hd);
    if (!hs && !hd) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* wh = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.type != 6) continue;
        const int tx = c.fine_col, ty = c.fine_row;
        const int ds = (tx - sc) * (tx - sc) + (ty - sr) * (ty - sr);
        const int dd = (tx - dc) * (tx - dc) + (ty - dr) * (ty - dr);
        if (hs && hd && ds == dd) continue;   // a tie draws: not this pin
        wh = &c;
        break;
    }
    EXPECT(wh != nullptr);
    if (!wh) return;
    const int tx = wh->fine_col, ty = wh->fine_row;
    bool docks = !hs;
    if (hs && hd)
        docks = (tx - dc) * (tx - dc) + (ty - dr) * (ty - dr) <
                (tx - sc) * (tx - sc) + (ty - sr) * (ty - sr);
    const int ex = docks ? dc : sc, ey = docks ? dr : sr;
    wh->biz_stock_liquor = 350;
    wh->biz_stock_stolen = 120;
    wh->biz_stock_cfeit = 40;
    const auto& gd = w->gangs()[0];
    const std::size_t n0 = gd.depot.contracts.size();
    const std::vector<std::uint32_t> vans0 = w->traffic().van_list();
    w->debug_export_week_start(0, wh->fine_col, wh->fine_row);
    EXPECT_EQ(static_cast<int>(wh->biz_stock_liquor), 50);
    EXPECT_EQ(static_cast<int>(wh->biz_stock_stolen), 20);
    EXPECT_EQ(static_cast<int>(wh->biz_stock_cfeit), 40);
    EXPECT_EQ(gd.depot.contracts.size(), n0 + 2);
    if (gd.depot.contracts.size() != n0 + 2) return;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < 2; ++i) {
        const SupplyContract& it = gd.depot.contracts[n0 + i];
        EXPECT_EQ(static_cast<int>(it.commodity), static_cast<int>(i));
        EXPECT_EQ(static_cast<int>(it.cases), i == 0 ? 3 : 1);
        EXPECT(it.to_sale);
        EXPECT(!it.turned && !it.released);
        EXPECT_EQ(static_cast<int>(it.from_col), tx);
        EXPECT_EQ(static_cast<int>(it.from_row), ty);
        EXPECT_EQ(static_cast<int>(it.col), ex);
        EXPECT_EQ(static_cast<int>(it.row), ey);
        EXPECT(it.truck1 != 0 && it.truck1 <= all.size());
        if (it.truck1 != 0 && it.truck1 <= all.size()) {
            // Round 21: a van (tag 12) off the head of +0x23C (0x41DB30), in list order.
            EXPECT_EQ(static_cast<int>(all[it.truck1 - 1].raw_tag), 12);
            EXPECT(all[it.truck1 - 1].kind == EntityKind::Vehicle);
            if (vans0.size() > i) EXPECT_EQ(it.truck1, vans0[i] + 1);
        }
    }
    if (vans0.size() >= 2) EXPECT_EQ(w->traffic().van_list().size(), vans0.size() - 2);
    EXPECT(gd.depot.contracts[n0].truck1 != gd.depot.contracts[n0 + 1].truck1);
    wh->biz_stock_liquor = 4100;
    w->debug_export_week_start(0, wh->fine_col, wh->fine_row);
    EXPECT_EQ(static_cast<int>(wh->biz_stock_liquor), 0);
    EXPECT_EQ(gd.depot.contracts.size(), n0 + 4);
    if (gd.depot.contracts.size() == n0 + 4) {
        EXPECT_EQ(static_cast<int>(gd.depot.contracts[n0 + 2].cases), 21);
        EXPECT_EQ(static_cast<int>(gd.depot.contracts[n0 + 3].cases), 20);
    }
}

// The destination pick draws once on a tie only (0x408D96(0x13A + k) & 1 added to the docks'
// distance), and a tile with nothing to send still picks: a tile equidistant from the two
// anchors moves the world stream three times (three goods), a nearer one not at all.
GOC_TEST(exporttruck_a_tie_costs_one_draw_a_good) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    // Scene1's anchors admit no equidistant tile (an odd half-difference): the first stock scene
    // with a station, docks and a tie tile is used.
    std::optional<World> w;
    int sc = -1, sr = -1, dc = -1, dr = -1;
    const Cell* tie = nullptr;
    for (int k = 1; k <= 10 && !tie; ++k) {
        const std::string name = "Scene" + std::to_string(k);
        w = scene(name.c_str());
        if (!w || !w->grid()) continue;
        if (!w->debug_export_anchor(false, sc, sr) || !w->debug_export_anchor(true, dc, dr))
            continue;
        for (const Cell& c : w->grid()->cells()) {
            if (c.type == 6) continue;   // no crates anywhere: only the pick runs
            const int tx = c.fine_col, ty = c.fine_row;
            if ((tx - sc) * (tx - sc) + (ty - sr) * (ty - sr) ==
                (tx - dc) * (tx - dc) + (ty - dr) * (ty - dr)) {
                tie = &c;
                break;
            }
        }
        if (tie)
            std::printf("  %s: station (%d,%d), docks (%d,%d), tie (%u,%u)\n", name.c_str(), sc,
                        sr, dc, dr, tie->fine_col, tie->fine_row);
    }
    if (!w || !w->grid() || !tie) { std::printf("  (no stock scene with a tie tile)\n"); return; }
    if (w->debug_rng_state() == 0) { std::printf("  (skipped: no stream state)\n"); return; }
    const Cell* near = nullptr;
    for (const Cell& c : w->grid()->cells()) {
        if (c.type == 6) continue;
        const int tx = c.fine_col, ty = c.fine_row;
        if ((tx - sc) * (tx - sc) + (ty - sr) * (ty - sr) !=
            (tx - dc) * (tx - dc) + (ty - dr) * (ty - dr)) {
            near = &c;
            break;
        }
    }
    EXPECT(near != nullptr);
    if (near) {
        const std::uint64_t s0 = w->debug_rng_state();
        w->debug_export_week_start(0, near->fine_col, near->fine_row);
        EXPECT_EQ(w->debug_rng_state(), s0);
    }
    const std::uint64_t s1 = w->debug_rng_state();
    w->debug_export_week_start(0, tie->fine_col, tie->fine_row);
    EXPECT(w->debug_rng_state() != s1);
}

// The Export order drives the truck waiting at its warehouse to the item's `to` and unloads it
// there (0x4CB340 ph1 0x41FBD0, ph2 0x41FD70): a station-bound load is booked into the sale
// pool at once and the truck released; a second Export at the same tile finds no live truck
// (retail crashes, GD1; the recode fails the order) and moves nothing. Round 21: the planning end's
// flush (0x41FA80 -> 0x618A20, a6 = the export flag) leaves the van waiting on a kind-2 node (+8 0)
// with errand 4; released, it is back at the tail of the van list (0x422100).
GOC_TEST(exporttruck_the_order_drives_the_waiting_truck_and_unloads_it) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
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
    {
        auto& tr = const_cast<goc::core::TrafficSystem&>(w->traffic());
        const goc::core::VehicleMoverState* m = tr.truck_mover(item.truck1 - 1);
        EXPECT(m != nullptr);
        if (m) {
            EXPECT(m->errand_present && m->errand_tag == 4);
            EXPECT(!m->nodes.empty() && m->nodes.front().kind == 2 && m->nodes.front().word8 == 0);
        }
    }
    const Cell* to = grid->at(item.col, item.row);
    const bool sells = to && to->type == 8;
    std::printf("  warehouse (%u,%u) -> (%u,%u) type %d\n", wh->fine_col, wh->fine_row,
                item.col, item.row, to ? to->type : -1);

    auto& ents = const_cast<EntityStore&>(w->entities());
    Entity e;
    e.id = 0xEE7A0000u;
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
    const auto sale0 = gd.depot.for_sale;
    w->orders().assign(hood, o);
    int t = 0;
    for (; t < 12000 && w->orders().queue(hood)->has_current(); ++t) w->debug_run_ticks(1);
    std::printf("  export done after %d ticks\n", t);
    EXPECT(!w->orders().queue(hood)->has_current());
    EXPECT_EQ(gd.depot.contracts.size(), std::size_t{1});
    if (gd.depot.contracts.size() != 1) return;
    const SupplyContract& after = gd.depot.contracts[0];
    if (sells) {
        EXPECT(after.released);
        EXPECT_EQ(gd.depot.for_sale[0] - sale0[0], 200);
        EXPECT(!w->traffic().van_list().empty() &&
               w->traffic().van_list().back() == item.truck1 - 1);
    } else {
        EXPECT(!after.released);
        EXPECT(after.turned);
        EXPECT(gd.depot.for_sale == sale0);
    }
    // The truck is gone from the tile (released) or turned back: a second Export there drives
    // nothing.
    if (sells) {
        const auto sale1 = gd.depot.for_sale;
        w->orders().assign(hood, o);
        for (t = 0; t < 12000 && w->orders().queue(hood)->has_current(); ++t)
            w->debug_run_ticks(1);
        EXPECT(!w->orders().queue(hood)->has_current());
        EXPECT(gd.depot.for_sale == sale1);
    }
}
