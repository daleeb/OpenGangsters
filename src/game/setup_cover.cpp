#include "game/setup_cover.h"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/scenario/econ_state.h"
#include "game/world_queries.h"

namespace goc::game {

void SiteMask::reset(int width, int height) {
    w = std::max(0, width);
    h = std::max(0, height);
    bits.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
}

bool SiteMask::test(int x, int y) const {
    if (x < 0 || y < 0 || x >= w || y >= h) return false;
    return bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                static_cast<std::size_t>(x)] != 0;
}

void SiteMask::set(int x, int y) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
         static_cast<std::size_t>(x)] = 1;
}

void SiteMask::clear(int x, int y) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
         static_cast<std::size_t>(x)] = 0;
}

bool SiteMask::empty() const {
    return std::none_of(bits.begin(), bits.end(), [](std::uint8_t b) { return b != 0; });
}

namespace {

const core::Cell* cell_at(const core::CityGrid& grid, int x, int y) {
    if (x < 0 || y < 0) return nullptr;
    return grid.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
}

const core::Cell* master_of(const core::CityGrid& grid, const core::Cell* c) {
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF)) {
        const core::Cell* m = grid.at(c->master_col, c->master_row);
        if (m) return m;
    }
    return c;
}

bool is_centre(int x, int y) { return x % 5 == 2 && y % 5 == 2; }

// 0x5AF9B0 (thunk 0x407E05): zero +0x12C / +0x13C / +0x14C, then rebuild them from +0x11C
// (and +0x10C / +0x1DC). Also the build's tail, so one routine serves both.
void build_s389(SetupSites& s) {
    const int W = s.s1.w, H = s.s1.h;
    for (SiteMask* m : {&s.s3, &s.s8, &s.s9}) std::fill(m->bits.begin(), m->bits.end(), std::uint8_t{0});
    // 0x5AF9B0, first pass: size 3 = three in a row of +0x11C through a
    // block's centre line (the inner ring's edge rows and columns).
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (!s.s1.test(x, y)) continue;
            const int cx = x % 5, cy = y % 5;
            if (cx == 2 && (cy == 1 || cy == 3) && s.s1.test(x - 1, y) && s.s1.test(x + 1, y)) {
                s.s3.set(x - 1, y);
                s.s3.set(x, y);
                s.s3.set(x + 1, y);
            }
            if ((cx == 1 || cx == 3) && cy == 2 && s.s1.test(x, y - 1) && s.s1.test(x, y + 1)) {
                s.s3.set(x, y - 1);
                s.s3.set(x, y);
                s.s3.set(x, y + 1);
            }
        }
    // Second pass, per block centre (j, v): size 8 = the ring when its four
    // corners are in +0x12C; size 9 = the ring plus the centre when the centre
    // is in +0x10C. Then the centre leaves +0x10C when none of its eight
    // neighbours is in +0x1DC.
    for (int v = 2; v < H; v += 5)
        for (int j = 2; j < W; j += 5) {
            if (s.s3.test(j - 1, v - 1) && s.s3.test(j + 1, v - 1) && s.s3.test(j - 1, v + 1) &&
                s.s3.test(j + 1, v + 1)) {
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if (dx != 0 || dy != 0) s.s8.set(j + dx, v + dy);
                if (s.ill.test(j, v))
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) s.s9.set(j + dx, v + dy);
            }
            if (s.ill.test(j, v)) {
                bool any = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if ((dx != 0 || dy != 0) && s.held.test(j + dx, v + dy)) any = true;
                if (!any) s.ill.clear(j, v);
            }
        }
}


// 0x61FB40's occupier test on a master: the tag-30 command of the human
// (the recode's runner_gang binding), a tag-28 runner whose employer is the
// human (runner_entity), or the human's premises (retail's type-2 cell, its
// owner command installed through vt+0xAC, 0x4CD2E0 step 3).
bool master_held_by(const core::Cell& m, const std::vector<core::Entity>& ents, int human) {
    if (m.runner_gang == human) return true;
    if (m.runner_entity != 0) {
        const std::size_t i = static_cast<std::size_t>(m.runner_entity - 1);
        if (i < ents.size() && ents[i].gang == human) return true;
    }
    return m.premises && m.premises->owner_gang == human;
}

// 0x61F870 (vt+0x40) in {0, 1, 2, 7, 9} for a master nobody of the human's
// holds - the categories 0x5AC48E-0x5AC4A2 accept:
//  - type 1 (Lot): 2 when vacant (Cell::vacant, forced on a Lot by any
//    vt+0xD8 write), else 8; 8 for a block centre the human does not know;
//  - types 2 / 4 (premises): 2 or 9 when the human knows the cell, else 8;
//  - types 3 / 5 (businesses): 2 / 0 / 1, always in;
//  - type 6 (warehouse): 2 / 1, always in;
//  - type 7 (charity): 2 when vacant, else 5 (Cell::vacant);
//  - type 8: 6, type 10: 3 (out); type 9: 7 (in).
bool buy_category_ok(const core::CityGrid&, const core::Cell& m, int human) {
    switch (m.type) {
        case 1:
            return (!is_centre(m.fine_col, m.fine_row) || m.known_to(human)) && m.vacant;
        case 2:
        case 4:
            return m.known_to(human);
        case 3:
        case 5:
        case 6:
        case 9:
            return true;
        case 7:
            return m.vacant;
        default:
            return false;
    }
}

}  // namespace

