#include "core/move/civilian_director.h"
#include "core/rng/draw_trace.h"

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
// point goes through 0x5C4610 (the part's master, a 6 / 7 / 8 cell's anchor).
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
        ring_walk(fc, fr, grid_->search_w(), grid_->search_h(), [&](int x, int y) {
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
        // 0x6071E0: 0x408AEE = 0x5C4610 on the new point (a part: its master; a type 6 / 7 / 8
        // cell: its compound's anchor), then the cell there.
        resolve_5c4610(col, row, movement);
        cell = at(col, row);
        if (!cell) return false;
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

bool CivilianDirector::stop12_on_top(std::size_t entity_index) const {
    for (const Civ& c : civs_)
        if (c.entity_index == entity_index)
            return !c.yielded && c.stop12 && c.mode == Mode::Inside && c.rest_ticks >= 0 &&
                   c.act_stage == 0;
    return false;
}

bool CivilianDirector::has_door(int fc, int fr, const MovementSystem& movement) const {
    int col = 0, row = 0;
    const Cell* cell = nullptr;
    if (!door_cell(fc, fr, col, row, cell, movement)) return false;
    for (int side = 0; side < 4; ++side)
        if (door_side_ok(col, row, side, *cell, movement)) return true;
    return false;
}

bool CivilianDirector::door_exit_5c4610(int fc, int fr, const MovementSystem& movement, IRng& rng,
                                        DoorPoint& out) const {
    if (door_exit(fc, fr, movement, rng, out)) return true;
    int col = fc, row = fr;
    resolve_5c4610(col, row, movement);
    return door_exit(col, row, movement, rng, out);
}

// 0x60A510 (060/0060A510.txt, whole): GetType 1..10 at the point; a block centre (x % 5 == 2 and
// y % 5 == 2) jumps to the office's link tile (a type-2 cell) or steps one column west, and that cell
// must be GetType 1..10 too (no master forward, no Lot spiral, no draw: 0x6071E0's extras are not
// here); any of the four template sides (vt+0x1C of the last cell) with a door onto a pavement cell
// passes.
bool CivilianDirector::door_60a510(int fc, int fr, const MovementSystem& movement) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const auto at = [&](int c, int r) -> const Cell* {
        if (c < 0 || r < 0) return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    };
    const auto built = [&](const Cell* c) {
        const Cell* t = c ? type_cell(*c) : nullptr;
        return t && t->type >= 1 && t->type <= 10;
    };
    int col = fc, row = fr;
    const Cell* cell = at(col, row);
    if (!built(cell)) return false;
    if (col % 5 == 2 && row % 5 == 2) {
        if (type_cell(*cell)->type == 2) {
            col = cell->premises ? cell->premises->tile_col : 0xFFFF;
            row = cell->premises ? cell->premises->tile_row : 0xFFFF;
        } else {
            col -= 1;
        }
        cell = (col >= 0xFFFF || row >= 0xFFFF) ? nullptr : at(col, row);
        if (!built(cell)) return false;
    }
    for (int side = 0; side < 4; ++side)
        if (door_side_ok(col, row, side, *cell, movement)) return true;
    return false;
}

// 0x5C4610 (005C4610.txt, thunk 0x408AEE): the point's cell GetType picks the arm. 3 / 9: the
// master link (vt+0x11C answers a part's master, the masters' slot returns 0: the point stays).
// 6 / 7 / 8: 0x5C4950 / 0x5C4700 / 0x5C4A60 over the block's nine inner cells (dword_7A45D0 /
// dword_7A4718 rows are permutations of (1..3, 1..3); only the minimum is kept, so the order does
// not matter): a cell of the same GetType (7: the same charity kind 0x55EBD0; 8: the same civic
// sub-kind 0x6FD860) that passes 0x60A510 competes on (col, row), least col then least row; the
// initial best is the block's far corner (bx + 5, by + 5), which a type 6 / 7 block with no
// passing cell keeps (retail reads it as the new point, OB row). Type 8 only: with no passing
// cell the first cell of the sub-kind in the block, x outer then y (no door test).
void CivilianDirector::resolve_5c4610(int& col, int& row, const MovementSystem& movement) const {
    if (!grid_ || col < 0 || row < 0) return;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    if (!c) return;
    if (c->type == 3 || c->type == 9) {
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
            col = c->master_col;
            row = c->master_row;
        }
        return;
    }
    if (c->type != 6 && c->type != 7 && c->type != 8) return;
    const int bx = col - col % 5, by = row - row % 5;
    const auto kind_of = [&](const Cell& x) {
        return c->type == 7 ? grid_->charity_subkind(x.fine_col, x.fine_row)
                            : static_cast<int>(x.civic_kind);
    };
    const int want = kind_of(*c);
    int best_c = bx + 5, best_r = by + 5;
    bool any = false;
    for (int dx = 1; dx <= 3; ++dx)
        for (int dy = 1; dy <= 3; ++dy) {
            const Cell* s = grid_->at(static_cast<std::uint32_t>(bx + dx), static_cast<std::uint32_t>(by + dy));
            if (!s || s->type != c->type) continue;
            if (c->type != 6 && kind_of(*s) != want) continue;
            if (!door_60a510(bx + dx, by + dy, movement)) continue;
            any = true;
            if (best_c > bx + dx || (best_c == bx + dx && best_r > by + dy)) {
                best_c = bx + dx;
                best_r = by + dy;
            }
        }
    if (!any && c->type == 8) {
        for (int dx = 0; dx < 5 && !any; ++dx)
            for (int dy = 0; dy < 5 && !any; ++dy) {
                const Cell* s = grid_->at(static_cast<std::uint32_t>(bx + dx), static_cast<std::uint32_t>(by + dy));
                if (s && s->type == 8 && kind_of(*s) == want) {
                    any = true;
                    best_c = bx + dx;
                    best_r = by + dy;
                }
            }
    }
    if (fix_original_bugs_ && !any) return;
    col = best_c;
    row = best_r;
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

// 0x6071E0 on the Pos6 (col, row, sub_x, sub_y) in place. door_cell
// leaves (c, r) at the Lot spiral's cell / the redirected cell (0x6071E0 writes *this
// there,)
// even when its type gate then fails, and the subs are only written by a door found.
bool CivilianDirector::pos_door_exit(int& col, int& row, int& sub_x, int& sub_y,
                                     const MovementSystem& movement, IRng& rng) const {
    int c = col, r = row;
    const Cell* cell = nullptr;
    const bool ok = door_cell(col, row, c, r, cell, movement);
    col = c;
    row = r;
    if (!ok || !cell) return false;
    DoorPoint p;
    if (!door_scan(c, r, *cell, movement, rng, p)) return false;
    col = p.col;
    row = p.row;
    sub_x = p.sub_x;
    sub_y = p.sub_y;
    return true;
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
        ring_walk(fc, fr, grid_->search_w(), grid_->search_h(), [&](int x, int y) {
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

// 0x65FA00 f.774-f.792: n = C[0] - the city+0x04 count (the live tag-16 civilians AND
// the class-24 priests the list also holds), computed once, no per-week cap; each civilian is
// new(0x70) + 0x5D1D20 + vt+0xC = 0x5D1FB0 (the caller's `init`, person_init.h), then appended.
// The init places him (home pick 9, position pick); a world where the picks find nothing keeps
// the old stand-in cell (a random building, fixture CHOICE).
int CivilianDirector::weekly_replenish(EntityStore& entities,
                                       MovementSystem& movement, IRng& rng,
                                       int target,
                                       const std::function<void(Entity&)>& init) {
    if (!grid_ || buildings_.empty() || !init) return 0;
    int alive = 0;
    for (const Entity& e : entities.all())
        if (e.alive && ((e.kind == EntityKind::Person && e.raw_tag == 16) ||
                        (e.kind == EntityKind::Building && e.raw_tag == 24)))
            ++alive;
    const int n = target - alive;
    int spawned = 0;
    for (int m = 0; m < n; ++m) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 16;
        e.source_section = 0xFE;   // runtime replenish (not scenario data)
        e.gang = -1;
        e.sub_x = 48;
        e.sub_y = 48;
        init(e);
        if (!e.has_home) {
            const std::uint32_t pick = buildings_[rng.next_u32() % buildings_.size()];
            e.fine_col = static_cast<std::uint16_t>(pick & 0xFFFF);
            e.fine_row = static_cast<std::uint16_t>(pick >> 16);
        }
        entities.add(e);
        const std::size_t idx = entities.size() - 1;
        Civ c;
        c.entity_index = static_cast<std::uint32_t>(idx);
        // 1i: a fresh civilian has no order record; 0x5D2740 f.451-f.459 creates it with
        // code 0 and his first update runs the errand - no rest, no draw.
        c.mode = Mode::Inside;
        c.code = 0;
        c.stop12 = false;
        c.rest_ticks = -1;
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

bool CivilianDirector::weekly_home_cell(int& hc, int& hr, const MovementSystem& movement,
                                        IRng& rng) const {
    if (site_gate(hc, hr, movement, &rng)) return true;   // 0x408C33 = 0x609CF0
    return pick_home(movement, rng, 9, hc, hr);            // 0x40427D(9)
}

bool CivilianDirector::weekly_home(Entity& e, std::size_t index, MovementSystem& movement,
                                   IRng& rng) const {
    int hc = e.home_col, hr = e.home_row;
    if (!weekly_home_cell(hc, hr, movement, rng)) return false;
    e.home_col = static_cast<std::uint8_t>(hc);
    e.home_row = static_cast<std::uint8_t>(hr);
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
                                          IRng& rng, OrderSystem* orders) {
    if (!grid_ || buildings_.empty()) return 0;
    auto& all = entities.all_mutable();
    // (I9): the 0x660B70 walk's civ16 weekly 0x5D1EC0 for every
    // civilian first (the home gate / re-pick / home SetPos), then the
    // next update's mode-3 arm below (the 0x606DC0 pick).
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size()) continue;
        Entity& e = all[c.entity_index];
        if (!e.alive) continue;
        e.marker1 = 0;   // 0x5D1EC0 L26
        if (!e.on_map()) continue;
        // 0x660B70 /88-91 calls every live bank member. 0x5D1EC0
        // drops even a yielded walk or flee, then takes him home.
        // 0x5D2740 /494-498 reads order +16, not whether
        // someone interrupted the walk. 0x5DBF30 replaces goals
        // only. A zero-kind GoTo under the flee still takes mode 3.
        // Nonzero kinds resume from home via vt+84 (0x5D25A0).
        if (c.yielded && orders) {
            const auto* q = orders->queue(c.entity_index);
            const auto* current = q ? q->current() : nullptr;
            c.yielded = current && current->kind != OrderKind::GoTo;
            orders->delete_current(c.entity_index);   // preserve pending orders
        }
        e.flee_from1 = 0;
        e.flee_walk = false;
        act_clear(c, movement);
        c.onlook_rest = c.rest_ticks = -1;
        c.stop12 = false;
        c.onlook_target1 = c.stop12_target1 = 0;
        movement.cancel_goto(c.entity_index);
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
        c.code = 0;
        c.stop12 = false;
        c.rest_ticks = -1;
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        ++moved;
    }
    return moved;
}

// Stage 2 (lane gaps1to1 r5): 0x564060's start arm: the door scan
// 0x4065F0 = 0x6071E0 on the start copy; none found: the master 0x408AEE = 0x5C4610 and the scan
// again (a part of a multi-cell building has its door on the master's frontage).
static bool start_door_scan(const CivilianDirector& d, const CityGrid* grid, int fc, int fr,
                            const MovementSystem& movement, IRng& rng,
                            CivilianDirector::DoorPoint& out) {
    (void)grid;
    return d.door_exit_5c4610(fc, fr, movement, rng, out);
}

void CivilianDirector::push_errand_goals(Entity& e, std::size_t entity_index, MovementSystem& movement,
                              IRng& rng, const CivilianDirector::DoorPoint& out,
                              const CivilianDirector::DoorPoint& dest, bool walk_out) {
    // 0x5D25A0: build the whole list BEFORE vt+0x80. 0x402BB2 cuts
    // that list once, including the turn from the start connector onto
    // the pavement. The members' 0x562990 rolls do not run here.
    if (movement.has_router()) {
        std::vector<MovementSystem::WorldGoal> goals;
        movement.route_goals(entity_index, out.col, out.row, out.sub_x, out.sub_y,
                             dest.col, dest.row, dest.sub_x, dest.sub_y, 1, goals, nullptr,
                             &rng, true);
        if (walk_out) {
            const auto leave = movement.leg_goals(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                                   out.col, out.row, out.sub_x, out.sub_y);
            goals.insert(goals.begin(), leave.begin(), leave.end());
        }
        movement.set_goals(entity_index, e, goals, true);
    } else if (walk_out) {
        movement.walk_out_to(e, entity_index, out.col, out.row, out.sub_x, out.sub_y);
    }
}

bool CivilianDirector::person_errand(Entity& e, std::size_t entity_index,
                                     MovementSystem& movement, IRng& rng) const {
    if (!grid_) return false;
    int dbx = -1, dby = -1;   // 0x4056E1 -> 0x606840 from the man's position
    if (!pick_destination(e.fine_col, e.fine_row, movement, rng, dbx, dby)) return false;
    const bool run = (rng.next_u32() & 0x3Fu) == 0;   // rand(0x281) & 0x3F
    DoorPoint dest;                                    // 0x4065F0 -> 0x6071E0 on a copy
    if (!door_exit(dbx, dby, movement, rng, dest)) return false;
    // Stage 2 (lane gaps1to1 r5): a man inside walks out to the door the
    // scan found (0x568870 case 0 -> 0x564060's start arm, L74's 0x565120 first; walk_out_to),
    // no set-down; the doorless fallback stays a set-down (named in start_errand).
    DoorPoint out;
    bool walk_out = false;
    if (movement.walkable(e.fine_col, e.fine_row)) {
        out.col = e.fine_col;
        out.row = e.fine_row;
        out.sub_x = e.sub_x;
        out.sub_y = e.sub_y;
    } else if (start_door_scan(*this, grid_, e.fine_col, e.fine_row, movement, rng, out)) {
        walk_out = true;
    } else {
        int ac = 0, ar = 0;
        if (!find_anchor(e.fine_col, e.fine_row, movement, ac, ar)) return false;
        out = DoorPoint{ac, ar, 48, 48};
    }
    movement.ensure_agent(entity_index);
    movement.set_controlled(entity_index, true);
    if (!walk_out) {
        e.fine_col = static_cast<std::uint16_t>(out.col);
        e.fine_row = static_cast<std::uint16_t>(out.row);
        e.sub_x = static_cast<std::int8_t>(out.sub_x);
        e.sub_y = static_cast<std::int8_t>(out.sub_y);
    }
    if (!movement.order_goto(entity_index, dest.col, dest.row)) return false;
    movement.set_dest_sub(entity_index, dest.sub_x, dest.sub_y);
    movement.set_run(entity_index, run);
    // The free hood uses the same vt+0x84 (0x5D25A0) as a
    // class-16 civilian. 0x6F65C0 draws only with a top goal.
    push_errand_goals(e, entity_index, movement, rng, out, dest, walk_out);
    if (movement.goto_active(entity_index)) (void)rng.next_u32();
    return true;
}

void CivilianDirector::update_one(Civ& c, EntityStore& entities, MovementSystem& movement, const OrderSystem* orders, IRng& rng, int tick_scale) {
    const DrawScope draw_scope(c.entity_index, DrawSys::Civilian);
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
        // Stage 2: the entry walk (code 2) runs to the building cell itself.
        if (c.code == 2 && p.dest_col == c.building_col && p.dest_row == c.building_row) return true;
        int col = 0, row = 0;
        const Cell* cell = nullptr;
        if (!door_cell(c.building_col, c.building_row, col, row, cell, movement)) return false;
        for (const DoorSide& s : kSides)
            if (p.dest_col == col + s.dx && p.dest_row == row + s.dy) return true;
        return false;
    };
    if (c.entity_index >= all.size()) return;
    Entity& e = all[c.entity_index];
    if (!e.on_map()) return;

    // Explicit orders take precedence over the wander loop. So do the run from a gunman (goal 5,
    // 0x5DBF30) and a fist fight (goal 13, 0x4E0C90): both empty his goal stack (0x5631B0) without
    // an order of their own, and when they end he starts a new errand as after an order.
    const bool on_reaction = e.flee_from1 != 0 || movement.pinned(c.entity_index);
    if (orders || on_reaction || c.yielded) {
        const OrderQueue* q = orders ? orders->queue(c.entity_index) : nullptr;
        if (on_reaction || (q && q->has_current())) {
            step_tick(e, c.entity_index);   // CIVACT: +0x44 (0x5D2740 L505), his order's goals run
            if (!c.yielded) {
                // CIVACT: the flee 0x5DBF30 (and every order start) empties the goal stack
                // (0x5631B0), the act goal and its detour with it.
                act_clear(c, movement);
                c.onlook_rest = -1;   // B: a join's Stop goes too (0x5631B0)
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
            return;
        }
        if (c.yielded) {   // order finished: resume from wherever we are
            c.yielded = false;
            // 1h: the flee (0x5DBF30 f.30-f.31) emptied the goals and zeroed the code;
            // when its goal ends the stack is empty and code 0 runs the errand (1b) in the same
            // update - no rest, no draw. The errand below runs on this same director tick.
            c.mode = Mode::Inside;
            c.code = 0;
            c.stop12 = false;
            c.rest_ticks = -1;
            c.building_col = e.fine_col;
            c.building_row = e.fine_row;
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
        // Stage 2 (lane gaps1to1 r5): the leave is walked. 0x5D25A0's
        // walk 0x401B5E = 0x568870 case 0 -> 0x564060 from his Pos6: its start arm (0x6071E0
        // on the start copy) pushes 0x565120(his Pos6 -> the door point) as the
        // first goal (L74) and the route runs from the door (MovementSystem::walk_out_to;
        // was a set-down on the door point). The doorless fallback stays a set-down on the
        // nearest walkable cell (REDUCTION, named: the stand-in for 0x564060's route from
        // inside the building / vt+0x30 = 0x5DB940).
        DoorPoint out;
        // The start arm reads his own Pos6 (0x6064C0 on the copy of a3): one who stands
        // outdoors walks from there.
        const bool outdoors = movement.walkable(c.building_col, c.building_row) ||
                              movement.walkable(e.fine_col, e.fine_row);
        bool walk_out = false;
        if (outdoors) {
            out.col = e.fine_col;
            out.row = e.fine_row;
            out.sub_x = e.sub_x;
            out.sub_y = e.sub_y;
        } else if (start_door_scan(*this, grid_, c.building_col, c.building_row, movement, rng,
                                   out)) {
            walk_out = true;
        } else {
            int ac = 0, ar = 0;
            if (!find_anchor(c.building_col, c.building_row, movement, ac, ar))
                return false;   // boxed-in building: try again later
            out = DoorPoint{ac, ar, 48, 48};
        }
        if (!walk_out) {
            e.fine_col = static_cast<std::uint16_t>(out.col);
            e.fine_row = static_cast<std::uint16_t>(out.row);
            e.sub_x = static_cast<std::int8_t>(out.sub_x);
            e.sub_y = static_cast<std::int8_t>(out.sub_y);
        }
        c.building_col = static_cast<std::uint16_t>(dbx);
        c.building_row = static_cast<std::uint16_t>(dby);
        movement.order_goto(c.entity_index, dest.col, dest.row);
        movement.set_dest_sub(c.entity_index, dest.sub_x, dest.sub_y);
        movement.set_run(c.entity_index, run);
        push_errand_goals(e, c.entity_index, movement, rng, out, dest, walk_out);
        c.mode = Mode::Walking;
        c.code = 1;                 // 0x5D25A0 f.32: code := 1
        // f.49 vt+0x80 = 0x5D7110: rand(0x296) at its head; & 7 == 0 clears +0x64 bit 7 (L87).
        if ((rng.next_u32() & 7u) == 0) c.act_bit = false;
        return true;
    };

    // A fight can start and end between two of his updates. It emptied the goal stack (0x5631B0), the
    // act with the walk under it, so an act whose walk is gone goes too: its picture is not coming back.
    if (c.act_stage != 0 && c.mode == Mode::Walking) {
        const MovementSystem::WalkProbe p = movement.walk_probe(c.entity_index);
        if (p.has_agent && !p.directed && !p.done) act_clear(c, movement);
    }

    // CIVACT: +0x44 steps once per update that finds a goal on his stack (0x5D2740 L505;
    // the empty-stack phase-1 arms return before it): the act or its detour, the
    // errand's walk goals, or the Stop goal.
    if (c.act_stage != 0 || (c.mode == Mode::Walking && !movement.goto_done(c.entity_index)) ||
        (c.mode == Mode::Inside && c.rest_ticks >= 0))
        step_tick(e, c.entity_index);
    if (c.act_stage != 0) {   // 0x5D2740 case 2 (detour) / case 0xE (the act) on top
        act_update(c, e, movement, rng, tick_scale);
        return;
    }

    if (c.mode == Mode::Inside) {
        // 0x5D2740 f.519-f.560, the Stop goal executor (goal 1, mode 0): popped on the first
        // update with frame byte 0 and count <= 0 (its update then ends); otherwise the count
        // drops by the speed after the test, clamped at 0. A hidden indoor civilian steps no
        // stand row, so his frame never leaves 0 (kept 0 here for a man loaded mid-stand).
        // Round 10: the joins' Stop is goal 12 (0x5DD910 / 0x5DD870 push it with
        // 0x402DB0 -> 0x565790), so its update is 0x5D2740 case 0xC, not the
        // goal-1 executor below:
        //  - count (+8, a signed word) <= 0: the goal pops (0x4030D5, deleted), +15 := 0, his
        //    +0x68 leaves when its +0x24 byte is 3 (the body marker: vt+4, +0x68 := 0), then
        //    vt+0x80 (LABEL_646: the civilian's 0x5D7110, act_vt80) and the update ends;
        //  - else the loop step (MovementSystem::stop12_loop: at frame 0 he faces the +12 man
        //    and draws the action; the frame steps; the count drops by the speed, no floor).
        // The count is kept clamped at 0 here (rest_ticks -1 means no Stop): only its sign is
        // read, so the pop falls on the same update.
        if (c.rest_ticks >= 0 && c.stop12) {
            if (c.rest_ticks <= 0) {
                c.stop12 = false;
                c.stop12_target1 = 0;
                c.rest_ticks = -1;
                e.frame = 0;
                const auto me1 = static_cast<std::uint32_t>(c.entity_index) + 1u;
                if (e.marker1 != 0 && e.marker1 <= movement.records().size() &&
                    movement.records()[e.marker1 - 1].mode == MovementSystem::kRecordBody) {
                    movement.record_remove(e.marker1, me1);
                    e.marker1 = 0;
                }
                act_vt80(c, e, movement, rng);
                return;
            }
            const Entity* tg = c.stop12_target1 != 0 && c.stop12_target1 <= all.size()
                                   ? &all[c.stop12_target1 - 1]
                                   : nullptr;
            c.rest_ticks = std::max(0, movement.stop12_loop(e, c.rest_ticks, tg, rng, tick_scale));
            return;
        }
        if (c.rest_ticks >= 0) {
            if (c.rest_ticks <= 0 && e.frame != 0 && !movement.walkable(e.fine_col, e.fine_row))
                e.frame = 0;
            if (e.frame == 0 && c.rest_ticks <= 0) {
                c.stop12 = false;
                c.rest_ticks = -1;
                return;
            }
            c.rest_ticks = std::max(0, c.rest_ticks - tick_scale);
            return;
        }
        if (c.code == 2) {
            // 1d (f.488-f.493): n = rand(0x286) % 32 + 16, 0x565C30(goals, 0, n), code := 0,
            // vt+0x80 (rand(0x296)).
            movement.stand_block(e, false, true);   // the stand row (0x5D7110: action 2)
            c.rest_ticks = static_cast<int>(rng.next_u32() % 32u) + 16;
            c.code = 0;
            if ((rng.next_u32() & 7u) == 0) c.act_bit = false;   // vt+0x80: rand(0x296), L87
            return;
        }
        // Code 0 (and any other): the errand (1b). GUARD false path rests 64.
        if (!start_errand()) c.rest_ticks = 64;
        return;
    }

    // Walking: the walk's goals ended. 0x5D2740 phase 1, taken whether or
    // not the walker reached the door.
    if (!movement.goto_done(c.entity_index)) {
        // No walk in flight and none finished: it was taken from him (a run or a fight saved by an
        // older version). Empty stack: a new errand from where he stands.
        const MovementSystem::WalkProbe p = movement.walk_probe(c.entity_index);
        if (!p.has_agent || p.directed || p.done) return;
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        c.mode = Mode::Inside;
        c.code = 0;
        c.stop12 = false;
        c.rest_ticks = -1;
        c.onlook_rest = -1;
        if (!start_errand()) c.rest_ticks = 64;
        return;
    }
    if (c.onlook_rest >= 0) {
        // B: the join's Stop is under the walk (0x5DD910): it is the top goal
        // now (case 1), not the empty-stack arms below. The walk's last pop ran vt+0x80 (the
        // mover's civ_vt80): the stand row.
        movement.cancel_goto(c.entity_index);
        movement.stand_block(e, false, true);
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        c.mode = Mode::Inside;
        c.rest_ticks = c.onlook_rest;
        c.stop12 = true;   // The join's Stop is goal type 12
        c.stop12_target1 = c.onlook_target1;   // round 10: its +12
        c.onlook_rest = -1;
        c.onlook_target1 = 0;
        return;
    }
    const bool arrived = movement.goto_arrived(c.entity_index);
    const bool ran = movement.running(c.entity_index);
    movement.cancel_goto(c.entity_index);
    if (c.code == 2) {
        // Stage 2: the entry walk (below) ended; the empty-stack update
        // reads code 2 (0x5D2740, 1d): n = rand(0x286) % 32 + 16, the stand
        // 0x565C30(0, n), code := 0, vt+0x80.
        if (!arrived) {
            c.building_col = e.fine_col;
            c.building_row = e.fine_row;
        }
        c.mode = Mode::Inside;
        c.stop12 = false;
        movement.stand_block(e, false, true);   // the stand row (0x5D7110: action 2)
        c.rest_ticks = static_cast<int>(rng.next_u32() % 32u) + 16;
        c.code = 0;
        if ((rng.next_u32() & 7u) == 0) c.act_bit = false;   // vt+0x80: rand(0x296), L87
        return;
    }
    // L477 (@0x5D285A): rand(0x285) & 7 == 0 -> code := 2 and the update ends (1c.1: no gate,
    // no entry, no vt+0x80). He stands where the walk ended; the next update runs 1d.
    if ((rng.next_u32() & 7u) == 0) {
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        c.mode = Mode::Inside;
        c.code = 2;
        c.stop12 = false;
        c.rest_ticks = -1;
        return;
    }
    // L482 (@0x5D287F): 0x609CF0 on the walk's building (order +0x14), one rand(0x13) % 4.
    if (!site_gate(c.building_col, c.building_row, movement, &rng)) {
        // Refused -> LABEL_18: vt+0x84 = 0x5D25A0, a new errand at once, from where he
        // stands (no rest; GUARD false path rests 64).
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        c.mode = Mode::Inside;
        c.code = 0;
        c.stop12 = false;
        c.rest_ticks = -1;
        if (!start_errand()) c.rest_ticks = 64;
        return;
    }
    // Passed: L484 0x401B5E = 0x568870 case 0, the walk from his Pos6 to the order's +0x14
    // (the building cell) with the order's run bit, code := 2, vt+0x80. The old
    // 64 + rand & 0x7F door dwell is gone (3: no such term in 0x5D2740).
    // Stage 2 (lane gaps1to1 r5): the walk is MovementSystem's
    // 0x564060 (its destination arm: the door scan, the route to the door point and the
    // 0x565120 leg onto the building cell); was a set-down on the cell for a walker that
    // reached the door (CHOICE retired). One that gave up walks too, from where he stands,
    // as retail's walk does. When it ends the code-2 arm above runs.
    movement.order_goto(c.entity_index, c.building_col, c.building_row);
    movement.set_run(c.entity_index, ran);
    if ((rng.next_u32() & 7u) == 0) c.act_bit = false;   // L489 vt+0x80: rand(0x296), L87
    c.mode = Mode::Walking;
    c.code = 2;
    c.stop12 = false;
    c.rest_ticks = -1;
}

void CivilianDirector::tick(EntityStore& entities, MovementSystem& movement,
                            const OrderSystem* orders, IRng& rng, int tick_scale) {
    if (!grid_ || buildings_.empty()) return;
    for (Civ& c : civs_) update_one(c, entities, movement, orders, rng, tick_scale);
}

// ---- CIVACT (lane civilians): the civilian's ambient act, 0x5DDDC0 / 0x5D7110 case 0xE /
// 0x5D2740 case 0xE (05D/005DDDC0.txt, 05D/005D7110.txt, 05D/005D2740.txt).
// Reachable sub-kinds for a civilian (anim set 0): 2, 5, 6 (in place) and 7 (a
// 0x565120 detour to a spot against the block's building side, the act, the detour back).
// REDUCTION: sub-kind 3 (anim set 8 only) and unused kinds 0, 1 and 4
// are not run.
namespace {

namespace act {
constexpr std::uint8_t kNone = 0xFF;
constexpr std::uint8_t kOut = 1, kAct = 2, kBack = 3;
}  // namespace act

int act_row_frames(const MovementSystem& movement, const Entity& e) {
    return movement.anim_frames(e);   // +0x59 row's frame count at the facing (anim +4)
}

void act_anim(const MovementSystem& movement, Entity& e, std::uint8_t action) {
    e.action = action;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, action);
}

int act_facings(const MovementSystem& movement, const Entity& e) {
    const AnimBankShape& sh = movement.anim_shapes();
    return e.anim_id < sh.size() && !sh[e.anim_id].empty() ? static_cast<int>(sh[e.anim_id].size())
                                                          : 8;
}

// 0x5D7110's tail: a facing past the row's facing count halves; the frame wraps.
void act_vt80_tail(const MovementSystem& movement, Entity& e) {
    const int nf = act_facings(movement, e);
    if (nf > 0 && e.facing >= nf) e.facing = static_cast<std::uint8_t>(e.facing >> 1);
    const int n = act_row_frames(movement, e);
    if (n > 0 && e.frame >= n) e.frame = static_cast<std::uint8_t>(e.frame % n);
}

}  // namespace

void CivilianDirector::act_clear(Civ& c, MovementSystem& movement) const {
    if (c.act_kind != act::kNone || c.act_stage != 0) movement.set_act_hold(c.entity_index, false);
    c.act_kind = act::kNone;
    c.act_stage = 0;
    c.act_t9 = c.act_t10 = 0;
    c.act_out.clear();
    c.act_back.clear();
    c.interrupted.clear();
    c.kerb_stop = -1;
    c.act_run = c.detour_gate = false;
}

// 0x5D7110 case 2 on a detour goal: action := the goal's speed (0x565120's a4 = 0,
// Walk), its row, the facing from the goal's sign bytes (0x401938).
void CivilianDirector::act_walk_setup(Civ& c, Entity& e, MovementSystem& movement) const {
    const std::vector<Civ::ActGoal>& l = c.act_stage == act::kBack ? c.act_back : c.act_out;
    // 0x5D7110 also inspects the current zone when resuming
    // or pushing a walk. Goal +16 is the action itself (Run = 1).
    const Cell* cell = grid_ ? grid_->at(e.fine_col, e.fine_row) : nullptr;
    c.act_run = cell && !cell->type &&
                (cell->shape == 54 || cell->shape == 37 || cell->shape == 38);
    act_anim(movement, e, static_cast<std::uint8_t>(
        c.act_run ? data::PersonAction::Run : data::PersonAction::Walk));
    if (!l.empty()) e.facing = MovementSystem::facing_from_delta(l.front().gx, l.front().gy);
    act_vt80_tail(movement, e);
}

// 0x5D7110 case 0xE: the act goal reaches the top. Frame 0, +0x64 bit 7 set, the
// counters re-rolled per sub-kind, the row of the action; sub-kind 7 then reads action 5 over
// the stand row.
void CivilianDirector::act_start_0x5D7110(Civ& c, Entity& e, MovementSystem& movement,
                                          IRng& rng) const {
    e.frame = 0;
    c.act_bit = true;
    c.act_stage = act::kAct;
    std::uint8_t action = e.action;
    switch (c.act_kind) {
    case 2:
        action = 33;
        c.act_t10 = 0;
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x29A)
        break;
    case 5:
        action = 5;
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 7u) + 8);      // rand(0x29E)
        c.act_t10 = static_cast<std::uint8_t>((rng.next_u32() & 3u) + 4);     // rand(0x29F)
        break;
    case 6:
        action = 4;
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x2A0)
        c.act_t10 = static_cast<std::uint8_t>((rng.next_u32() & 7u) + 4);     // rand(0x2A1)
        break;
    case 7:
        action = 2;
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x2A2)
        c.act_t10 = static_cast<std::uint8_t>((rng.next_u32() & 7u) + 4);     // rand(0x2A3)
        break;
    default:
        break;
    }
    act_anim(movement, e, action);   // +0x59 := 0x48A750(+0x58, +0x11)
    if (c.act_kind == 7) e.action = 5;
    act_vt80_tail(movement, e);
}

