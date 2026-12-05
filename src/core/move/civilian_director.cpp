#include "core/move/civilian_director.h"

#include <algorithm>

#include "core/map/ring_walk.h"

namespace goc::core {
namespace {

inline std::uint32_t pack_cell(int col, int row) {
    return (static_cast<std::uint32_t>(row) << 16) |
           static_cast<std::uint32_t>(col & 0xFFFF);
}

// Destination filter (sub_606840): building-class cells, dispatch type 2..11.
inline bool building_class(const Cell& c) {
    return c.type >= 2 && c.type <= 11 && !c.levels.empty();
}

// The 0x6071E0 / 0x609CF0 side table (switch cases 0..3): the step and
// which sub the door byte overrides (x for the N/S sides, y for W/E).
struct DoorSide {
    int dx, dy;
    bool sets_x;
};
constexpr DoorSide kSides[4] = {
    {-1, 0, false},   // 0 west:  v20 (sub_y) = door
    {0, 1, true},     // 1 south: v19 (sub_x) = door
    {0, -1, true},    // 2 north
    {1, 0, false},    // 3 east
};

// 0x606840 thresholds by rand%10 (disasm 0x60688C: case 2/3 = 30 then the
// fall-through +20 +20 +20 +20 +10 +10 +10; case 1 = 30 + any bank).
constexpr int kPickThreshold[10] = {10, 30, 140, 140, 110, 90, 70, 50, 30, 20};

// Hang guard (GUARD, not retail): retail's pickers have no round cap, so a map with
// no acceptable cell freezes the original. After this many consecutive samples without an
// acceptance a picker runs ONE draw-free scan of the whole grid with its own filters; a hit
// keeps the loop going (the draws are retail's), no hit returns false instead of hanging.
constexpr std::uint32_t kHangProbe = 65536;

}  // namespace

// The earlier anchor: the nearest walkable cell around the building
// (radius 1, then radius 2). Kept only as the doorless-building fallback.
bool CivilianDirector::find_anchor(int bcol, int brow, const MovementSystem& movement,
                                   int& acol, int& arow) const {
    for (int radius = 1; radius <= 2; ++radius) {
        for (int dy = -radius; dy <= radius; ++dy) {
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != radius) continue;
                const int nc = bcol + dx, nr = brow + dy;
                if (movement.walkable(nc, nr)) {
                    acol = nc;
                    arow = nr;
                    return true;
                }
            }
        }
    }
    return false;
}

// 0x6071E0 head: the scan cell. A Lot (GetType == 1, read off type_cell:
// 0x61F7C0, a part forwards 0x6B79A0) is first replaced by the first cell of retail's
// 200 x 160 0x60AD60 spiral that passes the predicate 0x60DB10 (thunk 0x4088D7: it writes
// the probed cell into the caller's Pos6 and returns 1 while that cell has no own door,
// capstone over the exe bytes 0x60DB10-0x60DB2C), so the Lot itself first, then the rings:
// ring_walk with hit = own_door (0x60DB50). The spiral ending off the map on all four
// sides leaves a null cell, so false (GUARD: retail reads a null cell only when no cell on
// the map has a door). Then GetType 1..10 (a Lot with its own door passes). At a
// block centre a type-2 office jumps through its link words (+86/+88 = the premises front
// tile), any other type steps one column west (centre arm read off type_cell too), then the
// part forwards to its master. REDUCTION kept (not on master): the 0x5C4610 call is
// the master link only (retail calls it on every cell, with the 6 / 7 / 8 compound
// resolvers).
bool CivilianDirector::door_cell(int fc, int fr, int& col, int& row, const Cell*& cell,
                                 const MovementSystem& movement) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const auto at = [&](int c, int r) -> const Cell* {
        if (c < 0 || r < 0) return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    };
    cell = at(fc, fr);
    const Cell* t = cell ? type_cell(*cell) : nullptr;
    if (!t) return false;
    col = fc;
    row = fr;
    if (t->type == 1) {   // 0x6071E0: the Lot spiral (0x60AD60, 200 x 160, 0x60DB10)
        int px = fc, py = fr;
        ring_walk(fc, fr, 200, 160, [&](int x, int y) {
            px = x;
            py = y;
            return own_door(x, y, movement);
        });
        col = px;
        row = py;
        cell = at(col, row);
        t = cell ? type_cell(*cell) : nullptr;
        if (!t) return false;
    }
    if (t->type < 1 || t->type > 10) return false;
    if (col % 5 == 2 && row % 5 == 2) {
        if (t->type == 2) {
            if (!cell->premises || cell->premises->tile_col == 0xFFFF) return false;
            col = cell->premises->tile_col;
            row = cell->premises->tile_row;
        } else {
            col -= 1;
        }
        cell = at(col, row);
        if (!cell) return false;
        if (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF) {
            col = cell->master_col;
            row = cell->master_row;
            cell = at(col, row);
            if (!cell) return false;
        }
    }
    return true;
}

// One side of the door scan: a door on that side (byte != 0xFF) opening
// onto a pavement road cell — GetType() == 0, cell+0x28 bit0, and a
// nonzero city+0x1220 quadrant row for its shape.
bool CivilianDirector::door_side_ok(int col, int row, int side, const Cell& cell,
                                    const MovementSystem& movement) const {
    const TemplateExits ex = cell.word_0c < exits_.size()
                                 ? exits_[cell.word_0c]
                                 : TemplateExits{0xFF, 0xFF, 0xFF, 0xFF};
    if (ex[static_cast<std::size_t>(side)] == 0xFF) return false;
    const DoorSide& s = kSides[side];
    const int nc = col + s.dx, nr = row + s.dy;
    if (nc < 0 || nr < 0) return false;
    const Cell* n = grid_->at(static_cast<std::uint32_t>(nc), static_cast<std::uint32_t>(nr));
    // The neighbour's GetType (vt+0x20, 0x6071E0) is read off type_cell.
    const Cell* nt = n ? type_cell(*n) : nullptr;
    if (!nt || nt->type != 0 || !(n->attr & 1u)) return false;
    const auto& quads = movement.walk_quad_rows();
    return n->shape < quads.size() && quads[n->shape] != 0;
}