// 0x61F870 (vt+0x40 of every cell class; a part forwards to its master, 0x6B7A40): the
// building class the Clipboard's lists and the Y3 category plane read, on cell+7.
int cell_category(const core::Cell& m, int human) {
    switch (m.kind_code) {
        case 1:
            if (is_centre(m.fine_col, m.fine_row) && !m.known_to(human)) return 8;
            return m.vacant ? 2 : 8;
        case 2:
        case 4:
            return m.known_to(human) ? (m.vacant ? 2 : 9) : 8;
        case 3:
        case 5:
            return m.vacant ? 2 : (m.biz_kind >= 0x75 ? 1 : 0);
        case 6: return m.vacant ? 2 : 1;
        case 7: return m.vacant ? 2 : 5;
        case 8: return 6;
        case 9: return 7;
        case 10: return 3;
        default: return 8;
    }
}

bool buy_block_reach(const core::CityGrid& grid, int human, int fc, int fr) {
    if (human < 0 || human > 3 || fc < 0 || fr < 0) return false;
    const int W = static_cast<int>(grid.width());
    const int H = static_cast<int>(grid.height());
    const auto turf = [&](int bx, int by) {
        if (bx < 0 || by < 0 || bx >= W || by >= H) return false;
        const auto* cl =
            grid.block_claims(static_cast<std::uint32_t>(bx), static_cast<std::uint32_t>(by));
        return cl && (*cl)[static_cast<std::size_t>(human)] > 0;
    };
    const int x = fc / 5, y = fr / 5;
    if (turf(x, y)) return true;
    if (x > 2 && turf(x - 2, y)) return true;
    if (x > 1 && turf(x - 1, y)) return true;
    if (W - 2 > x && turf(x + 2, y)) return true;
    if (x < W - 1 && turf(x + 1, y)) return true;
    if (y > 2 && turf(x, y - 2)) return true;
    if (y > 1 && turf(x, y - 1)) return true;
    if (H - 2 > y && turf(x, y + 2)) return true;
    if (y < H - 1 && turf(x, y + 1)) return true;
    if (x > 1) {
        if (y > 1 && turf(x - 1, y - 1)) return true;
        if (y < H - 1 && turf(x - 1, y + 1)) return true;
    }
    if (x >= W - 1) return false;
    if (y > 1 && turf(x + 1, y - 1)) return true;
    return y < H - 1 && turf(x + 1, y + 1);
}

bool cell_held_by(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                  int x, int y, int human) {
    if (human < 0 || human > 3) return false;
    const core::Cell* c = cell_at(grid, x, y);
    if (!c || c->type < 1 || c->type > 10) return false;   // 0x61FB40
    const core::Cell* m = master_of(grid, c);              // 0x6B7880 / 0x6B7A90
    return m && master_held_by(*m, ents, human);
}

bool cell_vacant_held(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                      int x, int y, int human) {
    const core::Cell* c = cell_at(grid, x, y);
    if (!c) return false;
    // The cell's vt+0x40 (a part forwards to its master, 0x6B7A40) is 2 and vt+0x5C
    // holds it (0x5AB500 @0x5AF837 / @0x5AF840). A holder's install reveals the Lot to him
    // (0x525710 class 0x1E @0x5260F8; every set_gang_host does), so the knownness test of
    // case 1 and the vacant flag are read as retail reads them, not assumed.
    const core::Cell* m = master_of(grid, c);
    if (!m || cell_category(*m, human) != 2) return false;
    return cell_held_by(grid, ents, x, y, human);
}