// vt+0x80 = 0x5D7110 on a civilian with an act in hand: rand(0x296) & 7 == 0 clears +0x64 bit
// 7 (L87), then the top goal's arm: a detour walk goal (case 2), the act goal (case 0xE), or
// the errand walk under them (case 2 on the mover's walk: MovementSystem restores the walk row
// on its next step).
void CivilianDirector::act_vt80(Civ& c, Entity& e, MovementSystem& movement, IRng& rng) const {
    if ((rng.next_u32() & 7u) == 0) c.act_bit = false;   // rand(0x296)
    // Pop back to the suspended case-2 goal before refreshing its row.
    if (c.act_stage == act::kBack && c.act_back.empty() && !c.interrupted.empty()) {
        auto& old = c.interrupted.back();
        c.act_kind = old.kind;
        c.act_stage = old.stage;
        c.act_t9 = old.t9;
        c.act_t10 = old.t10;
        c.act_run = old.run;
        c.act_out = std::move(old.out);
        c.act_back = std::move(old.back);
        c.interrupted.pop_back();
    }
    if (c.act_stage == act::kOut) {
        if (!c.act_out.empty()) act_walk_setup(c, e, movement);
        else act_start_0x5D7110(c, e, movement, rng);
    } else if (c.act_stage == act::kBack && !c.act_back.empty()) {
        act_walk_setup(c, e, movement);
    }
}