bool CivilianDirector::has_door(int fc, int fr, const MovementSystem& movement) const {
    int col = 0, row = 0;
    const Cell* cell = nullptr;
    if (!door_cell(fc, fr, col, row, cell, movement)) return false;
    for (int side = 0; side < 4; ++side)
        if (door_side_ok(col, row, side, *cell, movement)) return true;
    return false;
}

// 0x609CF0 (thunk 0x408C33) — the recruiting-site road-exit gate of the
// weekly supply 0x661160. The 0x6071E0 door scan's twin with two
// differences read off the body: GetType 1..10 passes the front gate, and a
// block-centre position (x%5 == 2, y%5 == 2) must be a type-2 premises
// (redirected to its tile, +0x56/+0x58) — any other centre cell fails
// outright (0x6071E0 steps one cell west instead). One rand(0x13) % 4 start
// side is drawn once the front gate passes; the result is whether ANY side
// has a door onto pavement (the start side only orders the scan).
// The front gate (@0x609D1F-@0x609D5D) is GetType 1..10,
// the flag word vt+0x88 clear of 0x480 (`test ax, 480h` @0x609D47) and the works state
// vt+0xC8 zero (@0x609D55); the office's link cell takes the same four tests again
// (@0x609DAE-@0x609DE0), so a centre whose link cell is flagged or under works fails
// before the draw. vt+0x88 = 0x5275A0 `(this[14] >> 3) & 0x7FF` (Cell::order_flags) and
// vt+0xC8 = 0x5268B0 `this[14] & 7` (Cell::works_state) in every cell class but the part
// (0x781260), which forwards both to its master (0x6B7660 / 0x6B7940): read off type_cell.
// Each GetType here (the front gate, the centre's type-2 test, the
// link cell's gate) is read off type_cell (a part answers its master's type: 0x6B79A0); the
// link words (+0x56 / +0x58) and the door table (vt+0x1C = 0x61F7B0, `this + 12`) stay the
// cell's own.
bool CivilianDirector::site_gate(int fc, int fr, const MovementSystem& movement,
                                 IRng* rng) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const Cell* cell =
        grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    const auto typed = [&](const Cell* c) {   // GetType 1..10, flags & 0x480 clear, works 0
        const Cell* t = c ? type_cell(*c) : nullptr;
        return t && t->type >= 1 && t->type <= 10 && (t->order_flags & 0x480u) == 0 &&
               t->works_state == 0;
    };
    if (!typed(cell)) return false;
    int col = fc, row = fr;
    if (col % 5 == 2 && row % 5 == 2) {
        if (type_cell(*cell)->type != 2 || !cell->premises ||
            cell->premises->tile_col == 0xFFFF)
            return false;
        col = cell->premises->tile_col;
        row = cell->premises->tile_row;
        cell = grid_->at(static_cast<std::uint32_t>(col),
                         static_cast<std::uint32_t>(row));
        if (!typed(cell)) return false;
    }
    // rand(0x13) % 4 (no draw for the null-rng probe: same result).
    int side = rng ? static_cast<int>(rng->next_u32() % 4u) : 0;
    for (int k = 0; k < 4; ++k) {
        if (door_side_ok(col, row, side, *cell, movement)) return true;
        side = (side + 1) & 3;
    }
    return false;
}

// 0x60DB50 (thunk 0x4041AB): the cell at the point, GetType 1..10 (no master redirect,
// no flag window, no works state), then sides 0..3 in order through its template's door
// table: a door opening onto a pavement cell passes. No draw. The
// GetType is read off type_cell (a part: its master's, 0x6B79A0); the template (vt+0x1C =
// 0x61F7B0) is the cell's own.
bool CivilianDirector::own_door(int fc, int fr, const MovementSystem& movement) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const Cell* cell =
        grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    const Cell* t = cell ? type_cell(*cell) : nullptr;
    if (!t || t->type < 1 || t->type > 10) return false;
    for (int side = 0; side < 4; ++side)
        if (door_side_ok(fc, fr, side, *cell, movement)) return true;
    return false;
}

// vt+0x58(gang) || vt+0x60(gang) on a cell. A part (class 0x781260)
// forwards both slots to its master (+0x6C): 0x6B7AB0 / 0x6B7AD0. On the master, vt+0x58 =
// 0x61FBE0 (cell +0x07 in 1..10 and the occupier vt+0xA8 a class 28..31 person of the gang:
// Cell::runner_gang) and vt+0x60 = 0x61FCA0 (+0x07 in 1..10 and the racket vt+0xB0's +248 the
// gang: Cell::racket_gang). The racket word is the master's (install_racket writes it there).
bool CivilianDirector::gang_holds(const Cell& c, int gang) const {
    // Only the part class (0x781260) forwards vt+0x58 / vt+0x60 (0x6B7AB0 /
    // 0x6B7AD0); every other class answers from its own +0x07 (type_cell is that key).
    const Cell* m = type_cell(c);
    if (!m) return false;
    if (m->kind_code < 1 || m->kind_code > 10) return false;
    return m->runner_gang == gang || m->racket_gang == gang;
}