SetupSites build_setup_sites(const core::CityGrid& grid,
                             const std::vector<core::Entity>& ents, int human,
                             const std::array<std::uint8_t, 94>* walk_quads,
                             const std::vector<core::NewspaperOrg>* orgs) {
    SetupSites s;
    const int W = static_cast<int>(grid.fine_width());
    const int H = static_cast<int>(grid.fine_height());
    for (SiteMask* m : {&s.ill, &s.s1, &s.s3, &s.s8, &s.s9, &s.held, &s.exp, &s.buy,
                        &s.adjust, &s.patrol, &s.ambush, &s.go_to, &s.explore, &s.run,
                        &s.collect, &s.guard, &s.extort, &s.bribe, &s.smash, &s.assault,
                        &s.intimidate, &s.kill, &s.kidnap})
        m->reset(W, H);
    // 0x411F60: the default arm's plane, every bit (whatever the gang).
    s.full.reset(W, H);
    std::fill(s.full.bits.begin(), s.full.bits.end(), std::uint8_t{1});
    if (human < 0 || human > 3) return s;

    // S40: +0x2AC Bribe (0x5AB500 pseudocode). Each
    // hit sets the cell's own bit (0x405420 on cell+4 / +5), then for a type
    // 1..10 cell its footprint (vt+0x70: the master and every part of it).
    const auto bribe_hit = [&](int x, int y) {
        const core::Cell* c = cell_at(grid, x, y);
        if (!c) return;
        s.bribe.set(x, y);
        if (c->type < 1 || c->type > 10) return;
        const core::Cell* m = master_of(grid, c);
        if (!m) return;
        s.bribe.set(m->fine_col, m->fine_row);
        const int bx = m->fine_col - m->fine_col % 5, by = m->fine_row - m->fine_row % 5;
        for (int yy = by; yy < by + 5; ++yy)
            for (int xx = bx; xx < bx + 5; ++xx) {
                const core::Cell* p = cell_at(grid, xx, yy);
                if (p && p->master_col == m->fine_col && p->master_row == m->fine_row)
                    s.bribe.set(xx, yy);
            }
    };
    const auto gbit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(human));
    // The city+0x4 walkers at their +0x3E / +0x3F home cell: the witness mark
    // (0x5DDC60), the tip mark (0x5A4720), or a church home (type 7, 0x55EBD0
    // == 1). The city+0x27C occupiers' juror mark (0x5A47E0) is read on the
    // same walk: the recode's jurors are tag-16 civilians (justice.cpp's pool,
    // a reduction of retail's tag-15 records). The home is the record's
    // +0x3E / +0x3F pair (Entity::home_col / home_row, loaded for every person).
    for (const core::Entity& e : ents) {
        if (e.kind != core::EntityKind::Person || e.raw_tag != 16 || !e.alive) continue;
        const int hx = e.home_col, hy = e.home_row;
        const bool marked = e.case_witness_mark == human + 1 || (e.tip_marks & gbit) != 0 ||
                            e.case_juror_mark == human + 1;
        const core::Cell* hc = cell_at(grid, hx, hy);
        const bool church = hc && hc->type == 7 &&
                            grid.charity_subkind(static_cast<std::uint32_t>(hx),
                                                 static_cast<std::uint32_t>(hy)) == 1;
        if (marked || church) {
            bribe_hit(hx, hy);
            s.bribe_men.push_back(static_cast<std::size_t>(&e - ents.data()));
        }
    }
    // The tag-15 keepers with the tip mark, at their cell (the recode keeps the
    // keeper on the cell that carries his attitude pair).
    for (const core::Cell& c : grid.cells())
        if ((c.occ_tip_marks & gbit) != 0) bribe_hit(c.fine_col, c.fine_row);
    // Every newspaper org of city+0x44 at its +0x3E / +0x3F cell, no test. On the
    // stock data the actor's +0x3E / +0x3F byte pair equals its +0x04 / +0x06
    // position, which is the office Pos6 +0xCC / +0xCE
    // The recode's office cell.
    if (orgs)
        for (const core::NewspaperOrg& o : *orgs) bribe_hit(o.office_col, o.office_row);

    // The Ground area pages' planes. A master is
    // scanned only inside its block's inner 3x3 (the 0x5AB500 loops start at
    // bx*5+1 / by*5+1 and run three cells), passes the master check (0x408AEE:
    // the cell is its own master) and its footprint gets the bit (vt+0x70,
    // here every cell whose master it is). The type is the master's own.
    const auto inner = [](const core::Cell& m) {
        const int cx = m.fine_col % 5, cy = m.fine_row % 5;
        return cx >= 1 && cx <= 3 && cy >= 1 && cy <= 3;
    };
    const auto building = [](const core::Cell& m) { return m.type >= 1 && m.type <= 10; };
    // vt+0x64 0x61FBB0: types 1..10 and the racket owner (vt+0xB0 = 0x526560,
    // cell+0x30) is the local command - the recode's racket_gang.
    const auto protected_by = [&](const core::Cell& m) {
        return building(m) && m.racket_gang == human;
    };
    // Patrol's block gate (0x5AC8DE-0x5AC96D): a type 1..10 master of the
    // block's inner 3x3 that is held (vt+0x5C) or protected (vt+0x64).
    const int BW = W / 5, BH = H / 5;
    std::vector<std::uint8_t> patrol_block(static_cast<std::size_t>(BW) * BH, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const core::Cell* c = cell_at(grid, x, y);
            if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
            if (!inner(*c) || !building(*c) || x / 5 >= BW || y / 5 >= BH) continue;
            if (master_held_by(*c, ents, human) || protected_by(*c))
                patrol_block[static_cast<std::size_t>(y / 5) * BW + x / 5] = 1;
        }

    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const core::Cell* c = cell_at(grid, x, y);
            if (!c) continue;
            const core::Cell* m = master_of(grid, c);
            // +0x1DC (0x5AF407-0x5AF535): a type 1..10 master of the human's
            // and its footprint (vt+0x70).
            if (m && m->type >= 1 && m->type <= 10 && master_held_by(*m, ents, human))
                s.held.set(x, y);
            // S37: the whole-map arms (no inner 3x3 limit). Each sets the
            // master and its footprint (vt+0x70).
            if (m && building(*m)) {
                const bool held = master_held_by(*m, ents, human);
                // +0x1AC Guard (0x5ACE7F-0x5ACF88): a type 1..10 master the
                // human holds (vt+0x5C).
                if (held) s.guard.set(x, y);
                // +0x19C Run (0x5ACCC5-0x5ACDEA): types 2..10 (a Lot is out),
                // held, and not a type-2 premises of kind 10 (+84, the
                // Office).
                if (held && m->type >= 2 &&
                    !(m->type == 2 && m->premises && m->premises->ill_type == 10))
                    s.run.set(x, y);
                // +0xDC Extort (0x5ABDCC-0x5ABF14): not held, not protected
                // (vt+0x64), vt+0x40 (0x61F870, switched on cell+0x07, the
                // recode's kind_code) in {0, 1, 7}, and type (vt+0x20) not 6.
                // Category 0 / 1 is a kind 3 / 5 cell without the vacant flag
                // (Cell::vacant; a vacant one is 2, out); 7 is kind 9.
                const bool cat017 =
                    ((m->kind_code == 3 || m->kind_code == 5) && !m->vacant) || m->kind_code == 9;
                if (!held && !protected_by(*m) && cat017 && m->type != 6)
                    s.extort.set(x, y);
            }
            // +0x35C (0x5AF5E0-0x5AF727): a type-6 master of the human's
            // holding stock - any of 0x52CB30 / 0x52CCC0 / 0x52CE40 =
            // (u16 +0x64 / +0x66 / +0x68 + 99) / 100 non-zero - and its
            // footprint.
            if (m && m->type == 6 && master_held_by(*m, ents, human) &&
                (m->biz_stock_liquor > 0 || m->biz_stock_stolen > 0 || m->biz_stock_cfeit > 0))
                s.exp.set(x, y);
            // +0xFC (0x5AC3ED-0x5AC52E): a type 1..10 master. A held cell
            // passes only when vt+0x50 holds and the human does not know it
            //every holder install reveals the cell (0x525710
            // case 0x1C / 0x1E -> vt+0x94), so no held cell passes. Then
            // vt+0x40 in {0, 1, 2, 7, 9} and 0x5B05E0's block reach; the bit
            // goes on the master and its footprint (vt+0x70).
            if (m && m->type >= 1 && m->type <= 10 && !master_held_by(*m, ents, human) &&
                buy_category_ok(grid, *m, human) &&
                buy_block_reach(grid, human, m->fine_col, m->fine_row))
                s.buy.set(x, y);
            if (m && inner(*m) && building(*m)) {
                const int bx = m->fine_col / 5, by = m->fine_row / 5;
                // +0x34C Adjust Protection (0x5ABC32-0x5ABCA8): protected
                // (vt+0x64), not held (vt+0x5C), and vt+0x88 bit 8 clear (the
                // order flag word: Collect's refused bit). No knownness test.
                // The same predicate as Collect's +0xBC (0x5AB86A-0x5ABB04).
                if (protected_by(*m) && !master_held_by(*m, ents, human) &&
                    (m->order_flags & 8u) == 0) {
                    s.adjust.set(x, y);
                    // S37: +0xBC Collect (0x5AB8A5-0x5ABAFB) passes a block
                    // whose inner 3x3 holds one master of this predicate, then
                    // sets every inner master of it: the same set.
                    s.collect.set(x, y);
                }
                // +0x16C Patrol (0x5AC9B3-0x5ACA2C): every type 1..10 master
                // of a block that passed the gate; no further test.
                if (bx < BW && by < BH && patrol_block[static_cast<std::size_t>(by) * BW + bx])
                    s.patrol.set(x, y);
                // +0x15C Ambush (0x5AC6D6-0x5AC74F): every type 1..10 master
                // (its block gate passes on the same master).
                s.ambush.set(x, y);
                // +0x9C Explore (0x5AB6DB-0x5AB755): types 1..9 (0xA and >= 0xB
                // rejected) that the local gang does not know (vt+0x90). No
                // order-flag test (the executor's 0x4D8EA0 kind 0xC has one).
                if (m->type <= 9 && !m->known_to(human)) s.explore.set(x, y);
            }
            // +0x18C Go To (0x5ACBA8-0x5ACC18): the whole map, every cell
            // passing 0x609060 - type 0, cell+0x28 bit 0, cell+0x29 != 54,
            // and a nonzero quadrant row game[0x1220 + 4 * shape]. No master
            // check; ground has no footprint.
            if (walk_quads && c->type == 0 && (c->attr & 1u) != 0 && c->shape != 54 &&
                c->shape < walk_quads->size() && (*walk_quads)[c->shape] != 0)
                s.go_to.set(x, y);
            // +0x10C / +0x11C (0x5AF7F4-0x5AF8C7).
            if (cell_vacant_held(grid, ents, x, y, human)) {
                if (is_centre(x, y))
                    s.ill.set(x, y);
                else
                    s.s1.set(x, y);
            }
        }

    // The four planes that read the +0x40 nibbles. Each
    // walks every cell; a type 1..10 cell the human does not hold (vt+0x20, vt+0x5C; a part
    // forwards to its master) takes its master's cell terms and then the persons on its
    // occupant chain (0x61EF40 / 0x61EF60 on cell+0x20); either sets the bit only when the
    // cell is its own master (0x408AEE), then its footprint (vt+0x70).
    //  - category: 0x61F870 (vt+0x40) on the master's kind byte (cell+0x07);
    //  - the occupier (vt+0xA8): a tag-28 front (runner_entity), the gang host (the tag-30
    //    command: runner_gang or the premises' owner) or the tag-15 keeper (Cell::occupied).
    //    Its marks: 0x401A2D = 0x5A47E0 (+0x24 & 0x7000000 == (g + 1) << 24, the juror mark)
    //    and 0x405213 = 0x5A4720 (+0x24 bit 20 + g, the tip mark). A keeper carries the tip
    //    mark on its cell (Cell::occ_tip_marks) and never the juror mark (the recode's jurors
    //    are tag-16 civilians, as the Bribe arm above); a front reads his own Entity marks.
    //    REDUCTION: a gang host (the command) reads no mark (the recode keeps no command
    //    object on the cell; neither mark has a writer on a command);
    //  - vt+0x50 = 0x61FAD0: the occupier is a tag-28 / 29 / 31 man of another command or
    //    a tag-30 command not the human's; vt+0x54 = 0x61FCE0: the racket owner (vt+0xB0)
    //    has a gang (+0xF8) other than the human's (city+0x505);
    //  - the occupant chain: the on-map living persons whose cell resolves to this master
    //    (0x664D50, the object a person stands in; search_object in order_system.cpp). Tag
    //    tests on Entity::raw_tag; 0x404C32 = 0x461600 (+0x84 bits 8..11, identity known to
    //    g); 0x406B68 = 0x5DDC60 (the D.A. witness mark, Entity::case_witness_mark).
    {
        const auto category = [&](const core::Cell& m) { return cell_category(m, human); };
        struct Occ {
            bool any = false;      // vt+0xA8 != 0
            bool marked = false;   // 0x401A2D || 0x405213
            bool rival = false;    // vt+0x50
        };
        const auto occupier = [&](const core::Cell& m) {
            Occ o;
            int g = m.runner_gang;
            if (g < 0 && m.premises && m.premises->ill_type <= 14) g = m.premises->owner_gang;
            if (g >= 0) {
                o.any = true;
                const std::size_t i = static_cast<std::size_t>(m.runner_entity) - 1;
                if (m.runner_entity != 0 && i < ents.size() && ents[i].alive && ents[i].gang >= 0) {
                    const core::Entity& f = ents[i];
                    o.marked = f.case_juror_mark == human + 1 || ((f.tip_marks >> human) & 1u) != 0;
                    o.rival = f.gang != human;
                } else {
                    o.rival = g != human;
                }
            } else if (m.occupied) {
                o.any = true;
                o.marked = ((m.occ_tip_marks >> human) & 1u) != 0;
            }
            return o;
        };
        const auto rival_protected = [&](const core::Cell& m) {
            return m.racket_gang >= 0 && m.racket_gang != human;
        };
        const auto paint = [&](SiteMask& plane, const core::Cell& m) {
            plane.set(m.fine_col, m.fine_row);
            const int bx = m.fine_col - m.fine_col % 5, by = m.fine_row - m.fine_row % 5;
            for (int yy = by; yy < by + 5; ++yy)
                for (int xx = bx; xx < bx + 5; ++xx) {
                    const core::Cell* p = cell_at(grid, xx, yy);
                    if (p && p->master_col == m.fine_col && p->master_row == m.fine_row)
                        plane.set(xx, yy);
                }
        };
        // The occupant chains: each person on map, alive, by the master he stands in.
        std::vector<std::vector<std::size_t>> chain(static_cast<std::size_t>(W) * H);
        for (std::size_t i = 0; i < ents.size(); ++i) {
            const core::Entity& e = ents[i];
            if (e.kind != core::EntityKind::Person || !e.alive || !e.on_map()) continue;
            const core::Cell* pm = master_of(grid, cell_at(grid, e.fine_col, e.fine_row));
            if (!pm || pm->type < 1 || pm->type > 10) continue;
            chain[static_cast<std::size_t>(pm->fine_row) * W + pm->fine_col].push_back(i);
        }
        const auto witness_or_tip = [&](const core::Entity& e) {
            return e.case_witness_mark == human + 1 || ((e.tip_marks >> human) & 1u) != 0;
        };
        const auto known_rival_man = [&](const core::Entity& e) {   // tags 26..31
            return e.raw_tag >= 26 && e.raw_tag <= 31 && e.gang != human &&
                   e.identity_known_to(human);
        };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const core::Cell* c = cell_at(grid, x, y);
                // A part's terms are its master's, and only a master sets a bit (0x408AEE).
                if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
                const core::Cell& m = *c;
                if (m.type < 1 || m.type > 10 || master_held_by(m, ents, human)) continue;
                const int cat = category(m);
                const Occ o = occupier(m);
                const int nib = core::gang_nibble(m, human);
                const bool known = m.known_to(human);
                const bool rr = known && (o.rival || rival_protected(m));
                const bool paper = cat == 1 && m.type == 3 && m.biz_kind == 0x8B;   // vt+0x12C
                const int sub8 = m.civic_kind;   // 0x6FD860, the type-8 +0x44 byte
                const int sub7 = grid.charity_subkind(m.fine_col, m.fine_row);   // 0x55EBD0
                const bool c017 = cat < 2 || cat == 7;
                const auto& men = chain[static_cast<std::size_t>(y) * W + x];
                {   // +0xEC (0x5AC035-0x5AC17B, persons 0x5AC1C7-0x5AC2E3)
                    bool lit = false;
                    if (c017) lit = (o.any && (o.marked || nib == 2)) || rr;
                    else if (cat == 9) lit = known;
                    else if (cat == 6) lit = sub8 == 0 || sub8 == 7 || sub8 == 1 || sub8 == 3;
                    for (const std::size_t i : men) {
                        const int t = ents[i].raw_tag;
                        if ((t >= 19 && t <= 22) || (t >= 32 && t <= 34) ||
                            (known_rival_man(ents[i]) && known))
                            lit = true;
                    }
                    if (lit) paint(s.smash, m);
                }
                // +0x1BC Assault and +0x31C Kill share the person arm (tags 16 / 36 with the
                // witness or tip mark; 19..22, 25, 32..35; known rival men 26..31), whose hit
                // on a type-2 cell needs the cell known (vt+0x90).
                bool men_ak = false;
                for (const std::size_t i : men) {
                    const core::Entity& e = ents[i];
                    const int t = e.raw_tag;
                    if (((t == 16 || t == 36) && witness_or_tip(e)) || (t >= 19 && t <= 22) ||
                        t == 25 || (t >= 32 && t <= 35) || known_rival_man(e)) {
                        men_ak = true;
                        // Each arm lists its man (0x407A13) as it tests him.
                        s.assault_men.push_back(i);
                        s.kill_men.push_back(i);
                    }
                }
                if (men_ak && m.type == 2 && !known) men_ak = false;
                {   // +0x1BC (pseudocode)
                    bool lit = false;
                    if (c017) lit = (o.any && (o.marked || nib != 0 || paper)) || rr;
                    else if (cat == 6) lit = sub8 == 0 || sub8 == 7 || sub8 == 3;
                    if (lit || men_ak) paint(s.assault, m);
                }
                {   // +0x31C (pseudocode)
                    bool lit = false;
                    if (c017 || (cat == 5 && sub7 == 0))
                        lit = (o.any && (o.marked || nib == 2 || paper)) || rr;
                    else if (cat == 6) lit = sub8 == 0 || sub8 == 1 || sub8 == 7 || sub8 == 3;
                    if (lit || men_ak) paint(s.kill, m);
                }
                {   // +0x1CC Intimidate (pseudocode): no knownness term; the
                    // occupier tag-35 term (a jail site) has no recode occupier. Persons: tag
                    // 16 with the witness or tip mark; 24, 25, 35.
                    bool lit = false;
                    if (c017) lit = o.any && (o.marked || nib != 0 || paper);
                    else if (cat == 5) lit = sub7 != 2;
                    for (const std::size_t i : men) {
                        const core::Entity& e = ents[i];
                        const int t = e.raw_tag;
                        if ((t == 16 && witness_or_tip(e)) || t == 24 || t == 25 || t == 35) {
                            lit = true;
                            s.intimidate_men.push_back(i);   // The page list
                        }
                    }
                    if (lit) paint(s.intimidate, m);
                }
            }
        // (person picks): +0x30C, page 17 Kidnap (0x5AB500 pseudocode,
        // 0x5AEA92-0x5AECBE; 0x5B1D70 case 0x11 hands it to 0x5AB150 with panel+12472). Every
        // type 1..10 cell, held or not (no vt+0x5C test), walks its occupant chain: a man of
        // tag 0x1A..0x1D or 0x1F (26..29, 31; not the tag-30 command) of another gang (+0x84 &
        // 0x1F != city+0x505, not 15), not under the local command (+0x74 != map+0x210),
        // whose identity the human knows (0x404C32 = 0x461600) joins the page's list, and the
        // cell lights (0x405420 on cell+4 / +5, then its footprint vt+0x70) when the human
        // knows the cell (vt+0x90). No cell term: only buildings that hold such a man.
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const core::Cell* c = cell_at(grid, x, y);
                if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
                const core::Cell& m = *c;
                if (m.type < 1 || m.type > 10) continue;
                // The list takes every such man (0x407A13 @L2851), the bit only a known cell.
                for (const std::size_t i : chain[static_cast<std::size_t>(y) * W + x]) {
                    const core::Entity& e = ents[i];
                    const int t = e.raw_tag;
                    if (((t >= 26 && t <= 29) || t == 31) && e.gang >= 0 && e.gang != human &&
                        e.gang != 15 && e.identity_known_to(human)) {
                        s.kidnap_men.push_back(i);
                        if (m.known_to(human)) paint(s.kidnap, m);
                    }
                }
            }
    }

    build_s389(s);
    return s;
}