bool CivilianDirector::act_roll(std::size_t k, EntityStore& entities, MovementSystem& movement,
                                IRng& rng) {
    if (k >= civs_.size() || !grid_) return false;
    Civ& c = civs_[k];
    auto& all = entities.all_mutable();
    if (c.entity_index >= all.size()) return false;
    Entity& e = all[c.entity_index];
    // L33: every 32nd update of +0x44 (sub_402851's cell lookup is unused): class 16,
    // no +0x64 bit 7, an order record +0x54 (every director civilian walking an errand has one).
    // Tests bit 7, even when a previous act is under this walk.
    if ((e.look_tick & 0x1Fu) != 0 || c.act_bit ||
        (c.act_kind != act::kNone && !c.detour_gate)) return false;
    if ((rng.next_u32() & 7u) != 0) return false;   // rand(0x2AE)
    c.act_bit = true;                               // L46
    std::uint8_t kind = 0;                          // 0x5614D0(14): goal +8 = 0
    for (;;) {
        const std::uint32_t r = rng.next_u32() & 0x1Fu;   // rand(0x2AF)
        if (r <= 3) {
            kind = (e.sprite_row & 3u) != 0 ? 5 : 2;      // +0x60, the pose variant
        } else if (r <= 6 || (r >= 0xE && r <= 0x10) || r >= 0x1B) {
            // the block's +0x64 zone - 15 in {0..3, 34, 40, 53..55} -> 7, else the goal
            // is freed (vt+0 (1)) and the call returns: no act, the bit stays set.
            const std::uint32_t blk = static_cast<std::uint32_t>(e.fine_row / 5) * grid_->width() +
                                      static_cast<std::uint32_t>(e.fine_col / 5);
            const std::uint32_t z = grid_->block_zone(blk) - 15u;
            if (!(z <= 3 || z == 34 || z == 40 || (z >= 53 && z <= 55))) return false;
            kind = 7;
        } else if (r <= 0xD) {
            kind = 3;
        } else if (r <= 0x15) {
            kind = 5;
        } else {
            kind = 6;
        }
        if (e.anim_set == 8 || kind != 3) break;   // L124: while (+0x58 != 8 && +8 == 3)
    }
    if (kind == 3) return false;   // anim set 8 only (no civilian carries it); not run
    if (c.act_stage != 0) {
        c.interrupted.push_back({c.act_kind, c.act_stage, c.act_t9, c.act_t10,
                                 c.act_run, std::move(c.act_out), std::move(c.act_back)});
        c.act_out.clear();
        c.act_back.clear();
    }
    c.act_run = false;
    c.act_kind = kind;
    const int col = e.fine_col, row = e.fine_row;
    switch (kind) {
    case 2:   // the counters (vt+0x80 re-rolls them below)
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x2B2)
        c.act_t10 = 0;
        break;
    case 5:
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 7u) + 8);      // rand(0x2BC)
        c.act_t10 = static_cast<std::uint8_t>((rng.next_u32() & 3u) + 8);     // rand(0x2BD)
        break;
    case 6:
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x2BE)
        c.act_t10 = static_cast<std::uint8_t>((rng.next_u32() & 7u) + 8);     // rand(0x2BF)
        break;
    case 7: {
        // the spot against the building side of his block edge. On a corner cell the
        // row steps one inward; the edge's sub is fixed (72 / 24 across x, 72 / 24 across y) and
        // the other rolled 16..79.
        int sc = col, sr = row, sx = e.sub_x, sy = e.sub_y;
        const int mx = col % 5, my = row % 5;
        if (mx == 0 || mx == 4) {
            if (my == 0) ++sr;
            else if (my == 4) --sr;
            sx = mx == 0 ? 72 : 24;
            sy = static_cast<int>(rng.next_u32() & 0x3Fu) + 16;   // rand(704) / rand(705)
        } else if (my == 0) {
            sy = 72;
            sx = static_cast<int>(rng.next_u32() & 0x3Fu) + 16;   // rand(0x2C2)
        } else if (my == 4) {
            sy = 24;
            sx = static_cast<int>(rng.next_u32() & 0x3Fu) + 16;   // rand(0x2C3)
        } else {
            sx = static_cast<int>(rng.next_u32() & 0x3Fu) + 16;   // rand(0x2C4)
            sy = static_cast<int>(rng.next_u32() & 0x3Fu) + 16;   // rand(709)
        }
        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x2C6)
        c.act_t10 = static_cast<std::uint8_t>((rng.next_u32() & 7u) + 8);     // rand(0x2C7)
        // 0x565120(spot -> him) pushed first (under the act), the act, then
        // 0x565120(him -> spot) on top: he walks out, acts, walks back to where he stood.
        const auto to_goals = [](const std::vector<MovementSystem::WorldGoal>& w) {
            std::vector<Civ::ActGoal> o;
            for (const auto& g : w)
                o.push_back({g.x, g.y, static_cast<std::int8_t>(g.gx), static_cast<std::int8_t>(g.gy)});
            return o;
        };
        c.act_back = to_goals(movement.leg_goals(sc, sr, sx, sy, col, row, e.sub_x, e.sub_y));
        c.act_out = to_goals(movement.leg_goals(col, row, e.sub_x, e.sub_y, sc, sr, sx, sy));
        break;
    }
    default:
        break;
    }
    c.act_stage = act::kOut;   // the top: the detour's first goal, or the act itself
    movement.set_act_hold(c.entity_index, true);
    act_vt80(c, e, movement, rng);   // LABEL_70: vt+0x80
    return true;
}