// A part (class 0x781260, ctor 0x6B7540: the type-3 / 9 cells linked
// to a master, Cell::cls BusinessB) answers GetType (vt+0x20 = 0x6B79A0) and the vacant flag
// (vt+0xDC = 0x6B7990) with its master's (+0x6C), as it does the flag word (vt+0x88), the
// works state (vt+0xC8) and vt+0x58 / vt+0x60. Every other class answers for itself
// (0x61F7C0 `this[7]`, 0x527520 `+0x28 bit 4`; vtables 0x780AC0, 0x77FF68, 0x77F710,
// 0x77FAC8, 0x781A10, 0x7801B0, 0x781600, 0x77E140). The template (vt+0x1C = 0x61F7B0,
// `this + 12`) is not forwarded in any class. GUARD: null for a part whose master cell is
// missing (retail's +0x6C is always set).
const Cell* CivilianDirector::type_cell(const Cell& c) const {
    if (c.cls != CellClass::BusinessB || (c.master_col == 0xFFFF && c.master_row == 0xFFFF))
        return &c;
    return grid_ ? grid_->at(c.master_col, c.master_row) : nullptr;
}

// 0x609F40 (thunk 0x4046A6), read whole (060/00609F40.txt). ecx = the order's position
// (+0x14), a2 = the gang (+0x84 & 0x1F; 0x4CC470 @0x4CC574-@0x4CC587).
//  - the front gate (0x609CF0's): GetType 1..10, vt+0x88 & 0x480 clear, works state
//    (vt+0xC8) 0; a part forwards the flag word and the works state to its master;
//  - the Lot arm: a type-1 cell that is vacant (vt+0xDC) and fails its own door
//    test 0x60DB50 scans its block's inner cells (block slots 6..8, 11, 13, 16..18; the
//    centre skipped) for one that passes 0x60DB50 and that the gang runs or protects
//    (vt+0x60 / vt+0x58, a part forwarding both to its master: gang_holds); none fails;
//  - else a block-centre point (x % 5 == 2, y % 5 == 2): a type-2 office jumps to its
//    link words (+0x56 / +0x58, no second front gate; retail dereferences a null link
//    cell, the recode fails it: GUARD); any other type takes the same ring with the gang
//    test first and 0x408C33 = 0x609CF0 on the held cell (one draw each); none fails;
//  - the door scan on the cell found: rand(0x13) % 4 start side, any side of its template
//    that opens onto a pavement cell passes.
bool CivilianDirector::buy_site_gate(int fc, int fr, int gang, const MovementSystem& movement,
                                     IRng& rng) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const auto cell_at = [&](int c, int r) -> const Cell* {
        if (c < 0 || r < 0) return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    };
    const Cell* cell = cell_at(fc, fr);
    if (!cell) return false;
    // GetType (vt+0x20), the flag word (vt+0x88), the works state
    // (vt+0xC8) and the Lot arm's vacant flag (vt+0xDC) are all read off type_cell: a part
    // answers with its master's (0x6B79A0, 0x6B7660, 0x6B7940, 0x6B7990). The centre arm's
    // link words (+0x56 / +0x58) and the door table stay the cell's own.
    const Cell* m = type_cell(*cell);
    if (!m || m->type < 1 || m->type > 10) return false;
    if ((m->order_flags & 0x480u) != 0 || m->works_state != 0) return false;
    int col = fc, row = fr;
    // The block's inner ring (block slots 6, 7, 8, 11, 13, 16, 17, 18, in that order). The
    // block's cell array is column-major (slot = 5 * col + row, cell +4 = 5 * bx
    // + col, +5 = 5 * by + row), so slot v + i is column v / 5, row i: column 1 top to
    // bottom, then column 2 (the centre skipped), then column 3.
    const auto ring = [&](bool lot_arm) {
        const int bx = fc / 5, by = fr / 5;
        for (int v = 5; v < 20; v += 5)
            for (int i = 1; i < 4; ++i) {
                if (v == 10 && i == 2) continue;   // the centre itself
                const int cc = bx * 5 + v / 5, cr = by * 5 + i;
                const Cell* c = cell_at(cc, cr);
                if (!c) continue;
                if (lot_arm) {
                    if (!own_door(cc, cr, movement)) continue;
                    if (!gang_holds(*c, gang)) continue;
                } else {
                    if (!gang_holds(*c, gang)) continue;
                    if (!site_gate(cc, cr, movement, &rng)) continue;
                }
                col = cc;
                row = cr;
                cell = c;
                return true;
            }
        return false;
    };
    if (m->type == 1 && m->vacant && !own_door(fc, fr, movement)) {
        if (!ring(true)) return false;
    } else if (fc % 5 == 2 && fr % 5 == 2) {
        if (m->type == 2) {
            if (!cell->premises) return false;
            col = static_cast<std::int16_t>(cell->premises->tile_col);
            row = static_cast<std::int16_t>(cell->premises->tile_row);
            cell = cell_at(col, row);
            if (!cell) return false;   // GUARD: retail reads through the null cell
        } else if (!ring(false)) {
            return false;
        }
    }
    int side = static_cast<int>(rng.next_u32() % 4u);   // rand(0x13) % 4
    for (int k = 0; k < 4; ++k) {
        if (door_side_ok(col, row, side, *cell, movement)) return true;
        side = (side + 1) & 3;
    }
    return false;
}

// 0x6071E0 Pos6_wanderStepPavement on (fc, fr, 48, 48).
bool CivilianDirector::door_exit(int fc, int fr, const MovementSystem& movement,
                                 IRng& rng, DoorPoint& out) const {
    int col = 0, row = 0;
    const Cell* cell = nullptr;
    if (!door_cell(fc, fr, col, row, cell, movement)) return false;
    return door_scan(col, row, *cell, movement, rng, out);
}