const SiteMask* ground_page_plane(const SetupSites& s, int kind) {
    switch (kind) {
        case 0x05: return &s.adjust;
        case 0x0E: return &s.patrol;
        case 0x17: return &s.ambush;
        case 0x00: return &s.go_to;
        case 0x0C: return &s.explore;
        case 0x07: return &s.collect;   // S37: page 4 (0x5B1D70 case 4, +0xBC)
        case 0x02: return &s.run;       // S40: page 3 (0x5B1D70 case 3, +0x19C)
        case 0x01: return &s.guard;     // S40: page 8 (0x5B1D70 case 8, +0x1AC)
        default: return nullptr;
    }
}

const SiteMask* target_page_plane(const SetupSites& s, int kind) {
    switch (kind) {
        case 0x1B:   // Smash Up (page 18, 0x5B1D70 case 0x12)
        case 0x1C:   // Torch (page 20, case 0x14)
        case 0x19:   // Bomb (page 21, case 0x15)
            return &s.smash;
        case 0x18: return &s.assault;      // page 19
        case 0x13: return &s.intimidate;   // page 14
        case 0x1A: return &s.kill;         // page 22
        // (person picks): Bribe (page 13, 0x5B1D70 case 0xD, panel+12376 = +0x2AC)
        // and Kidnap (page 17, case 0x11, panel+12472 = +0x30C).
        case 0x11: return &s.bribe;
        case 0x14: return &s.kidnap;
        default: return nullptr;
    }
}

