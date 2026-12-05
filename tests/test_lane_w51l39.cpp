// L39 (street_movement): in-cell lane route, Lot spiral / forwarding.
//
// 0x565120's axis rule (@0x565182-@0x52523C) is MovementSystem::lane_route_cell, via
// PedRouter::leg, on the post cell. 0x6071E0 0x607530 relocate a Lot
// by the 200 x 160 0x60AD60 spiral with predicate 0x60DB10 (the probed cell written into the
// caller's Pos6, 1 while it has no own door: ring_walk with hit = own_door), then GetType 1..10;
// the GetType reads (front gate, centre arm, door neighbour) and vt+0x58 / vt+0x60 go through
// type_cell (only the part class forwards).

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/map/ring_walk.h"
#include "core/move/civilian_director.h"
#include "core/move/ped_router.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CellClass;
using goc::core::CityGrid;
using goc::core::MovementSystem;
using goc::core::World;

namespace {

bool l39_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool l39_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

class L39ZeroRng final : public goc::core::IRng {
public:
    std::uint32_t next_u32() override { return 0; }
    void seed(std::uint32_t) override {}
};

bool l39_centre(const Cell& c) { return c.fine_col % 5 == 2 && c.fine_row % 5 == 2; }

bool l39_same(const goc::core::CivilianDirector::DoorPoint& a,
              const goc::core::CivilianDirector::DoorPoint& b) {
    return a.col == b.col && a.row == b.row && a.sub_x == b.sub_x && a.sub_y == b.sub_y;
}

// A non-centre, non-part building cell with no own door, and the first cell of the Lot spiral
// (ring_walk order) that has one.
struct L39Lot {
    Cell* lot = nullptr;
    int hit_col = -1, hit_row = -1;
};

L39Lot l39_find_lot(World& w) {
    L39Lot r;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    for (const Cell& cc : grid.cells()) {
        if (cc.type < 3 || cc.type > 10 || l39_centre(cc)) continue;
        if (cc.cls == CellClass::BusinessB) continue;
        if (civ.own_door(cc.fine_col, cc.fine_row, w.movement())) continue;
        int hc = -1, hr = -1;
        const bool found = goc::core::ring_walk(cc.fine_col, cc.fine_row, 200, 160, [&](int x, int y) {
            hc = x;
            hr = y;
            return civ.own_door(x, y, w.movement());
        });
        if (!found) continue;
        const Cell* h = grid.at(static_cast<std::uint32_t>(hc), static_cast<std::uint32_t>(hr));
        if (!h || h->type == 1) continue;
        r.lot = grid.at_mutable(cc.fine_col, cc.fine_row);
        r.hit_col = hc;
        r.hit_row = hr;
        return r;
    }
    return r;
}

}  // namespace

// A Lot with no own door of its own is relocated by the spiral to the first own-door
// cell and scans from there (0x6071E0). Red before: a Lot was doorless (false, no draw).
GOC_TEST(w51_416_lot_door_scan_spirals_to_the_nearest_own_door_cell) {
    if (!l39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l39_load(w, "Scene1"));
    if (!w.grid()) return;
    const L39Lot r = l39_find_lot(w);
    EXPECT(r.lot != nullptr);
    if (!r.lot) return;
    const auto& civ = w.civilians();
    std::printf("  staged Lot (%u,%u); spiral hit (%d,%d)\n", r.lot->fine_col, r.lot->fine_row,
                r.hit_col, r.hit_row);
    r.lot->type = 1;   // staged: the building cell as a Lot (its door table untouched)
    EXPECT(r.lot->type == 1);
    EXPECT(civ.has_door(r.lot->fine_col, r.lot->fine_row, w.movement()));
    L39ZeroRng a, b;
    goc::core::CivilianDirector::DoorPoint lot_pt, hit_pt;
    EXPECT(civ.door_exit(r.lot->fine_col, r.lot->fine_row, w.movement(), a, lot_pt));
    EXPECT(civ.door_exit(r.hit_col, r.hit_row, w.movement(), b, hit_pt));
    EXPECT(l39_same(lot_pt, hit_pt));
}