int CivilianDirector::tail_acts(EntityStore& entities, MovementSystem& movement, IRng& rng) {
    int n = 0;
    // CIVROW1: the mover's vt+0x80s of this update (goal ends, zone-run toggles) ran before the
    // tail in each man's 0x5D2740; their 1-in-8 clears of +0x64 bit 7 land first.
    for (Civ& c : civs_) tail_join_one(c, entities, movement);
    for (std::size_t k = 0; k < civs_.size(); ++k)
        if (tail_act_one(k, entities, movement, rng)) ++n;
    movement.clear_act_gates();
    return n;
}

// The pre-pass of one man's tail: a join 0x5DD910 his walk made, then the vt+0x80 clear.
void CivilianDirector::tail_join_one(Civ& c, EntityStore& entities, MovementSystem& movement,
                                     OrderSystem* orders) {
    const auto& all = entities.all();
    // B: a join 0x5DD910 made in this update's walk (its draws ran there):
    // the goals cleared (0x407FD1, an act's with them), order +0xC &= ~0x7C00 (code 0), the
    // Stop under the route to the spot (0x402DB0 then 0x407068).
    MovementSystem::BodyJoin j;
    if (movement.take_body_join(c.entity_index, j) && c.entity_index < all.size()) {
        if (c.yielded) {
            // 0x5DD910 replaces the current goals even if they
            // came from an explicit order. Code zero lives in the director.
            // Only the current override goes, never the pending orders or
            // a non-body join (0x5DD870).
            const auto& walker = all[c.entity_index];
            const auto marker = walker.marker1;
            if (!orders || walker.raw_tag != 16 || !marker || marker > movement.records().size() ||
                movement.records()[marker - 1].mode != MovementSystem::kRecordBody) return;
            orders->delete_current(c.entity_index);
            c.yielded = false;
        }
        act_clear(c, movement);
        movement.cancel_goto(c.entity_index);
        c.code = 0;
        c.stop12 = false;
        c.rest_ticks = -1;
        c.onlook_rest = j.count;
        c.onlook_target1 = j.target1;   // Round 10: the Stop's +12
        movement.order_goto(c.entity_index, j.col, j.row);
        movement.set_dest_sub(c.entity_index, j.sub_x, j.sub_y);
        movement.set_run(c.entity_index, j.run);
        c.mode = Mode::Walking;
    }
    if (movement.take_vt80_clear(c.entity_index)) c.act_bit = false;
}