// 0x607530 (thunk 0x402CFC), the gang AI's door point (Consolidate 0x4B0C40's GoTos),
// on the position (fc, fr). 0x6071E0's door scan behind another block-centre arm:
//  - the front gate: a Lot (type 1) first takes the 0x4023B0 200x160 spiral (predicate
//    0x4088D7 -> 0x60DB10: ring_walk with own_door, as door_cell); then GetType 1..10;
//  - at a block centre (x % 5 == 2, y % 5 == 2): a type-2 office jumps to its link
//    words (+0x56 / +0x58, the premises front tile). Any other type, or a link onto no
//    cell, searches the eight cells round the block's centre (block cells 6, 7, 8, 11,
//    13, 16, 17, 18, in that order) for one the gang runs (vt+0x58) or protects
//    (vt+0x60) and that passes 0x609CF0 (thunk 0x408C33, its own rand(0x13) % 4). None
//    found: the office arm returns 0, the other steps one column west. Then 0x408AEE's
//    master redirect;
//  - the door scan (door_scan): rand(0x13) % 4 start side, the first side with a door
//    onto pavement; found, the point just outside it, one rand(0x13) % 12 on the travel
//    axis.
// A link onto no cell searches the link's own block (x / 5, y / 5 in C division, so a
// 0xFFFF link searches block 0).
bool CivilianDirector::gang_door(int fc, int fr, int gang, const MovementSystem& movement,
                                 IRng& rng, DoorPoint& out) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const auto cell_at = [&](int c, int r) -> const Cell* {
        if (c < 0 || r < 0) return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    };
    const Cell* cell = cell_at(fc, fr);
    const Cell* ft = cell ? type_cell(*cell) : nullptr;
    if (!ft) return false;
    int col = fc, row = fr;
    if (ft->type == 1) {   // 0x607530, the same Lot spiral as door_cell
        int px = fc, py = fr;
        ring_walk(fc, fr, 200, 160, [&](int x, int y) {
            px = x;
            py = y;
            return own_door(x, y, movement);
        });
        col = px;
        row = py;
        cell = cell_at(col, row);
        ft = cell ? type_cell(*cell) : nullptr;
        if (!ft) return false;
    }
    if (ft->type < 1 || ft->type > 10) return false;   // GetType 1..10
    if (col % 5 == 2 && row % 5 == 2) {
        // Column-major block slots, as buy_site_gate's ring; the held test forwards a part
        // to its master (gang_holds).
        const auto ring = [&](int bx, int by) {
            for (int v = 5; v < 20; v += 5)
                for (int i = 1; i < 4; ++i) {
                    if (v == 10 && i == 2) continue;   // the centre itself
                    const int cc = bx * 5 + v / 5, cr = by * 5 + i;
                    const Cell* c = cell_at(cc, cr);
                    if (!c || !gang_holds(*c, gang)) continue;
                    if (site_gate(cc, cr, movement, &rng)) {
                        col = cc;
                        row = cr;
                        return true;
                    }
                }
            return false;
        };
        if (ft->type == 2) {
            const std::int16_t tc = static_cast<std::int16_t>(
                cell->premises ? cell->premises->tile_col : 0xFFFF);
            const std::int16_t tr = static_cast<std::int16_t>(
                cell->premises ? cell->premises->tile_row : 0xFFFF);
            col = tc;
            row = tr;
            if (!cell_at(col, row) && !ring(tc / 5, tr / 5)) return false;
        } else if (!ring(col / 5, row / 5)) {
            col -= 1;
        }
        cell = cell_at(col, row);
        if (!cell) return false;
        if (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF) {
            col = cell->master_col;
            row = cell->master_row;
            cell = cell_at(col, row);
            if (!cell) return false;
        }
    }
    return door_scan(col, row, *cell, movement, rng, out);
}

// The door scan 0x6071E0 and 0x607530 share, on the resolved scan cell.
bool CivilianDirector::door_scan(int col, int row, const Cell& scan, const MovementSystem& movement,
                                 IRng& rng, DoorPoint& out) const {
    const Cell* cell = &scan;
    int side = static_cast<int>(rng.next_u32() % 4u);   // rand(0x13) % 4
    bool found = false;
    for (int k = 0; k < 4 && !found; ++k) {
        if (door_side_ok(col, row, side, *cell, movement)) found = true;
        else side = (side + 1) & 3;
    }
    if (!found) return false;
    const DoorSide& s = kSides[side];
    const TemplateExits ex = exits_[cell->word_0c];
    out.col = col + s.dx;
    out.row = row + s.dy;
    out.sub_x = 48;
    out.sub_y = 48;
    // The travel-axis sub: just inside the shared edge (one draw).
    const int jitter = static_cast<int>(rng.next_u32() % 12u);
    if (s.dx < 0) out.sub_x = 92 - jitter;
    else if (s.dx > 0) out.sub_x = jitter + 4;
    if (s.dy < 0) out.sub_y = 92 - jitter;
    else if (s.dy > 0) out.sub_y = jitter + 4;
    // The cross-axis sub = the door byte.
    if (s.sets_x) out.sub_x = ex[static_cast<std::size_t>(side)];
    else out.sub_y = ex[static_cast<std::size_t>(side)];
    return true;
}