const std::vector<std::size_t>* target_page_list(const SetupSites& s, int kind) {
    switch (kind) {
        case 0x11: return &s.bribe_men;
        case 0x13: return &s.intimidate_men;
        case 0x14: return &s.kidnap_men;
        case 0x18: return &s.assault_men;
        case 0x1A: return &s.kill_men;
        default: return nullptr;
    }
}

int size_class(const core::CityGrid& grid, const data::EconState& econ, int x, int y) {
    const core::Cell* c = cell_at(grid, x, y);
    if (!c) return 0;
    int row = -1;
    switch (c->type) {
        case 1: case 2: case 4: return 1;
        case 3: case 5: {
            const core::Cell* m = c;
            if (c->master_col != 0xFFFF && c->master_row != 0xFFFF)
                m = cell_at(grid, c->master_col, c->master_row);
            if (!m) return 0;
            row = m->biz_kind;
            break;
        }
        case 6: row = econ.group_starts[4]; break;
        case 7: {
            const int sub = grid.charity_subkind(static_cast<std::uint32_t>(x),
                                                 static_cast<std::uint32_t>(y));
            if (sub < 0) return 0;
            row = econ.group_starts[5] + sub;
            break;
        }
        case 8: row = c->civic_kind == 0xFF ? -1 : econ.group_starts[6] + c->civic_kind; break;
        case 9: row = econ.group_starts[7]; break;
        case 10: row = econ.group_starts[3]; break;
        default: return 0;
    }
    if (row < 0 || static_cast<std::size_t>(row) >= econ.records.size()) return 0;
    return econ.records[static_cast<std::size_t>(row)].size;
}