// A Lot that has its own door passes the front gate on itself and the spiral's first
// probe is the Lot: same door point as the unstaged building cell.
GOC_TEST(w51_416_lot_with_its_own_door_keeps_its_cell) {
    if (!l39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l39_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    Cell* c = nullptr;
    for (const Cell& cc : grid.cells()) {
        if (cc.type < 3 || cc.type > 10 || l39_centre(cc) || cc.cls == CellClass::BusinessB)
            continue;
        if (!civ.own_door(cc.fine_col, cc.fine_row, w.movement())) continue;
        c = grid.at_mutable(cc.fine_col, cc.fine_row);
        break;
    }
    EXPECT(c != nullptr);
    if (!c) return;
    L39ZeroRng a, b;
    goc::core::CivilianDirector::DoorPoint before, after;
    EXPECT(civ.door_exit(c->fine_col, c->fine_row, w.movement(), a, before));
    c->type = 1;
    EXPECT(civ.door_exit(c->fine_col, c->fine_row, w.movement(), b, after));
    EXPECT(l39_same(before, after));
}

// 0x607530: the same spiral on the gang AI's door point.
GOC_TEST(w51_416_gang_door_lot_spiral) {
    if (!l39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l39_load(w, "Scene1"));
    if (!w.grid()) return;
    const L39Lot r = l39_find_lot(w);
    EXPECT(r.lot != nullptr);
    if (!r.lot) return;
    const auto& civ = w.civilians();
    r.lot->type = 1;
    L39ZeroRng a, b;
    goc::core::CivilianDirector::DoorPoint lot_pt, hit_pt;
    EXPECT(civ.gang_door(r.lot->fine_col, r.lot->fine_row, 0, w.movement(), a, lot_pt));
    EXPECT(civ.gang_door(r.hit_col, r.hit_row, 0, w.movement(), b, hit_pt));
    EXPECT(l39_same(lot_pt, hit_pt));
}

// The front gate reads GetType through the master for a part (0x6B79A0): a part whose own type
// byte is staged to 0 still scans (its master is type 3). Red before: door_cell read the
// part's own byte.
GOC_TEST(w51_416_door_cell_reads_gettype_through_the_master) {
    if (!l39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l39_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    Cell* part = nullptr;
    for (const Cell& cc : grid.cells()) {
        if (cc.cls != CellClass::BusinessB || (cc.master_col == 0xFFFF && cc.master_row == 0xFFFF))
            continue;
        if (l39_centre(cc)) continue;
        const Cell* m = grid.at(cc.master_col, cc.master_row);
        if (!m || m->type < 3 || m->type > 10) continue;
        if (!civ.own_door(cc.fine_col, cc.fine_row, w.movement())) continue;
        part = grid.at_mutable(cc.fine_col, cc.fine_row);
        break;
    }
    EXPECT(part != nullptr);
    if (!part) return;
    part->type = 0;
    EXPECT(civ.has_door(part->fine_col, part->fine_row, w.movement()));
    L39ZeroRng rng;
    goc::core::CivilianDirector::DoorPoint pt;
    EXPECT(civ.door_exit(part->fine_col, part->fine_row, w.movement(), rng, pt));
}

// vt+0x58 / vt+0x60 forward only in the part class (0x6B7AB0 / 0x6B7AD0). A staged non-part
// cell (class not BusinessB) with a master link answers from its own runner / racket words.
// Red before: any master link forwarded.
GOC_TEST(w51_416_gang_holds_forwards_only_the_part_class) {
    if (!l39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l39_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    Cell* a = nullptr;
    Cell* m = nullptr;
    for (const Cell& cc : grid.cells()) {
        if (cc.cls == CellClass::BusinessB || cc.type < 3 || cc.type > 10) continue;
        if (cc.kind_code < 1 || cc.kind_code > 10) continue;
        Cell* mc = grid.at_mutable(cc.fine_col, cc.fine_row);
        if (!a) { a = mc; continue; }
        m = mc;
        break;
    }
    EXPECT(a && m);
    if (!a || !m) return;
    a->runner_gang = -1;
    a->racket_gang = -1;
    m->runner_gang = 3;
    m->racket_gang = -1;
    a->master_col = m->fine_col;
    a->master_row = m->fine_row;
    EXPECT(!civ.gang_holds(*a, 3));   // not a part: its own words (none)
    a->cls = CellClass::BusinessB;
    EXPECT(civ.gang_holds(*a, 3));    // a part forwards to the master
}

// PedRouter::leg's rule on the post cell. Building cell: |dy| > |dx| picks y first
// where the default would pick x first; a plain cell keeps the default; and over the whole
// grid the member equals the router's leg reversed into walk order.
GOC_TEST(w51_410_in_cell_route_follows_0x565120_axis_rule) {
    if (!l39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l39_load(w, "Scene1"));
    if (!w.grid()) return;
    const auto& grid = *w.grid();
    const MovementSystem& mv = w.movement();
    int building = -1, plain = -1, differ = 0, checked = 0;
    for (const Cell& cc : grid.cells()) {
        const int col = cc.fine_col, row = cc.fine_row;
        if (cc.type >= 1 && cc.type <= 11 && building < 0) building = col + 1000 * row;
        if (cc.type == 0 && plain < 0) plain = col + 1000 * row;
        const auto got = mv.lane_route_cell(col, row, 10, 10, 80, 70);
        const goc::core::PedRouter r(grid, goc::core::RiverCourse{}, 0);
        const auto leg = r.leg({col, row, 10, 10}, {col, row, 80, 70}, false);
        EXPECT_EQ(got.size(), leg.size());
        if (got.size() == leg.size())
            for (std::size_t i = 0; i < got.size(); ++i) {
                const auto& g = leg[leg.size() - 1 - i];
                EXPECT_EQ(static_cast<int>(got[i].gx), g.dx);
                EXPECT_EQ(static_cast<int>(got[i].gy), g.dy);
                EXPECT_EQ(static_cast<int>(got[i].sx), g.sx);
                EXPECT_EQ(static_cast<int>(got[i].sy), g.sy);
            }
        const auto def = MovementSystem::lane_route(10, 10, 80, 70);
        bool same = def.size() == got.size();
        for (std::size_t i = 0; same && i < got.size(); ++i)
            same = got[i].gx == def[i].gx && got[i].gy == def[i].gy && got[i].sx == def[i].sx &&
                   got[i].sy == def[i].sy;
        if (!same) ++differ;
        ++checked;
    }
    EXPECT(checked > 0);
    std::printf("  %d cells; %d differ from the default rule\n", checked, differ);
    EXPECT(differ > 0);
    EXPECT(building >= 0 && plain >= 0);
    if (building >= 0) {   // |dy| = 60 <= |dx| = 70: default y first; building: |dy| > |dx| false: x first
        const auto g = mv.lane_route_cell(building % 1000, building / 1000, 10, 10, 80, 70);
        EXPECT_EQ(g.size(), static_cast<std::size_t>(2));
        if (g.size() == 2) EXPECT(g[0].gx != 0);
    }
}