// 0x606840 Pos6_pickRandomRoadSpot_weighted (the errand roll).
bool CivilianDirector::pick_destination(int cur_col, int cur_row,
                                        const MovementSystem& movement,
                                        IRng& rng, int& dest_col,
                                        int& dest_row, bool alias_reference) const {
    if (!grid_) return false;
    const int roll = static_cast<int>(rng.next_u32() % 10u);
    const int threshold = kPickThreshold[roll];
    const bool any_bank = (roll == 1);
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    if (fw == 0 || fh == 0) return false;
    bool accepted = false, stop = false;
    // 0x606840: the sample counter v15 is a BYTE (L24): the L79 exit (`v15 >= 100 &&
    // v3`) waits for the wrap back into 100..255 after a long empty search. No round cap
    // GUARD: kHangProbe, see above.
    std::uint8_t samples = 0;
    std::uint32_t empty_run = 0;
    bool probed = false;
    const auto acceptable_exists = [&]() {
        const int side_cur = river_.side(cur_col, cur_row);   // no acceptance yet: the entry reference
        for (std::uint32_t y = 0; y < fh; ++y)
            for (std::uint32_t x = 0; x < fw; ++x) {
                const Cell* c = grid_->at(x, y);
                const Cell* t = c ? type_cell(*c) : nullptr;
                if (!t || t->type < 2 || t->type > 11) continue;
                if ((t->order_flags & 0x4C0u) != 0 || t->works_state != 0) continue;
                if (!has_door(static_cast<int>(x), static_cast<int>(y), movement)) continue;
                if (!any_bank) {
                    const int a = river_.side(static_cast<int>(x), static_cast<int>(y));
                    if (a != 0 && side_cur != 0 && a != side_cur) continue;
                }
                return true;
            }
        return false;
    };
    for (; !stop; ++samples) {
        if (samples >= 100 && accepted) break;   // L79
        if (!accepted && !probed && ++empty_run > kHangProbe) {
            probed = true;
            if (!acceptable_exists()) return false;   // GUARD: retail never returns
        }
        const int x = static_cast<int>(rng.next_u32() % fw);
        const int y = static_cast<int>(rng.next_u32() % fh);
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                  static_cast<std::uint32_t>(y));
        // GetType (vt+0x20) 1..11 and not 1, the window (vt+0x88) & 0x4C0 clear and
        // the works state (vt+0xC8) zero, every one virtual on the sampled object, so a part
        // answers with its master's values (type_cell). +0x34 is never read.
        const Cell* t = c ? type_cell(*c) : nullptr;
        if (!t || t->type < 2 || t->type > 11) continue;
        if ((t->order_flags & 0x4C0u) != 0) continue;
        if (t->works_state != 0) continue;
        DoorPoint probe;
        if (!door_exit(x, y, movement, rng, probe)) continue;   // on a copy
        if (!any_bank) {
            const int a = river_.side(x, y), b = river_.side(cur_col, cur_row);
            if (a != 0 && b != 0 && a != b) continue;   // the other bank
        }
        const int lv = c->land_value;   // block+0x68
        if (threshold < lv && static_cast<int>(rng.next_u32() & 0xFFu) < lv)
            stop = true;
        accepted = true;
        dest_col = x;
        dest_row = y;
        if (alias_reference) {   // a2 IS the output slot: the next samples compare to this one
            cur_col = x;
            cur_row = y;
        }
    }
    return accepted;
}

void CivilianDirector::bind(EntityStore& entities, const CityGrid& grid,
                            MovementSystem& movement) {
    grid_ = &grid;
    civs_.clear();
    buildings_.clear();
    river_ = RiverCourse::from_grid(grid);
    for (const Cell& c : grid.cells()) {
        if (!building_class(c)) continue;
        // Replenish spawn cells: buildings a civilian can leave (a door onto
        // pavement — or, doorless, the fallback anchor).
        int ac = 0, ar = 0;
        if (!has_door(c.fine_col, c.fine_row, movement) &&
            !find_anchor(c.fine_col, c.fine_row, movement, ac, ar))
            continue;
        buildings_.push_back(pack_cell(c.fine_col, c.fine_row));
    }

    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 16) continue;
        Civ c;
        c.entity_index = static_cast<std::uint32_t>(i);
        c.mode = Mode::Inside;
        // All stock civilians depart in slot 0; stagger within ~1000 ticks
        // (1 slot) so 2,000 walkers don't pop out on the same tick.
        c.rest_ticks = static_cast<int>((e.id * 61u) % 1000u);
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        civs_.push_back(c);
        movement.ensure_agent(i);
        movement.set_controlled(i, true);
    }
}

int CivilianDirector::weekly_replenish(EntityStore& entities,
                                       MovementSystem& movement, IRng& rng,
                                       int target) {
    if (!grid_ || buildings_.empty()) return 0;
    int alive = 0;
    for (const Entity& e : entities.all())
        if (e.kind == EntityKind::Person && e.raw_tag == 16 && e.alive) ++alive;
    int spawned = 0;
    while (alive + spawned < target && spawned < 64) {   // bounded per week
        const std::uint32_t pick = buildings_[rng.next_u32() % buildings_.size()];
        Entity e;
        e.id = 0xFFE00000u + static_cast<std::uint32_t>(entities.id_size());
        e.kind = EntityKind::Person;
        e.raw_tag = 16;
        e.source_section = 0xFE;   // runtime replenish (not scenario data)
        e.gang = -1;
        e.fine_col = static_cast<std::uint16_t>(pick & 0xFFFF);
        e.fine_row = static_cast<std::uint16_t>(pick >> 16);
        e.sub_x = 48;
        e.sub_y = 48;
        // Mobile_init2's +0x24 roll (0x5D1FB0 -> 0x4A4380 ->
        // 0x5A2CD0) runs ahead of the class init's own picks.
        if (appearance_) roll_mobile_face(e, *appearance_, rng);
        if (appearance_ && appearance_->ready()) {
            // The AO2 init roll 0x460640 — gender bit0 = rand(0x18C)
            // % 10 < 1 (female), then the 0x666CC0 pick.
            e.gender = static_cast<std::uint8_t>((rng.next_u32() % 10u) >= 1u ? 1 : 2);
            if (!pick_appearance(e, *appearance_, rng))
                e.sprite_row = static_cast<std::uint16_t>(rng.next_u32() % 400u * 4u);
        } else {
            e.sprite_row = static_cast<std::uint16_t>(rng.next_u32() % 400u * 4u);
        }
        entities.add(e);
        const std::size_t idx = entities.size() - 1;
        Civ c;
        c.entity_index = static_cast<std::uint32_t>(idx);
        c.mode = Mode::Inside;
        c.rest_ticks = 16 + static_cast<int>(rng.next_u32() % 32u);
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        civs_.push_back(c);
        movement.ensure_agent(idx);
        movement.set_controlled(idx, true);
        ++spawned;
    }
    return spawned;
}