// S2: the heavy tick's person loop. person_pass_begin indexes the walkers by entity;
// update_person / tail_person are one man's brain step and tail act inside his own update.
bool CivilianDirector::person_pass_begin(std::size_t n_entities) {
    if (!grid_ || buildings_.empty()) return false;
    civ_of_.assign(n_entities, -1);
    for (std::size_t k = 0; k < civs_.size(); ++k)
        if (civs_[k].entity_index < n_entities) civ_of_[civs_[k].entity_index] = static_cast<std::int32_t>(k);
    return true;
}

void CivilianDirector::update_person(std::size_t entity_index, EntityStore& entities, MovementSystem& movement,
                                     const OrderSystem* orders, IRng& rng, int tick_scale) {
    if (entity_index >= civ_of_.size() || civ_of_[entity_index] < 0) return;
    update_one(civs_[static_cast<std::size_t>(civ_of_[entity_index])], entities, movement, orders, rng,
               tick_scale);
}

void CivilianDirector::tail_person(std::size_t entity_index, EntityStore& entities, MovementSystem& movement,
                                   IRng& rng, OrderSystem* orders) {
    if (entity_index >= civ_of_.size() || civ_of_[entity_index] < 0) return;
    const auto k = static_cast<std::size_t>(civ_of_[entity_index]);
    tail_join_one(civs_[k], entities, movement, orders);
    (void)tail_act_one(k, entities, movement, rng);
}