std::size_t page_row_person(const SetupSites& s, int kind, const core::CityGrid& grid,
                            const std::vector<core::Entity>& ents, int fc, int fr,
                            const data::EconState* econ) {
    const SiteMask* plane = target_page_plane(s, kind);
    const std::vector<std::size_t>* list = target_page_list(s, kind);
    if (!plane || !list || !plane->test(fc, fr)) return SIZE_MAX;
    const core::Cell* tc = cell_at(grid, fc, fr);
    // vt+0x11C: a part's master, else the cell itself.
    const auto master_xy = [&](const core::Cell& c, int x, int y) {
        return c.master_col != 0xFFFF && c.master_row != 0xFFFF
                   ? std::pair<int, int>{c.master_col, c.master_row}
                   : std::pair<int, int>{x, y};
    };
    // Does 0x528C00 for an entry standing on (sx, sy) reach (fc, fr)?
    const auto covers = [&](int sx, int sy) {
        const core::Cell* sc = cell_at(grid, sx, sy);
        if (!sc || !tc || sx / 5 != fc / 5 || sy / 5 != fr / 5) return false;
        const int t = sc->type;
        if (t == 3 || t == 5 || t == 9) {
            const auto sm = master_xy(*sc, sx, sy);
            if (sm.first == fc && sm.second == fr) return true;   // the master's slot
            return (tc->type == 3 || tc->type == 5 || tc->type == 9) &&
                   master_xy(*tc, fc, fr) == sm;
        }
        if (t == 6 || t == 8 || t == 10) return tc->type == t;
        if (t == 7) {
            // 0x528C00 (@0x528DC2): only when 0x528500 == 9.
            return econ && size_class(grid, *econ, sx, sy) == 9 && tc->type == 7;
        }
        return false;
    };
    std::size_t own = SIZE_MAX, first_cover = SIZE_MAX;
    for (const std::size_t i : *list) {
        if (i >= ents.size()) continue;
        const core::Entity& e = ents[i];
        const int ex = e.fine_col, ey = e.fine_row;
        if (!plane->test(ex, ey)) continue;   // 0x5AB150: only on a set cell
        if (ex == fc && ey == fr) own = i;    // stored unconditionally: the last wins
        else if (first_cover == SIZE_MAX && covers(ex, ey)) first_cover = i;   // fills empties
    }
    return own != SIZE_MAX ? own : first_cover;
}