// 0x606DC0 (thunk 0x4013F7), the mode-3 redistribute pick.
bool CivilianDirector::pick_redistribute(const MovementSystem& movement, IRng& rng,
                                         int& col, int& row) const {
    if (!grid_) return false;
    static constexpr int kThreshold[10] = {10, 160, 160, 130, 110, 90, 70, 50, 30, 20};
    const int threshold = kThreshold[rng.next_u32() % 10u];   // rand(0x12) % 10
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    if (fw == 0 || fh == 0) return false;
    bool accepted = false, stop = false;
    // 0x606DC0: the sample counter v11 is a byte (L21); no round cap.
    std::uint8_t samples = 0;
    std::uint32_t empty_run = 0;
    bool probed = false;
    const auto acceptable_exists = [&]() {   // GUARD scan, no draws
        for (std::uint32_t y = 0; y < fh; ++y)
            for (std::uint32_t x = 0; x < fw; ++x) {
                const Cell* c = grid_->at(x, y);
                const Cell* t = c ? type_cell(*c) : nullptr;
                if (t && t->type >= 2 && t->type <= 11 &&
                    has_door(static_cast<int>(x), static_cast<int>(y), movement))
                    return true;
            }
        return false;
    };
    while (!stop) {
        if (samples >= 100 && accepted) break;
        if (!accepted && !probed && ++empty_run > kHangProbe) {
            probed = true;
            if (!acceptable_exists()) return false;   // GUARD: retail never returns
        }
        const int x = static_cast<int>(rng.next_u32() % fw);
        const int y = static_cast<int>(rng.next_u32() % fh);
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        ++samples;
        // vt+0x20 GetType in 1..11, then (the same cell again) not a Lot; a part answers
        // with its master's type.
        const Cell* t = c ? type_cell(*c) : nullptr;
        if (!t || t->type < 2 || t->type > 11) continue;
        DoorPoint probe;   // 0x6071E0 on a copy
        if (!door_exit(x, y, movement, rng, probe)) continue;
        const int lv = c->land_value;   // block+0x68
        if (threshold < lv && static_cast<int>(rng.next_u32() & 0xFFu) < lv) stop = true;
        accepted = true;
        col = x;
        row = y;
    }
    return accepted;
}

bool CivilianDirector::pick_home(const MovementSystem& movement, IRng& rng, int type,
                                 int& col, int& row) const {
    if (!grid_) return false;
    static constexpr int kThreshold[10] = {10, 160, 160, 130, 110, 90, 70, 50, 30, 20};
    const int threshold = kThreshold[rng.next_u32() % 10u];   // rand(0x12) % 10
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    if (fw == 0 || fh == 0) return false;
    bool accepted = false, stop = false;
    // 0x606FF0: the counter v9 is a BYTE (L18); no round cap.
    std::uint8_t samples = 0;
    std::uint32_t empty_run = 0;
    bool probed = false;
    const auto acceptable_exists = [&]() {   // GUARD scan, no draws
        for (std::uint32_t y = 0; y < fh; ++y)
            for (std::uint32_t x = 0; x < fw; ++x) {
                const Cell* c = grid_->at(x, y);
                const Cell* t = c ? type_cell(*c) : nullptr;
                if (t && t->type == type &&
                    has_door(static_cast<int>(x), static_cast<int>(y), movement))
                    return true;
            }
        return false;
    };
    while (!stop) {
        if (samples >= 100 && accepted) break;
        if (!accepted && !probed && ++empty_run > kHangProbe) {
            probed = true;
            if (!acceptable_exists()) return false;   // GUARD: retail never returns
        }
        const int x = static_cast<int>(rng.next_u32() % fw);
        const int y = static_cast<int>(rng.next_u32() % fh);
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        ++samples;
        const Cell* t = c ? type_cell(*c) : nullptr;   // vt+0x20 == a2 (a part: its master's)
        if (!t || t->type != type) continue;
        DoorPoint probe;   // 0x4065F0 = 0x6071E0 on the sample
        if (!door_exit(x, y, movement, rng, probe)) continue;
        const int lv = c->land_value;   // block+0x68
        if (threshold < lv && static_cast<int>(rng.next_u32() & 0xFFu) < lv) stop = true;
        accepted = true;
        col = x;
        row = y;
    }
    return accepted;
}

bool CivilianDirector::weekly_home(Entity& e, std::size_t index, MovementSystem& movement,
                                   IRng& rng) const {
    int hc = e.home_col, hr = e.home_row;
    if (!site_gate(hc, hr, movement, &rng)) {   // 0x408C33 = 0x609CF0
        if (!pick_home(movement, rng, 9, hc, hr)) return false;   // 0x40427D(9)
        e.home_col = static_cast<std::uint8_t>(hc);
        e.home_row = static_cast<std::uint8_t>(hr);
    }
    movement.cancel_goto(index);
    e.fine_col = static_cast<std::uint16_t>(hc);   // vt+4 SetPos, sub 0x3030
    e.fine_row = static_cast<std::uint16_t>(hr);
    e.sub_x = 48;
    e.sub_y = 48;
    // 0x5D1EC0 empties his goal stack (0x407FD1) before the
    // SetPos, and the step is the walk goal's (0x5D2740): he stands on the point.
    movement.halt_walk(e, index, rng);
    // D: 0x5D1EC0 action 2, the set's stand row, +0x0E / +0x10 / +0x0F := 0,
    // for every man, not only a walker (halt_walk acts on a walker alone).
    movement.stand_block(e, true, true);
    return true;
}