// One man's 0x5DDDC0 (the tail of his 0x5D2740): the act roll when he walks and his gate is up.
bool CivilianDirector::tail_act_one(std::size_t k, EntityStore& entities, MovementSystem& movement,
                                    IRng& rng) {
    const auto& all = entities.all();
    const Civ& c = civs_[k];
    if (c.yielded || c.mode != Mode::Walking || c.entity_index >= all.size()) return false;
    if (!all[c.entity_index].on_map() || (!c.detour_gate && !movement.act_gate(c.entity_index)))
        return false;
    const DrawScope draw_scope(c.entity_index, DrawSys::TailAct);
    return act_roll(k, entities, movement, rng);
}

// 0x5D2740 case 2 on a detour goal: at the goal's Pos (sub_408896 false) the goal pops and vt+0x80
// runs (LABEL_646); otherwise the step: tickSpeed x the stride byte of the frame, the 1-in-32
// jitter (rand(0x287) & 0x1F, then rand(0) % 3 - 1), the per-axis clamp onto the goal when the
// sign to it no longer matches the goal's, then the frame steps and wraps.
//Returns false when the stage's goals are done.
bool CivilianDirector::act_walk_step(Civ& c, Entity& e, MovementSystem& movement, IRng& rng,
                                     int ts) const {
    std::vector<Civ::ActGoal>& l = c.act_stage == act::kBack ? c.act_back : c.act_out;
    if (l.empty()) return false;
    const Civ::ActGoal g = l.front();
    int wx = e.fine_col * 96 + e.sub_x, wy = e.fine_row * 96 + e.sub_y;
    if (wx == g.x && wy == g.y) {
        l.erase(l.begin());
        c.act_run = false;
        act_vt80(c, e, movement, rng);
        return c.act_stage != act::kBack || !c.act_back.empty();
    }
    const AnimFacingShape* sh = movement.anim_shape(e);
    int stride = 2;
    if (sh && e.frame < sh->strides.size()) stride = sh->strides[e.frame];
    int v = ts * stride;
    if ((rng.next_u32() & 0x1Fu) == 0) v += static_cast<int>(rng.next_u32() % 3u) - 1;
    wx += v * g.gx;
    wy += v * g.gy;
    const auto sg = [](int d) { return d > 0 ? 1 : (d < 0 ? -1 : 0); };
    if (sg(g.x - wx) != g.gx) wx = g.x;
    if (sg(g.y - wy) != g.gy) wy = g.y;
    const bool ran = c.act_run;
    if (!movement.civilian_detour_step(c.entity_index, e, wx, wy, g.gx, g.gy,
                                       c.detour_gate, c.act_run, rng, g.x / 96, g.y / 96)) {
        // 0x5D2740: a Stop(0,16) over this walk, then vt+0x80.
        c.kerb_stop = 16;
        if ((rng.next_u32() & 7u) == 0) c.act_bit = false;
        // 0x5D7110: clamp the old frame into the stand row.
        movement.stand_block(e, false, false);
        act_vt80_tail(movement, e);
        return true;
    }
    if (movement.take_vt80_clear(c.entity_index)) c.act_bit = false;
    if (ran != c.act_run) act_walk_setup(c, e, movement);
    const int n = act_row_frames(movement, e);
    const int f = static_cast<std::uint8_t>(e.frame + ts);
    e.frame = static_cast<std::uint8_t>(n > 0 && f >= n ? f % n : f);
    return true;
}