StripCover strip_cover_of(const SetupSites& s) {
    StripCover c;
    // 0x5AB27F-0x5AB2C9: item 1 is 2 when all five masks are empty.
    c.setup_covered = s.ill.empty() && s.s1.empty() && s.s3.empty() && s.s8.empty() &&
                      s.s9.empty();
    // 0x5AB344-0x5AB365: item 5 is 2 when +0x35C is empty.
    c.export_covered = s.exp.empty();
    // 0x5AB25E-0x5AB271: item 0 is 2 when +0xFC is empty and +0x58C is 0.
    c.buy_covered = s.buy.empty();
    // S37: the planes' covers (header; 0x5AB2BA-0x5AB438).
    c.run_covered = s.run.empty();
    c.collect_covered = s.collect.empty();
    c.adjust_covered = s.adjust.empty();
    c.guard_covered = s.guard.empty();
    c.patrol_covered = s.patrol.empty();
    c.explore_covered = s.explore.empty();
    c.intimidate_covered = s.extort.empty();
    // S40: 0x5AB3DA-0x5AB408, +0x37C is 2 when +0x2AC is empty and +0x5D4 is 0
    // (the arm's list gets an entry with every hit, 0x407A13).
    c.bribe_covered = s.bribe.empty();
    // 0x5AB46D-0x5AB4F4: the cap 1 / 3 / 8 / 9 from the non-empty size masks,
    // the last hit wins (0 from 0x5A9CE0 otherwise); illegal = +0x10C.
    if (!s.s1.empty()) c.size_cap = 1;
    if (!s.s3.empty()) c.size_cap = 3;
    if (!s.s8.empty()) c.size_cap = 8;
    if (!s.s9.empty()) c.size_cap = 9;
    c.illegal = !s.ill.empty();
    return c;
}

bool strip_item_covered(const StripCover& c, int cat, int item) {
    switch (cat) {
        case 0:
            switch (item) {
                case kStripItemBuy: return c.buy_covered;
                case kStripItemSetUp: return c.setup_covered;
                case kStripItemRun: return c.run_covered;
                case kStripItemCollect: return c.collect_covered;
                case kStripItemAdjust: return c.adjust_covered;
                case kStripItemExport: return c.export_covered;
                default: return false;
            }
        case 1:
            switch (item) {
                case kStripItemGuard: return c.guard_covered;
                case kStripItemPatrol: return c.patrol_covered;
                case kStripItemExplore: return c.explore_covered;
                default: return false;
            }
        case 2:
            if (item == kStripItemBribe) return c.bribe_covered;
            return item == kStripItemIntimidate && c.intimidate_covered;
        default:
            return false;
    }
}

const SiteMask* setup_row_mask(const SetupSites& s, int mode, int size) {
    // 0x542540: the size class first, then a mode-2 row takes +0x10C
    // (0x5AAE30(0)). 0x4121D0 copies, so the last copy is the mask.
    // The default arm 0x403260 = 0x5AAD00 (`add ecx, 5Ch`,
    // so +0x2E08) -> 0x411F60 fills the plane with 0xFF: every cell passes.
    if (mode == 2) return &s.ill;
    switch (size) {
        case 1: return &s.s1;
        case 3: return &s.s3;
        case 8: return &s.s8;
        case 9: return &s.s9;
        default: return &s.full;
    }
}