int CivilianDirector::weekly_redistribute(EntityStore& entities, MovementSystem& movement,
                                          IRng& rng) {
    if (!grid_ || buildings_.empty()) return 0;
    auto& all = entities.all_mutable();
    // (I9): the 0x660B70 walk's civ16 weekly 0x5D1EC0 for every
    // civilian first (the home gate / re-pick / home SetPos), then the
    // next update's mode-3 arm below (the 0x606DC0 pick).
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size() || c.yielded) continue;
        Entity& e = all[c.entity_index];
        if (!e.alive || !e.on_map()) continue;
        (void)weekly_home(e, c.entity_index, movement, rng);
    }
    int moved = 0;
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size() || c.yielded) continue;
        Entity& e = all[c.entity_index];
        if (!e.alive || !e.on_map()) continue;
        int x = 0, y = 0;
        if (!pick_redistribute(movement, rng, x, y)) continue;
        movement.cancel_goto(c.entity_index);
        e.fine_col = static_cast<std::uint16_t>(x);   // vt+4 SetPos, sub 0x3030
        e.fine_row = static_cast<std::uint16_t>(y);
        e.sub_x = 48;
        e.sub_y = 48;
        // His goals went in 0x5D1EC0 above (0x407FD1), so
        // nothing finishes a step after this SetPos either (one still walking because the
        // home pass found no home).
        movement.halt_walk(e, c.entity_index, rng);
        c.mode = Mode::Inside;   // mode 0: the next update rolls an errand
        c.rest_ticks = 0;
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        ++moved;
    }
    return moved;
}

bool CivilianDirector::person_errand(Entity& e, std::size_t entity_index,
                                     MovementSystem& movement, IRng& rng) const {
    if (!grid_) return false;
    int dbx = -1, dby = -1;   // 0x4056E1 -> 0x606840 from the man's position
    if (!pick_destination(e.fine_col, e.fine_row, movement, rng, dbx, dby)) return false;
    const bool run = (rng.next_u32() & 0x3Fu) == 0;   // rand(0x281) & 0x3F
    DoorPoint dest;                                    // 0x4065F0 -> 0x6071E0 on a copy
    if (!door_exit(dbx, dby, movement, rng, dest)) return false;
    DoorPoint out;
    if (movement.walkable(e.fine_col, e.fine_row)) {
        out.col = e.fine_col;
        out.row = e.fine_row;
        out.sub_x = e.sub_x;
        out.sub_y = e.sub_y;
    } else if (!door_exit(e.fine_col, e.fine_row, movement, rng, out)) {
        int ac = 0, ar = 0;
        if (!find_anchor(e.fine_col, e.fine_row, movement, ac, ar)) return false;
        out = DoorPoint{ac, ar, 48, 48};
    }
    movement.ensure_agent(entity_index);
    movement.set_controlled(entity_index, true);
    e.fine_col = static_cast<std::uint16_t>(out.col);
    e.fine_row = static_cast<std::uint16_t>(out.row);
    e.sub_x = static_cast<std::int8_t>(out.sub_x);
    e.sub_y = static_cast<std::int8_t>(out.sub_y);
    if (!movement.order_goto(entity_index, dest.col, dest.row)) return false;
    movement.set_dest_sub(entity_index, dest.sub_x, dest.sub_y);
    movement.set_run(entity_index, run);
    return true;
}