// 0x5D2740, 0x565C30. A kerb wait is goal 1,
// mode 0, with +0x64 bit 0 set. Class 16 uses the ordinary set.
bool CivilianDirector::detour_stop_step(Entity& e, const MovementSystem& movement,
                                        int& count, IRng& rng, int ts) {
    if (!e.frame) {
        if (count <= 0) return true;
        // 0x5E0560. Variant 3 stands without a draw while
        // bit 0 is set. The other variants roll once at frame zero.
        const unsigned variant = e.sprite_row & 3u;
        std::uint8_t action = 2;
        if (!variant) {
            const auto r = rng.next_u32() & 63u;   // 0x2CB
            if (r < 10) action = static_cast<std::uint8_t>(!r && !(e.id & 3u) ? 4 : 5);
        } else if (variant != 3 && !(rng.next_u32() & 63u)) {
            action = 5;   // 0x2CC
        }
        act_anim(movement, e, action);
    }
    count = std::max(0, count - ts);
    e.frame = static_cast<std::uint8_t>(e.frame + ts);
    if (e.frame >= act_row_frames(movement, e)) e.frame = 0;
    return false;
}

void CivilianDirector::act_update(Civ& c, Entity& e, MovementSystem& movement, IRng& rng,
                                  int ts) const {
    c.detour_gate = false;
    if (c.kerb_stop >= 0) {
        if (detour_stop_step(e, movement, c.kerb_stop, rng, ts)) {
            // 0x5E0670,65-70 -> 0x5D7110 L86,127-135.
            // Bit 0 defers the walk row until case 2 next runs.
            c.kerb_stop = Civ::kResumeKerb;
            e.anim_set = 0;   // class 16, +0x64 bit 18 clear
            if ((rng.next_u32() & 7u) == 0) c.act_bit = false;
            act_anim(movement, e, e.action);
        }
        return;
    }
    if (c.kerb_stop == Civ::kResumeKerb) {
        c.kerb_stop = -1;
        act_walk_setup(c, e, movement);
    }
    if (c.act_stage == act::kOut || c.act_stage == act::kBack) {
        const bool back = c.act_stage == act::kBack;
        if (!act_walk_step(c, e, movement, rng, ts) && back) act_clear(c, movement);
        return;
    }
    if (c.act_stage != act::kAct) return;
    // 0x5D2740 case 0xE: frame += tickSpeed against the row's frame count; the end pops the act
    // goal, runs vt+0x80 and sets +0x64 bit 7 (LABEL_895).
    const int n = std::max(1, act_row_frames(movement, e));
    const auto f_step = [&]() {
        const int f = static_cast<std::uint8_t>(e.frame + ts);
        e.frame = static_cast<std::uint8_t>(f);
        return f;
    };
    const std::uint8_t t9 = c.act_t9;
    bool end = false;
    switch (c.act_kind) {
    case 2:   // 33 plays, 34 holds +9, 35 plays and ends
        if (e.action == 33) {
            if (f_step() >= n) { act_anim(movement, e, 34); e.frame = 0; }
        } else if (e.action == 34) {
            if (t9 <= ts) { c.act_t9 = 0; act_anim(movement, e, 35); e.frame = 0; }
            else c.act_t9 = static_cast<std::uint8_t>(t9 - ts);
        } else if (f_step() >= n) {
            e.frame = 0;
            end = true;
        }
        break;
    case 5:   // action 5 loops until +9 runs out
        if (e.action == 5) {
            const int f = f_step();
            if (f >= n) {
                e.frame = static_cast<std::uint8_t>(f % n);
                if (t9 <= ts) { e.frame = 0; end = true; }
                else c.act_t9 = static_cast<std::uint8_t>(t9 - ts);
            }
        }
        break;
    case 6:   // +9 waits, then a play; +10 more rounds
        if (e.action == 4) {
            if (t9 <= ts) {
                c.act_t9 = 0;
                if (f_step() >= n) {
                    e.frame = 0;
                    if (c.act_t10) {
                        --c.act_t10;
                        c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x28D)
                    } else {
                        end = true;
                    }
                }
            } else {
                c.act_t9 = static_cast<std::uint8_t>(t9 - ts);
            }
        }
        break;
    case 7:
        switch (e.action) {
        case 5: {
            // face the building side (0x5D7FA0 on a Pos one cell in), action 2.
            int tc = e.fine_col, tr = e.fine_row;
            const int mx = tc % 5, my = tr % 5;
            if (mx != 0) {
                if (mx == 4) {
                    --tc;
                    if (my == 0) ++tr;
                    else if (my == 4) --tr;
                } else if (my == 4) {
                    --tr;
                } else if (my == 0) {
                    ++tr;
                } else {
                    if (rng.next_u32() & 1u) tc += static_cast<int>(rng.next_u32() & 2u) - 1;   // 0x28E / 0x28F
                    if (rng.next_u32() & 1u) tr += static_cast<int>(rng.next_u32() & 2u) - 1;   // 0x290 / 0x291
                }
            } else {
                ++tc;
                if (my == 0) ++tr;
                else if (my == 4) --tr;
            }
            std::uint8_t flip = 0;
            MovementSystem::face_toward(96 * (tc - e.fine_col), 96 * (tr - e.fine_row),
                                        act_facings(movement, e), e.facing, flip);
            act_anim(movement, e, 2);
            e.frame = 0;
            break;
        }
        case 2: {
            if (f_step() >= n) {
                e.frame = static_cast<std::uint8_t>(n - 1);
                if (t9 <= ts) {
                    if (c.act_t10 == 0) {
                        e.frame = 0;
                        end = true;
                        break;
                    }
                    --c.act_t10;
                    c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x292)
                    const std::uint32_t r = rng.next_u32() % 3u;                           // rand(0x293)
                    if (r == 1 || r == 2) {
                        act_anim(movement, e, static_cast<std::uint8_t>(r == 1 ? 39 : 40));
                        e.frame = 0;
                    }
                } else {
                    c.act_t9 = static_cast<std::uint8_t>(t9 - ts);
                }
            }
            break;
        }
        case 39:
        case 40:   // the gesture plays into its hold row
            if (f_step() >= n) {
                act_anim(movement, e, static_cast<std::uint8_t>(e.action == 39 ? 43 : 44));
                e.frame = 0;
            }
            break;
        case 41:
        case 42: {
            const int f = f_step();
            if (f >= n) {
                if (c.act_t10 == 0) {
                    e.frame = 0;
                    end = true;
                    break;
                }
                --c.act_t10;
                c.act_t9 = static_cast<std::uint8_t>((rng.next_u32() & 0xFu) + 16);   // rand(0x294)
                const std::uint32_t r = rng.next_u32() % 3u;                           // rand(0x295)
                if (r == 0) {
                    e.frame = static_cast<std::uint8_t>(f % n);
                } else {
                    act_anim(movement, e, static_cast<std::uint8_t>(r == 1 ? 39 : 40));
                    e.frame = 0;
                }
            }
            break;
        }
        case 43:
        case 44:   // the hold row waits +9, then the release row
            if (f_step() >= n) {
                e.frame = static_cast<std::uint8_t>(n - 1);
                if (t9 <= ts) {
                    c.act_t9 = 0;
                    act_anim(movement, e, static_cast<std::uint8_t>(e.action == 43 ? 41 : 42));
                    e.frame = 0;
                } else {
                    c.act_t9 = static_cast<std::uint8_t>(t9 - ts);
                }
            }
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    if (!end) return;
    // LABEL_895: the act goal pops, vt+0x80 on the new top (the first goal back, or his errand
    // walk), then +0x64 |= 0x80.
    c.act_stage = act::kBack;
    act_vt80(c, e, movement, rng);
    c.act_bit = true;
    if (c.act_stage == act::kBack && c.act_back.empty()) act_clear(c, movement);
}

}  // namespace goc::core