bool setup_front(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                 int human, int fc, int fr, int* out_fc, int* out_fr) {
    // 0x69DAB0: N, NE, E, SE, S, SW, W, NW (0x69D920's bit order).
    static constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    int bits = 0, n = 0, masters = 0;
    for (int k = 0; k < 8; ++k) {
        const int x = fc + kDx[k], y = fr + kDy[k];
        if (!cell_held_by(grid, ents, x, y, human)) continue;   // vt+0x5C
        bits |= 1 << k;
        ++n;
        // a type 3 / 9 cell whose master link (vt+0x11C) is 0.
        const core::Cell* c = cell_at(grid, x, y);
        if (c && (c->type == 3 || c->type == 9) && c->master_col == 0xFFFF &&
            c->master_row == 0xFFFF)
            ++masters;
    }
    if (n == 0) return false;
    // 0x69DAB0 (@0x69DEC6-@0x69DEFC: the cascade re-tests the byte it
    // just rewrote): count == 1 or masters == 1 takes the LOWEST set bit (0x06 -> 2).
    // CHOICE (named): with several fronts retail opens the chooser (0x69DF30) and the
    // confirm waits for a pick; the recode has no chooser UI, so it takes the same lowest
    // neighbour (the chooser's first row) until the chooser ports.
    int pick = -1;
    for (int k = 0; k < 8; ++k)
        if (bits & (1 << k)) {
            pick = k;
            break;
        }
    if (out_fc) *out_fc = fc + kDx[pick];
    if (out_fr) *out_fr = fr + kDy[pick];
    return true;
}

const StripCover& StripCoverCache::refresh(const core::World& w) {
    if (valid && week == w.week()) return cover;
    valid = true;
    week = w.week();
    sites = w.grid() ? build_setup_sites(*w.grid(), w.entities().all(), human_gang_idx(w),
                                         &w.movement().walk_quad_rows(), &w.newspaper_orgs())
                     : SetupSites{};
    cover = strip_cover_of(sites);
    return cover;
}

void StripCoverCache::note_setup_booked(int fc, int fr) {
    if (valid && is_centre(fc, fr) && sites.ill.test(fc, fr)) sites.ill.clear(fc, fr);
}

namespace {
SiteMask* page_plane_of(SetupSites& s, int kind) {
    switch (kind) {
        case 0x06: return &s.buy;          // page 1
        case 0x07: return &s.collect;      // page 4
        case 0x05: return &s.adjust;       // page 5
        case 0x1F: return &s.exp;          // page 6
        case 0x01: return &s.guard;        // page 8
        case 0x0C: return &s.explore;      // page 10
        case 0x13: return &s.intimidate;   // page 14
        case 0x12: return &s.extort;       // page 15
        default: return nullptr;
    }
}

// 0x5B9C00 / 0x5BA630 page-2 arm (@0x5BA1E0-@0x5BA297 / @0x5BA740-@0x5BA7EC).
void set_up_planes(SetupSites& s, bool put_back, std::vector<std::pair<int, int>> cells) {
    if (cells.empty() || s.ill.w <= 0) return;
    // 0x411FF0: the integer mean of the set cells.
    long sx = 0, sy = 0;
    for (const auto& [x, y] : cells) {
        sx += x;
        sy += y;
    }
    const int cx = static_cast<int>(sx / static_cast<long>(cells.size()));
    const int cy = static_cast<int>(sy / static_cast<long>(cells.size()));
    const bool centre = is_centre(cx, cy);
    const bool in_sel = std::find(cells.begin(), cells.end(), std::pair<int, int>{cx, cy}) != cells.end();
    if (put_back) {
        // NO / Edit: the centre bit is SET (0x411E80, unconditional), cleared in the copy;
        // +0x11C |= copy.
        if (centre && in_sel) {
            s.ill.set(cx, cy);
            cells.erase(std::find(cells.begin(), cells.end(), std::pair<int, int>{cx, cy}));
        }
        for (const auto& [x, y] : cells) s.s1.set(x, y);
    } else {
        // Success: the centre leaves +0x10C only when it is set there (0x401CC1 / 0x40200E).
        if (centre && in_sel && s.ill.test(cx, cy)) {
            s.ill.clear(cx, cy);
            cells.erase(std::find(cells.begin(), cells.end(), std::pair<int, int>{cx, cy}));
        }
        for (const auto& [x, y] : cells) s.s1.clear(x, y);
    }
    build_s389(s);   // 0x407E05 = 0x5AF9B0
}
}  // namespace

void StripCoverCache::note_booked(int kind, const std::vector<std::uint8_t>& sel, int fw, int fc,
                                  int fr) {
    if (!valid || fw <= 0) return;
    if (kind == 0x09) {
        // CHOICE: the recode's Set Up pick holds no footprint selection, so the
        // staged site cell stands for the card's selection (the U12 behaviour, kept).
        set_up_planes(sites, false, {{fc, fr}});
        return;
    }
    SiteMask* plane = page_plane_of(sites, kind);
    if (!plane) return;
    for (std::size_t i = 0; i < sel.size(); ++i)
        if (sel[i]) plane->clear(static_cast<int>(i % static_cast<std::size_t>(fw)),
                                 static_cast<int>(i / static_cast<std::size_t>(fw)));
}

void StripCoverCache::note_unbooked(int kind, const std::vector<std::uint8_t>& sel, int fw, int fc,
                                    int fr) {
    if (!valid || fw <= 0) return;
    if (kind == 0x09) {
        set_up_planes(sites, true, {{fc, fr}});
        return;
    }
    SiteMask* plane = page_plane_of(sites, kind);
    if (!plane) return;
    for (std::size_t i = 0; i < sel.size(); ++i)
        if (sel[i]) plane->set(static_cast<int>(i % static_cast<std::size_t>(fw)),
                               static_cast<int>(i / static_cast<std::size_t>(fw)));
}

}  // namespace goc::game