void CivilianDirector::tick(EntityStore& entities, MovementSystem& movement,
                            const OrderSystem* orders, IRng& rng, int tick_scale) {
    if (!grid_ || buildings_.empty()) return;
    auto& all = entities.all_mutable();
    // Is the directed walk the agent holds (in flight, or finished
    // and not yet read below) the errand this director issued? An errand runs
    // to a door point of c.building (door_exit's point, one cell off the
    // door cell on the door's side) and none is issued while an order is
    // current, so a walk to anywhere else was issued after it, by the order's
    // executor. Read off saved state only (the mode, the building, the
    // walk's destination): a loaded game decides as the running one did.
    const auto errand_walk_in_hand = [&](const Civ& c) {
        if (c.mode != Mode::Walking) return false;
        const MovementSystem::WalkProbe p = movement.walk_probe(c.entity_index);
        if (!p.has_agent || (!p.directed && !p.done)) return false;
        int col = 0, row = 0;
        const Cell* cell = nullptr;
        if (!door_cell(c.building_col, c.building_row, col, row, cell, movement)) return false;
        for (const DoorSide& s : kSides)
            if (p.dest_col == col + s.dx && p.dest_row == row + s.dy) return true;
        return false;
    };
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size()) continue;
        Entity& e = all[c.entity_index];
        if (!e.on_map()) continue;

        // Explicit orders take precedence over the wander loop.
        if (orders) {
            const OrderQueue* q = orders->queue(c.entity_index);
            if (q && q->has_current()) {
                if (!c.yielded) {
                    // The yield drops the errand walk and no other.
                    // Retail's flee (0x5DBF30) empties the goal stack itself
                    // (0x5631B0: the errand's walk goals), zeroes the errand
                    // machine's mode (order +0xC &= 0xFFFF83FF) and pushes the
                    // flee goal; nothing takes that goal off but its own end.
                    // This yield runs a tick after an order that started
                    // inside OrderSystem::tick (the flee) had its walk issued,
                    // and cancelling whatever was live left the executor
                    // waiting on a walk that was neither done nor active: the
                    // shot-at civilian stood where he was.
                    // The dropped errand's step goes with its goals (0x5631B0
                    // destroys them; the step is the walk goal's, 0x5D2740),
                    // so he stands where he is instead of finishing his leg.
                    if (errand_walk_in_hand(c)) {
                        movement.cancel_goto(c.entity_index);
                        movement.halt_walk(e, c.entity_index, rng);
                    }
                    c.yielded = true;
                }
                continue;
            }
            if (c.yielded) {   // order finished: resume from wherever we are
                c.yielded = false;
                c.mode = Mode::Inside;
                c.building_col = e.fine_col;
                c.building_row = e.fine_row;
                c.rest_ticks = 16 + static_cast<int>(rng.next_u32() % 32u);
            }
        }

        // 0x5D25A0 (vt+0x84): the errand from where the civilian is (c.building_*): the 0x606840
        // roll, the run bit, the door snap, the leave and the walk. False = no destination / exit
        // (GUARD: only a map retail would hang on); the caller rests 64.
        const auto start_errand = [&]() -> bool {
            int dbx = -1, dby = -1;
            if (!pick_destination(c.building_col, c.building_row, movement, rng, dbx, dby))
                return false;
            // (I7): 0x5D25A0 rolls the run bit right after the
            // destination (order+12 bit 4 = (rand(0x281) & 0x3F) == 0 —
            // the 1-in-64 runners), ahead of the door snap.
            const bool run = (rng.next_u32() & 0x3Fu) == 0;
            // 0x5D25A0: the route runs to the destination's door point.
            DoorPoint dest;
            if (!door_exit(dbx, dby, movement, rng, dest)) return false;
            // Leave: through a door of the current building (0x6071E0); a
            // civilian already outdoors (a finished order, an unreachable
            // errand) walks on from where he stands; a doorless building
            // falls back to its nearest walkable cell.
            DoorPoint out;
            const bool outdoors = movement.walkable(c.building_col, c.building_row);
            if (outdoors) {
                out.col = e.fine_col;
                out.row = e.fine_row;
                out.sub_x = e.sub_x;
                out.sub_y = e.sub_y;
            } else if (!door_exit(c.building_col, c.building_row, movement, rng, out)) {
                int ac = 0, ar = 0;
                if (!find_anchor(c.building_col, c.building_row, movement, ac, ar))
                    return false;   // boxed-in building: try again later
                out = DoorPoint{ac, ar, 48, 48};
            }
            e.fine_col = static_cast<std::uint16_t>(out.col);
            e.fine_row = static_cast<std::uint16_t>(out.row);
            e.sub_x = static_cast<std::int8_t>(out.sub_x);
            e.sub_y = static_cast<std::int8_t>(out.sub_y);
            c.building_col = static_cast<std::uint16_t>(dbx);
            c.building_row = static_cast<std::uint16_t>(dby);
            movement.order_goto(c.entity_index, dest.col, dest.row);
            movement.set_dest_sub(c.entity_index, dest.sub_x, dest.sub_y);
            movement.set_run(c.entity_index, run);
            c.mode = Mode::Walking;
            return true;
        };

        if (c.mode == Mode::Inside) {
            c.rest_ticks -= tick_scale;
            if (c.rest_ticks > 0) continue;
            if (!start_errand()) c.rest_ticks = 64;
            continue;
        }

        // Walking: the walk's goals ended. 0x5D2740 phase 1, taken whether or
        // not the walker reached the door.
        if (!movement.goto_done(c.entity_index)) continue;
        const bool arrived = movement.goto_arrived(c.entity_index);
        movement.cancel_goto(c.entity_index);
        const auto rest_inside = [&]() {   // phase 2: 0x565C30(0, rand(0x286) % 32 + 16)
            c.rest_ticks = static_cast<int>(rng.next_u32() % 32u) + 16;
            c.mode = Mode::Inside;
        };
        // L477 (@0x5D285A): rand(0x285) & 7 == 0 -> phase 2 and nothing else (no gate, no entry).
        if ((rng.next_u32() & 7u) == 0) {
            c.building_col = e.fine_col;   // he stays where the walk ended
            c.building_row = e.fine_row;
            rest_inside();
            continue;
        }
        // L482 (@0x5D287F): 0x609CF0 on the walk's building (order +0x14), one rand(0x13) % 4.
        if (!site_gate(c.building_col, c.building_row, movement, &rng)) {
            // Refused -> LABEL_18: vt+0x84 = 0x5D25A0, a new errand at once, from where he
            // stands (no rest; GUARD false path rests 64).
            c.building_col = e.fine_col;
            c.building_row = e.fine_row;
            if (!start_errand()) {
                c.rest_ticks = 64;
                c.mode = Mode::Inside;
            }
            continue;
        }
        // Passed: L484 0x568870 = the entry walk to the building cell, then phase 2 (the rest).
        // CHOICE (stand-in models the entry walk): a walker that reached the door is
        // set down on the building cell; one that gave up stays outdoors. The door-dwell term
        // 64 + rand & 0x7F is the old stand-in for the entry's time (own it).
        if (arrived) {
            e.fine_col = c.building_col;
            e.fine_row = c.building_row;
            e.sub_x = 48;
            e.sub_y = 48;
            movement.stand_block(e, false, true);   // R3: Stand + its row
        } else {
            c.building_col = e.fine_col;
            c.building_row = e.fine_row;
        }
        const int dwell = 64 + static_cast<int>(rng.next_u32() & 0x7Fu);
        rest_inside();
        c.rest_ticks += dwell;
    }
}

}  // namespace goc::core
