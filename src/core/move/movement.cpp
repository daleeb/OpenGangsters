#include <cstdio>
#include "core/move/movement.h"
#include "core/rng/draw_trace.h"

#include <algorithm>
#include <limits>

#include "core/move/civilian_director.h"
#include "core/move/ped_router.h"
#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/move/walk_quads.h"

namespace goc::core {
namespace {

// Spec §5.4 ctor tables (city+0x94C / city+0x955), indexed (sx+1)*3 + (sy+1):
//   t8 : (-1,-1)->2 (-1,0)->1 (-1,+1)->0 (0,-1)->3 (0,0)->0 (0,+1)->7
//        (+1,-1)->4 (+1,0)->5 (+1,+1)->6
constexpr std::uint8_t kT8[9] = {2, 1, 0, 3, 0, 7, 4, 5, 6};
constexpr std::uint8_t kT8F[9] = {6, 5, 4, 7, 4, 3, 0, 1, 2};

inline int sign(int v) { return v < 0 ? -1 : (v > 0 ? 1 : 0); }

// The STOCK section-11 walk-quadrant plane: core/move/walk_quads.h
// (kStockQuadRows, shared with the generator's 0x609CF0 door test).

// Fence/wall street-furniture bank types:
// 5 = wall/railing sections, 28 = fence, 37 = wall variant of 5. These are
// the authored yard/park/compound fence lines (Scene1: 411 props; the yard
// probes show them hugging cell edges at sub 0/3 and 92 with gate gaps).
inline bool fence_prop(const CellProp& p) {
    return p.type_idx == 5 || p.type_idx == 28 || p.type_idx == 37;
}

// Which half of an edge a fence panel covers: nearest half by the panel's
// sub position along the edge (panel art spans ~48 px around its anchor);
// an anchor dead on 48 straddles both halves.
inline std::uint8_t half_bits(int s) {
    if (s == 48) return 0x3;
    return s < 48 ? 0x1 : 0x2;
}

}  // namespace

MovementSystem::MovementSystem() : quad_rows_{} {
    std::copy(std::begin(kStockQuadRows), std::end(kStockQuadRows),
              quad_rows_.begin());
}

void MovementSystem::set_walk_quadrants(const std::uint8_t* table,
                                        std::size_t n) {
    if (table == nullptr || n != 376) return;   // u8[94][2][2] only
    for (std::size_t s = 0; s < quad_rows_.size(); ++s) {
        std::uint8_t m = 0;
        for (int q = 0; q < 4; ++q)
            if (table[4 * s + static_cast<std::size_t>(q)] != 0)
                m |= static_cast<std::uint8_t>(1u << q);
        quad_rows_[s] = m;
    }
    cache_valid_ = false;
}

// Pedestrian walkability — "Pedestrian walkability"
// (walk_IsQuadrantWalkable 0x606450): `GetType()==0 &&
// game[0x1220 + 4*shape + quadrant] != 0`. Type gate first: EVERY built cell
// (section-2 types 1..13 — Lot/Building/Business/Variant*/Base) blocks all
// routers (spec §1.1), including single-level shells; the old
// `levels.size() <= 1` proxy admitted those and pedestrians strolled through
// them. Within type 0 the cell-level reduction is:
//   attr bit0 (pavement — lanes, kerb bulbs, alleys, median refuges 0x0b) or
//   attr bit1 (road net — asphalt lanes, boulevard 54s: persons CROSS roads,
//   / the path_BuildCrossingLeg legs walk the roadway) or
//   a nonzero section-11 quadrant row (kerb art on attr-0 cells; also keeps
//   the church-seam alleys with the attr byte zeroed — 16_city_generation
//   §3.8 "fence suppression" — passable).
// This blocks exactly the ground/park family (shapes 56..63: park greens,
// FENCED YARDS, forecourts — attr 0, quadrant row zero; the original's
// wander/endpoint code never admits them) and the river family 68+ (attr 0
// or 0x10 water, row zero) — the old `shape < 68` rule admitted the ground
// family and pedestrians cut straight through park/yard fence lines.
// Validated across all 30 installed .dats (probe_quad_model.py): no type-0
// cell has a PARTIAL quadrant row without attr bits 0/1, so this cell-level
// reduction loses nothing vs quadrant granularity; Scene1: 2,506 cells
// blocked vs the old rule, 0 newly walkable. Bridges stay walkable (lane
// shapes with attr 3 inside the river band).
bool MovementSystem::cell_walkable(const Cell& c) const {
    if (c.type != 0) return false;
    if (legacy_walk_) return c.shape < 68;   // pre-v0.13.24 rule (tests)
    if ((c.attr & 0x03) != 0) return true;
    return c.shape < quad_rows_.size() && quad_rows_[c.shape] != 0;
}

std::uint8_t MovementSystem::facing_from_delta(int dx, int dy) {
    return kT8[(sign(dx) + 1) * 3 + (sign(dy) + 1)];
}
std::uint8_t MovementSystem::flip_from_delta(int dx, int dy) {
    return kT8F[(sign(dx) + 1) * 3 + (sign(dy) + 1)];
}

// t16[-16..+16] (the ctor @0x651E22..0x651F05, centred at city+0x969;
// Re-extracted from the instruction stream).
constexpr std::uint8_t kT16[33] = {2,  10, 9,  9,  8,  7,  7,  6,  6,  6,  5,
                                   5,  4,  3,  3,  2,  2,  2,  1,  1,  0,  15,
                                   15, 14, 14, 14, 13, 13, 12, 11, 11, 10, 10};

void MovementSystem::stand_block(Entity& e, bool zero_facing, bool zero_frame) const {
    e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
    if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
    if (zero_facing) e.facing = 0;
    if (zero_frame) e.frame = 0;
}

void MovementSystem::face_toward(int dx, int dy, int facings, std::uint8_t& facing,
                                 std::uint8_t& flip) {
    const auto iabs = [](int v) { return v < 0 ? -v : v; };
    if (facings == 8) {   // 0x5D7FA0
        const int ay = iabs(dy);
        if (ay / 2 > iabs(dx)) dx = 0;
        const int ax = iabs(dx);
        if (ax / 2 > ay) dy = 0;
        facing = facing_from_delta(dx, dy);
        flip = flip_from_delta(dx, dy);
        return;
    }
    // 0x5D7FA0: v9 = sign(dx) (0 at 0), v19 = dy >= 0 ? 1 : -1.
    const int v9 = dx > 0 ? 1 : (dx < 0 ? -1 : 0);
    const int v19 = dy >= 0 ? 1 : -1;
    const int ay = iabs(dy), ax = iabs(dx);
    int v13 = 0, v15 = 0;
    if (ay <= ax) {
        int v17;
        if (dy) {
            const int q = ax >> 2;
            if (3 * q <= ay) v17 = 0;
            else if (2 * q <= ay) v17 = v9;
            else if (q <= ay) v17 = 2 * v9;
            else v17 = 3 * v9;
        } else {
            v17 = 4 * v9;
        }
        v13 = v17 + 4 * v9;
    } else if (dx) {
        const int q = ay >> 2;
        if (3 * q <= ax) v15 = 4 * v9;
        else if (2 * q <= ax) v15 = 3 * v9;
        else if (q <= ax) v15 = 2 * v9;
        else v15 = v9;
    }
    const int idx = v19 * (v15 + v13 + 8);   // -16..+16
    facing = kT16[idx + 16];
    flip = static_cast<std::uint8_t>((facing + 8) & 0xF);
}

bool MovementSystem::walkable(int fine_col, int fine_row) const {
    if (cache_valid_) return walk_fast(fine_col, fine_row);
    if (!grid_) return false;
    if (fine_col < 0 || fine_row < 0 ||
        fine_col >= static_cast<int>(grid_->fine_width()) ||
        fine_row >= static_cast<int>(grid_->fine_height()))
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    return c != nullptr && cell_walkable(*c);
}

bool MovementSystem::reachable(int from_col, int from_row, int to_col,
                               int to_row) const {
    if (!cache_valid_) rebuild_walk_cache();
    if (!cache_valid_) return false;
    if (!walk_fast(from_col, from_row) || !walk_fast(to_col, to_row))
        return false;
    const std::size_t fi =
        static_cast<std::size_t>(from_row) * walk_w_ + from_col;
    const std::size_t ti = static_cast<std::size_t>(to_row) * walk_w_ + to_col;
    return comp_[fi] == comp_[ti];
}

// One pass per layout: flat walk bitmap + fence-edge bits + connected
// components under the SAME adjacency rule as find_path (4-connected, fenced
// edges pruned), so component equality is EXACT reachability and doomed
// searches never flood.
void MovementSystem::rebuild_walk_cache() const {
    if (!grid_) { cache_valid_ = false; return; }
    const int fw = static_cast<int>(grid_->fine_width());
    const int fh = static_cast<int>(grid_->fine_height());
    const std::size_t n = static_cast<std::size_t>(fw) * fh;
    walk_w_ = fw;
    walk_h_ = fh;
    river_ = RiverCourse::from_grid(*grid_);   // (block zones)
    walk_.assign(n, 0);
    fence_.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const Cell& c = grid_->cells()[i];
        // cells() is row-major fine grid (index = row * fw + col).
        const std::size_t idx =
            static_cast<std::size_t>(c.fine_row) * fw + c.fine_col;
        walk_[idx] = cell_walkable(c) ? 1 : 0;
        // Fence half-edge bits from the cell's wall/fence props. Panels hug
        // edges in the <=12 / >=84 sub bands (probe_fence_yards.py: yard and
        // compound lines anchor at 0/3/92); panels deeper inside the cell are
        // parapets/median railings on cells whose far side is blocked anyway.
        std::uint8_t fb = 0;
        for (const CellProp& p : c.props) {
            if (!fence_prop(p)) continue;
            const int sx = p.sub_x, sy = p.sub_y;
            if (sx <= 12) fb |= static_cast<std::uint8_t>(half_bits(sy) << 0);
            if (sx >= 84) fb |= static_cast<std::uint8_t>(half_bits(sy) << 4);
            if (sy <= 12) fb |= static_cast<std::uint8_t>(half_bits(sx) << 2);
            if (sy >= 84) fb |= static_cast<std::uint8_t>(half_bits(sx) << 6);
        }
        fence_[idx] = fb;
    }
    comp_.assign(n, 0);
    bfs_queue_.clear();
    std::uint16_t next_comp = 0;
    static const int kDx[4] = {-1, 0, 0, 1};
    static const int kDy[4] = {0, -1, 1, 0};
    for (std::size_t seed = 0; seed < n; ++seed) {
        if (!walk_[seed] || comp_[seed] != 0) continue;
        ++next_comp;
        comp_[seed] = next_comp;
        bfs_queue_.clear();
        bfs_queue_.push_back(static_cast<std::uint32_t>(seed));
        for (std::size_t head = 0; head < bfs_queue_.size(); ++head) {
            const std::uint32_t cur = bfs_queue_[head];
            const int cc = static_cast<int>(cur % static_cast<std::uint32_t>(fw));
            const int cr = static_cast<int>(cur / static_cast<std::uint32_t>(fw));
            for (int i = 0; i < 4; ++i) {
                const int nc = cc + kDx[i], nr = cr + kDy[i];
                if (nc < 0 || nr < 0 || nc >= fw || nr >= fh) continue;
                const std::size_t ni = static_cast<std::size_t>(nr) * fw + nc;
                if (!walk_[ni] || comp_[ni] != 0) continue;
                if (edge_bits_raw(cc, cr, kDx[i], kDy[i]) == 3) continue;
                comp_[ni] = next_comp;
                bfs_queue_.push_back(static_cast<std::uint32_t>(ni));
            }
        }
    }
    cache_valid_ = true;
}

// Blocked-half bits for one axis crossing: this cell's near-edge nibble OR'd
// with the neighbor's opposing nibble (a fence line between two cells is
// authored on either side's prop list). bit0 = cross-sub < 48 half.
// Raw variant: fence_/walk_w_ must already be populated (rebuild internals).
std::uint8_t MovementSystem::edge_bits_raw(int col, int row, int dx,
                                           int dy) const {
    if (legacy_walk_) return 0;
    const std::uint8_t a = fence_at(col, row);
    const std::uint8_t b = fence_at(col + dx, row + dy);
    if (dx > 0) return static_cast<std::uint8_t>(((a >> 4) & 3) | (b & 3));
    if (dx < 0) return static_cast<std::uint8_t>((a & 3) | ((b >> 4) & 3));
    if (dy > 0) return static_cast<std::uint8_t>(((a >> 6) & 3) | ((b >> 2) & 3));
    if (dy < 0) return static_cast<std::uint8_t>(((a >> 2) & 3) | ((b >> 6) & 3));
    return 0;
}

std::uint8_t MovementSystem::edge_blocked_bits(int col, int row, int dx,
                                               int dy) const {
    if (legacy_walk_) return 0;
    if (!cache_valid_) {
        if (!grid_) return 0;
        rebuild_walk_cache();
        if (!cache_valid_) return 0;
    }
    return edge_bits_raw(col, row, dx, dy);
}

// ---- road-crossing interaction ---------------------------------
// Retail adjudication (gangsters.exe, IDA): PEDESTRIANS STOP FOR CARS — the
// big-family Walk goal (ai_Person_GoalExecutor 0x5D2740 case 2) checks every
// 48-px quadrant-boundary crossing on road cells: stepping off the pavement
// half of a lane cell (shapes 0..3/8..0xB, cases @0x5D2D0E/@0x5D2DB5/
// @0x5D2E5D/@0x5D2EFF) or off a corner cell's walkable quadrant (shapes
// 4..7/0xC..0xF, @0x5D303F) runs the approach scan sub_5DC8C0 along the
// crossing axis; a hit pushes a 16-tick Stop goal (sub_565C30(0,16), person
// +100 bit0, stand anim @LABEL_121) and the step is NOT applied — the person
// holds at the kerb, then re-checks. The scan tests the per-direction
// vehicle-approach counters (cell+44 bits 8..23) that every driving
// small-family vehicle maintains over the next 5 cells of its waypoint path
// (9 near junction-gated cells): masks 0xF0F000/0x0F0F00 (vertical scans,
// keyed on the sub_x half) and 0x00FF00/0xFF0000 (horizontal, sub_y half) =
// "a vehicle will sweep my half of this cell soon". CARS NEVER BRAKE for
// big-family persons — the vehicle mover's braking (0x611300 lookahead claim
// tests + 0x617540 follow + 0x616F50 edge brake) keys exclusively on
// small-family claim nibbles, and the leader search (0x6145C0) accepts kinds
// 8/12/13 only. The recode port keeps the ped-side geometry exact but
// re-checks every heavy tick instead of per 16-tick stop (equivalent holds,
// releases sooner, and — carrying zero persistent state — replays exactly
// across save/load).

bool MovementSystem::ped_safe_at(int col, int row, int sub_x,
                                 int sub_y) const {
    if (!grid_) return true;
    if (col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()))
        return true;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col),
                              static_cast<std::uint32_t>(row));
    if (!TrafficSystem::drivable(c)) return true;   // vehicles cannot be here
    const std::uint8_t row_mask =
        c->shape < quad_rows_.size() ? quad_rows_[c->shape] : 0;
    const int q = 2 * (sub_x >= 48 ? 1 : 0) + (sub_y >= 48 ? 1 : 0);
    return (row_mask & (1u << q)) != 0;   // pavement quadrant of a road cell
}

bool MovementSystem::crossing_blocked(int col, int row, int sub_x, int sub_y,
                                      int ddx, int ddy, const State& s) const {
    if (!traffic_ || !grid_) return false;
    // The pedestrian's row/column half, constant along the scan (0x5DC8C0
    // keys the counter masks on the CROSS-axis sub): vertical scans check
    // the sub_x half's quadrant pair, horizontal scans the sub_y half's.
    const bool vertical = ddy != 0;
    const std::uint8_t half_mask =
        vertical ? (sub_x >= 48 ? 0xC : 0x3) : (sub_y >= 48 ? 0xA : 0x5);
    // (lane gaptraffic r11): the scan reads
    // the cell's +0x2C claim counters the vehicle mover keeps (0x6144D0 /
    // 0x614400 over each car's lookahead), as 0x5DC8C0 does (05D/005DC8C0.txt):
    // a north / south scan (cases 0 / 2) tests 0xF0F000 for sx <= 47, else
    // 0xF0F00; an east / west scan (cases 1 / 3) byte 1 (0xFF00) for sy <= 47,
    // else 0xFF0000.
    // Round 19: every car is on the mover (the journeys' cars too), so the
    // counters are the whole test.
    const TrafficMoverWorld* rw = traffic_->retail_mover_world();
    const std::uint32_t claim_mask =
        vertical ? (sub_x <= 47 ? 0xF0F000u : 0xF0F00u) : (sub_y <= 47 ? 0xFF00u : 0xFF0000u);
    const auto approached = [&](int c, int r) {
        return rw && (rw->claims_at_cell(c, r) & claim_mask) != 0;
    };
    const auto road = [&](int c, int r) -> const Cell* {
        if (c < 0 || r < 0 || c >= static_cast<int>(grid_->fine_width()) ||
            r >= static_cast<int>(grid_->fine_height()))
            return nullptr;
        const Cell* cell = grid_->at(static_cast<std::uint32_t>(c),
                                     static_cast<std::uint32_t>(r));
        return cell && cell->type == 0 ? cell : nullptr;   // vt+0x20: 0 = road
    };
    int c = col, r = row;
    if (rw) {
        // 0x5DC8C0: the own cell's counters first (a non-road own cell skips
        // the test, not the scan), then up to 7 cells ahead.
        if (road(c, r) && approached(c, r)) return true;
    }
    for (int i = 0; i <= 7; ++i) {   // own cell + up to 7 ahead (v4 < 7 loop)
        if (i > 0) {
            c += ddx;
            r += ddy;
        } else if (rw) {
            continue;   // the own cell was tested above
        }
        // Scan ends at the walk destination (retail stops at the goal
        // target cell — a person may approach a car door / roadside dest).
        if (s.directed && c == s.dest_col && r == s.dest_row) return false;
        const Cell* cell = road(c, r);
        if (!cell) return false;   // left the road grid
        if (approached(c, r)) return true;   // a vehicle sweeps this half soon: wait
        // Far kerb reached: the quadrant row marks our half walkable
        // (retail: the game+0x1220 row bytes end the scan).
        const std::uint8_t row_mask =
            cell->shape < quad_rows_.size() ? quad_rows_[cell->shape] : 0;
        if (i > 0 && (row_mask & half_mask) != 0) return false;
    }
    return false;
}

bool MovementSystem::debug_crossing_scan(int col, int row, int sub_x, int sub_y, int ddx,
                                         int ddy) const {
    const State s{};
    return crossing_blocked(col, row, sub_x, sub_y, ddx, ddy, s);
}

int MovementSystem::zone_at(int col, int row) const {
    if (!grid_ || col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()))
        return 41;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    return c && c->type == 0 ? c->shape : 41;
}

bool MovementSystem::kerb_scan_5dc8c0(int dir, int col, int row, int sub_x, int sub_y, int dest_col,
                                      int dest_row) const {
    State s{};
    s.directed = true;
    s.dest_col = static_cast<std::uint16_t>(dest_col);
    s.dest_row = static_cast<std::uint16_t>(dest_row);
    static constexpr int kDx[4] = {0, 1, 0, -1};
    static constexpr int kDy[4] = {-1, 0, 1, 0};
    return crossing_blocked(col, row, sub_x, sub_y, kDx[dir & 3], kDy[dir & 3], s);
}

// 0x5D2740, common to case-2 walks. Straight lanes use
// the goal's +8/+9 direction, corners use the quadrant crossed
// (x first). 0x5DC8C0 starts on the old half, ends at the goal.
bool MovementSystem::goal_kerb_blocked(const Entity& e, int wx, int wy, int gx, int gy,
                                       int dest_col, int dest_row) const {
    if (!crossing_checks_ || !traffic_ || wx / 96 != e.fine_col || wy / 96 != e.fine_row)
        return false;
    const int ox = e.sub_x > 47, oy = e.sub_y > 47;
    const int nx = wx % 96 > 47, ny = wy % 96 > 47;
    if (ox == nx && oy == ny) return false;
    const int zone = zone_at(e.fine_col, e.fine_row);
    if (zone < 0 || zone > 15) return false;
    int dir = -1;
    switch (zone & 7) {
        case 0: if (gx == 1) dir = 1; break;
        case 1: if (gx == -1) dir = 3; break;
        case 2: if (gy == 1) dir = 2; break;
        case 3: if (gy == -1) dir = 0; break;
        default: {
            const auto mask = quad_rows_[static_cast<std::size_t>(zone)];
            if ((mask & (1u << (2 * ox + oy))) && !(mask & (1u << (2 * nx + ny))))
                dir = nx != ox ? (nx ? 1 : 3) : (ny ? 2 : 0);
            break;
        }
    }
    return dir >= 0 && kerb_scan_5dc8c0(dir, e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                        dest_col, dest_row);
}

bool MovementSystem::stand_clear_of_traffic(int fine_col, int fine_row) const {
    if (!walkable(fine_col, fine_row)) return false;
    if (!grid_) return true;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    return !TrafficSystem::drivable(c);
}

MovementSystem::StepGate MovementSystem::substep_gate(
    int from_col, int from_row, int from_sx, int from_sy, int to_col,
    int to_row, int to_sx, int to_sy, int ddx, int ddy, const State& s) const {
    if (!crossing_checks_ || !traffic_) return StepGate::Clear;
    // Retail scans only for a step
    // inside one cell that crosses a quadrant line (0x5D2740 case 2,
    // 005D2740.txt:627-635), through the switch on the cell's shape byte
    // +0x6C whose scan arms are shapes 0..15 (:652-768). A step into another
    // cell (:769-795) re-reads +0x6C and runs no scan, so a man leaving a
    // median refuge (37 / 38) or crossing 54 never waits at the kerb.
    if (from_col != to_col || from_row != to_row || !grid_ || from_col < 0 || from_row < 0 ||
        from_col >= static_cast<int>(grid_->fine_width()) ||
        from_row >= static_cast<int>(grid_->fine_height()))
        return StepGate::Clear;
    if (const Cell* fc = grid_->at(static_cast<std::uint32_t>(from_col),
                                   static_cast<std::uint32_t>(from_row));
        !fc || fc->type != 0 || fc->shape > 15)
        return StepGate::Clear;
    // Kerb-wait: only on pavement -> roadway-half transitions (the retail
    // trigger is the walkable->non-walkable quadrant boundary; mid-road
    // halves re-gate only when the person is on a safe refuge — median,
    // kerb — so a committed crossing always finishes).
    if (!ped_safe_at(from_col, from_row, from_sx, from_sy))
        return StepGate::Clear;
    if (ped_safe_at(to_col, to_row, to_sx, to_sy)) return StepGate::Clear;
    return crossing_blocked(to_col, to_row, to_sx, to_sy, ddx, ddy, s)
               ? StepGate::Hold
               : StepGate::Clear;
}

const AnimFacingShape* MovementSystem::shape(const Entity& e) const {
    if (e.anim_id >= shapes_.size()) return nullptr;
    const auto& row = shapes_[e.anim_id];
    if (row.empty()) return nullptr;
    const std::size_t f = e.facing < row.size() ? e.facing : 0;
    return &row[f];
}

void MovementSystem::start_stand(Entity& e, State& s, IRng& rng) const {
    s.mode = Mode::Stand;
    s.idle_ticks = 60 + static_cast<int>(rng.next_u32() % 240u);
    // Never LOITER on the carriageway: retail civilians wander
    // building-to-building and only ever CROSS roads;
    // idling minutes mid-asphalt walled off junctions against the car-side
    // hold. A walker whose leg ends on a driving half moves straight on.
    if (crossing_checks_ && traffic_ &&
        !ped_safe_at(e.fine_col, e.fine_row, e.sub_x, e.sub_y))
        s.idle_ticks = 1;
    e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
    if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
    e.frame = 0;
    s.frame_accum = 0;
}

void MovementSystem::start_walk(Entity& e, State& s, int dx, int dy) const {
    s.mode = Mode::Walk;
    s.dx = dx;
    s.dy = dy;
    s.target_col = static_cast<std::uint16_t>(e.fine_col + dx);
    s.target_row = static_cast<std::uint16_t>(e.fine_row + dy);
    // (I7): the Walk goal's speed byte +0x10 — 0 Walk / 1 Run
    // (0x5D7110 goal 2: action := goal.speed) — from the order's run bit.
    const std::uint8_t walk = walk_action(e, s);
    const std::uint8_t new_facing = facing_from_delta(dx, dy);
    // Frame resets on action/animId/facing change (spec §5.3); a continuing
    // straight leg keeps the cycle running.
    const bool continuing = (e.action == walk && e.facing == new_facing);
    e.action = walk;
    if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
    e.facing = new_facing;
    if (!continuing) {
        e.frame = 0;
        s.frame_accum = 0;
    }
}

std::uint8_t MovementSystem::walk_action(const Entity& e, const State& s) {
    if (fleeing(e, s)) return static_cast<std::uint8_t>(data::PersonAction::Flee);
    return static_cast<std::uint8_t>((s.directed && s.run) || s.zone_run
                                         ? data::PersonAction::Run
                                         : data::PersonAction::Walk);
}

MovementSystem::State* MovementSystem::state_for(std::size_t entity_index) {
    if (entity_index >= agent_of_.size()) return nullptr;
    const std::int32_t i = agent_of_[entity_index];
    return i < 0 ? nullptr : &states_[static_cast<std::size_t>(i)];
}
const MovementSystem::State* MovementSystem::state_for(std::size_t entity_index) const {
    if (entity_index >= agent_of_.size()) return nullptr;
    const std::int32_t i = agent_of_[entity_index];
    return i < 0 ? nullptr : &states_[static_cast<std::size_t>(i)];
}

void MovementSystem::ensure_agent(std::size_t entity_index) {
    if (entity_index < agent_of_.size() && agent_of_[entity_index] >= 0) return;
    if (entity_index >= agent_of_.size()) agent_of_.resize(entity_index + 1, -1);
    State s;
    s.entity_index = static_cast<std::uint32_t>(entity_index);
    s.mode = Mode::Stand;
    s.idle_ticks = 1 << 30;   // controlled agents wait for their controller
    agent_of_[entity_index] = static_cast<std::int32_t>(states_.size());
    states_.push_back(s);
}

void MovementSystem::reset_agent(std::size_t entity_index) {
    State* s = state_for(entity_index);
    if (!s) return;
    State fresh;
    fresh.entity_index = static_cast<std::uint32_t>(entity_index);
    fresh.mode = Mode::Stand;
    fresh.idle_ticks = 1 << 30;   // as ensure_agent: he waits for a controller
    *s = std::move(fresh);
}

// 0x609170, a position's sub bytes carried into its
// cell when one is outside 0..95 (the byte compared unsigned, added signed).
namespace {
void carry_sub(int& col, int& row, std::int8_t& sx, std::int8_t& sy) {
    if (static_cast<std::uint8_t>(sx) >= 0x60) {
        const int v = 96 * (col + 200) + sx;
        col = v / 96 - 200;
        sx = static_cast<std::int8_t>(v % 96);
    }
    if (static_cast<std::uint8_t>(sy) >= 0x60) {
        const int v = 96 * (row + 200) + sy;
        row = v / 96 - 200;
        sy = static_cast<std::int8_t>(v % 96);
    }
}
inline std::int8_t sub_add(std::int8_t s, int d) {   // a byte add, as retail's
    return static_cast<std::int8_t>(static_cast<std::uint8_t>(static_cast<std::uint8_t>(s) + d));
}
}  // namespace

// 0x60BE90 (060/0060BE90.txt): rand(0x27D) & 1 plus twice the caller's
// argument is the side; rand(0x27C) picks +0x14; rand(0x27E) % (2 * side) is
// where on the square the ring starts, and the sub bytes move 16 per unit there.
void MovementSystem::spot_ring_seed(SpotRing& r, int col, int row, int sub_x, int sub_y, int a3,
                                    IRng& rng) {
    const int v4 = static_cast<int>(rng.next_u32() & 1u) + 2 * a3;
    r.col = col;
    r.row = row;
    r.sx = static_cast<std::int8_t>(sub_x);
    r.sy = static_cast<std::int8_t>(sub_y);
    r.count = 0;
    r.side = 0;
    r.axis = 0;
    r.dir = (rng.next_u32() & 1u) == 0 ? 1 : -1;
    if (v4 == 0) return;
    r.side = v4;
    const int roll = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(2 * v4));
    r.count = roll;
    int dx = 0, dy = 0;
    if (v4 & 1) {
        if (v4 > roll) {
            r.axis = 1;
            dx = (v4 >> 1) - roll;
            dy = -(v4 >> 1);
        } else {
            r.count = roll - v4;
            r.axis = 0;
            dx = -((v4 + 1) >> 1);
            dy = (roll - v4) - (v4 >> 1);
        }
    } else if (v4 > roll) {
        r.axis = 1;
        dx = roll - (v4 >> 1);
        dy = v4 >> 1;
    } else {
        r.count = roll - v4;
        r.axis = 0;
        dx = v4 >> 1;
        dy = (v4 >> 1) - (roll - v4);
    }
    r.sx = sub_add(static_cast<std::int8_t>(sub_x), 16 * dx);
    r.sy = sub_add(static_cast<std::int8_t>(sub_y), 16 * dy);
}

bool MovementSystem::building_cell(int col, int row) const {
    if (!grid_ || col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()))
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    return c && c->type >= 1 && c->type <= 11;
}

// 0x606700(a6): a type-0 cell whose shape is <= 0x36 and whose attr has the pavement bit, or
// (a6 == 0) the road-net bit 2 (the same rule as PedRouter::crossable).
bool MovementSystem::crossable(int col, int row, int a6) const {
    if (!grid_ || col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()))
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    if (!c || c->type != 0 || c->shape > 0x36u) return false;
    return (c->attr & 1u) != 0 || (a6 == 0 && (c->attr & 2u) != 0);
}

// 0x609AC0 (060/00609AC0.txt).
bool MovementSystem::street_quadrant(int col, int row, int sub_x, int sub_y) const {
    if (!grid_ || col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()) || sub_x < 0 || sub_y < 0 || sub_x > 95 ||
        sub_y > 95)
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    if (!c || c->type != 0 || c->shape >= quad_rows_.size()) return false;
    return ((quad_rows_[c->shape] >> (2 * (sub_x / 48) + sub_y / 48)) & 1u) != 0;
}

// 0x60BE40 (060/0060BE40.txt).
void MovementSystem::spiral_seed(SpotRing& r, int col, int row, int sub_x, int sub_y, IRng& rng) {
    r.col = col;
    r.row = row;
    r.sx = static_cast<std::int8_t>(sub_x);
    r.sy = static_cast<std::int8_t>(sub_y);
    r.count = 0;
    r.side = 0;
    r.axis = 0;
    r.dir = (rng.next_u32() & 1u) == 0 ? 1 : -1;   // rand(0x27C)
}

// 0x609060 and 0x607E80. A driveable road is not
// enough: patrols and ring searches both require an actual pavement.
bool MovementSystem::pavement_point(int c, int w, IRng& rng, SpotRing& r) const {
    if (!grid_ || c < 0 || w < 0) return false;
    const auto* cl = grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(w));
    if (!cl || cl->type != 0 || (cl->attr & 1u) == 0 || cl->shape == 54 ||
        cl->shape >= quad_rows_.size() || quad_rows_[cl->shape] == 0) return false;
    const unsigned mask = quad_rows_[cl->shape] & 15u;
    if (!mask) return false;
    int sx = 48, sy = 48;
    if (!(mask & 8u)) {
        int q = 0;  // 2*x + y, so x is the outer loop
        while (!(mask & (1u << q))) ++q;
        sx = static_cast<int>(rng.next_u32() % 12u) + 48 * (q / 2) + 18;
        sy = static_cast<int>(rng.next_u32() % 12u) + 48 * (q % 2) + 18;
    }
    r.col = c;
    r.row = w;
    r.sx = static_cast<std::int8_t>(sx);
    r.sy = static_cast<std::int8_t>(sy);
    return true;
}

// 0x608B00 (060/00608B00.txt).
void MovementSystem::spot_ring_snap(SpotRing& r, IRng& rng) const {
    if (!grid_) return;
    const auto hit = [&](int c, int w) { return pavement_point(c, w, rng, r); };
    const int x = r.col, y = r.row;
    for (int v = 0;; ++v) {
        if (x - v < 0 && x + v >= grid_->search_w() && y + v >= grid_->search_h() && y - v < 0) return;
        if (hit(x, y + v) || hit(x, y - v) || hit(x + v, y) || hit(x - v, y)) return;
        for (int t = 1; t < v; ++t)
            if (hit(x + t, y + v) || hit(x + t, y - v) || hit(x - t, y + v) ||
                hit(x - t, y - v) || hit(x + v, y + t) || hit(x + v, y - t) ||
                hit(x - v, y + t) || hit(x - v, y - t))
                return;
        if (hit(x + v, y + v) || hit(x + v, y - v) || hit(x - v, y + v) || hit(x - v, y - v))
            return;
    }
}

// 0x60BAB0 (060/0060BAB0.txt).
void MovementSystem::spot_ring_next(SpotRing& r, IRng& rng, int& col, int& row, int& sub_x,
                                    int& sub_y, RingPoint* ring_point) const {
    const auto cell_at = [&](int c, int w) -> const Cell* {   // 0x664D50
        if (!grid_ || c < 0 || w < 0 || c >= static_cast<int>(grid_->fine_width()) ||
            w >= static_cast<int>(grid_->fine_height()))
            return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(w));
    };
    // A street cell whose quadrant under the sub bytes is walkable (game+0x1220).
    const auto quad_ok = [&](int c, int w, int sx, int sy) {
        const Cell* cell = cell_at(c, w);
        if (!cell || cell->type != 0 || cell->shape >= quad_rows_.size()) return false;
        return ((quad_rows_[cell->shape] >> (2 * (sx / 48) + sy / 48)) & 1u) != 0;
    };
    // A street cell of shape <= 0x36 with attr bit 0.
    const auto lane_ok = [&](int c, int w) {
        const Cell* cell = cell_at(c, w);
        return cell && cell->type == 0 && cell->shape <= 0x36 && (cell->attr & 1u) != 0;
    };
    const auto out = [&](int c, int w, std::int8_t sx, std::int8_t sy) {
        col = c;
        row = w;
        sub_x = sx;
        sub_y = sy;
        if (ring_point) *ring_point = RingPoint{r.col, r.row, r.sx, r.sy};
    };
    if (!grid_) return out(r.col, r.row, r.sx, r.sy);
    int n = 0;   // ebp: the try counter and the step counter at once
    for (;;) {
        if (n >= 256) return out(r.col, r.row, r.sx, r.sy);
        ++n;
        if (r.axis)
            r.sx = sub_add(r.sx, (r.side & 1) ? -16 : 16);
        else
            r.sy = sub_add(r.sy, (r.side & 1) ? 16 : -16);
        carry_sub(r.col, r.row, r.sx, r.sy);
        if (++n >= r.side) {
            n = 0;
            r.axis = r.axis == 0 ? 1 : 0;
            if (r.axis) ++r.side;
        }
        if (!quad_ok(r.col, r.row, r.sx, r.sy) || !lane_ok(r.col, r.row)) continue;
        // rand(0x27A) % 8 - 4 and rand(0x27B) % 8 - 4, kept when the jittered
        // cell is a lane cell too.
        int jc = r.col, jr = r.row;
        std::int8_t jx = sub_add(r.sx, static_cast<int>(rng.next_u32() & 7u) - 4);
        std::int8_t jy = sub_add(r.sy, static_cast<int>(rng.next_u32() & 7u) - 4);
        carry_sub(jc, jr, jx, jy);
        if (quad_ok(r.col, r.row, r.sx, r.sy) && lane_ok(jc, jr)) return out(jc, jr, jx, jy);
        return out(r.col, r.row, r.sx, r.sy);
    }
}

void MovementSystem::set_pinned(std::size_t entity_index, bool pinned) {
    // S24: a fighter who came out of a building since the last bind has no agent yet, and
    // the pin was dropped with nowhere to land (close_combat_load_pins_and_checks_the_records:
    // both men unpinned for the whole fight once 113cc6df retired the spawn whose rebind had
    // given them one). Pinning makes his agent first.
    if (pinned && !state_for(entity_index)) ensure_agent(entity_index);
    if (State* s = state_for(entity_index)) s->pinned = pinned;
}

bool MovementSystem::act_gate(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s && s->act_gate;
}

// 0x5D2740, 750-756, 768-818. A kind-7 detour is a
// case-2 walk too. It runs in the civilian brain before step_agent,
// so return the act gate to the director for this update's tail.
bool MovementSystem::civilian_detour_step(std::size_t index, Entity& e, int wx, int wy,
                                           int gx, int gy, bool& gate, bool& run, IRng& rng,
                                           int dest_col, int dest_row) {
    State* s = state_for(index);
    if (!s || e.raw_tag != 16 || wx < 0 || wy < 0) return true;
    const int col = wx / 96, row = wy / 96, x = wx % 96, y = wy % 96;
    const bool entered = col != e.fine_col || row != e.fine_row;
    if (!entered && goal_kerb_blocked(e, wx, wy, gx, gy, dest_col, dest_row)) {
        e.walk_bits |= Entity::kWalkKerb;   // 0x5D2740 L754
        return false;
    }
    e.walk_bits = static_cast<std::uint8_t>(e.walk_bits & ~Entity::kWalkKerb);   // L827
    const Cell* cell = grid_ ? grid_->at(col, row) : nullptr;
    const auto zone = static_cast<std::uint8_t>(cell && !cell->type ? cell->shape : 41);
    gate = !entered && (x > 47) == (e.sub_x > 47) && (y > 47) == (e.sub_y > 47) &&
           (zone <= 20 || zone == 41) && zone < quad_rows_.size() &&
           (quad_rows_[zone] & (1u << (2 * (x > 47) + (y > 47)))) != 0;
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = static_cast<std::int8_t>(x);
    e.sub_y = static_cast<std::int8_t>(y);
    if (entered) {
        s->zone = zone;
        if (cell && !cell->type) {
            const bool fast = zone == 54 || zone == 37 || zone == 38;
            if (run != fast) {
                run = fast;
                civ_vt80(e, *s, rng);
            }
            if (!fast) street_entry_hook(e, *s, rng);
        }
    }
    return true;
}

void MovementSystem::set_act_hold(std::size_t entity_index, bool hold) {
    if (hold && !state_for(entity_index)) ensure_agent(entity_index);
    if (State* s = state_for(entity_index)) s->act_hold = hold;
}

bool MovementSystem::act_hold(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s && s->act_hold;
}

bool MovementSystem::take_vt80_clear(std::size_t entity_index) {
    State* s = state_for(entity_index);
    if (!s || !s->vt80_clear) return false;
    s->vt80_clear = false;
    return true;
}

// CIVROW1 (lane civilians r2): vt+0x80 of a class-16 person is 0x5D7110 (05D/005D7110.txt)
// : its head draws rand(0x296) and & 7 == 0 clears +0x64 bit 7, before the top goal's
// arm. The recode's act-free part of 0x5D7110 (the walk row) is the mover's own. Draws on the
// walker's stream (the main one; a private-stream walker is never class 16). The flee (0x5D2740
// case 5) is not a Walk goal: its legs draw nothing here.
// (lane gaps1to1 r2): every person vtable's +0x80 slot, read from the exe
// (the 19 .rdata vtables whose +0x80 is a person handler), is 0x40346D = 0x5D7110 (16, 24, 36,
// the lawyer, the command ...), 0x408ECC = 0x6F65C0 (28, 31 and 0x781878's hood) or 0x407248 =
// 0x519470 (17, 18). 0x6F65C0 and 0x519470 return at once on an empty goal list (+0x54 == 0,
// 06F/006F65C0.txt, 051/00519470.txt), else end in 0x5D7110 (0x6F65C0 first pops a goal-3 top
// when the gun is not a long gun, which no walk site has on top), and 0x5D7110 draws only past
// the same test. So a non-civilian walker draws one rand(0x296) at each mover-side
// vt+0x80 whose goal list still holds a goal: a zone-run toggle (the walk on top), a record join
// (the Stop just pushed), a goal end with another goal under it. The +0x64 bit 7 it clears has
// no recode reader outside the civilian director; the draw is kept. The press walkers' private
// stream keeps them off the shared one.
// +0x54 is his order. 0x5D7110 draws with an order alone.
// 0x519470 @0x519482-84 and 0x6F65C0 both test the new top
// as well, via OrderSystem::walk_parents at the end of the last goal.
void MovementSystem::civ_vt80(const Entity& e, State& s, IRng& rng, bool goals_left) const {
    if (e.kind != EntityKind::Person || s.private_stream || fleeing(e, s)) return;
    if (e.raw_tag != 16) {
        if (goals_left || (vt80_order_gate_ && vt80_order_gate_(s.entity_index)))
            (void)rng.next_u32();   // rand(0x296), 0x5D7110 L87
        return;
    }
    if ((rng.next_u32() & 7u) == 0) s.vt80_clear = true;   // rand(0x296), L87
}

// (stage A), 05D/005DD9D0.txt: the three draws, then the square in order.
std::vector<std::pair<int, int>> MovementSystem::body_scan_order_5DD9D0(int col, int row, int r,
                                                                        IRng& rng) {
    const int sx = (rng.next_u32() & 1u) != 0 ? 1 : -1;   // rand(0x2A9) @0x5DD9DC
    const int sy = (rng.next_u32() & 1u) != 0 ? 1 : -1;   // rand(0x2AA) @0x5DDA24
    const bool x_inner = (rng.next_u32() & 1u) != 0;      // rand(0x2AB) @0x5DDA65
    std::vector<std::pair<int, int>> out;
    const int x0 = col - sx * r, y0 = row - sy * r, n = 2 * r + 1;
    for (int a = 0; a < n; ++a)
        for (int b = 0; b < n; ++b)
            out.emplace_back(x_inner ? x0 + sx * b : x0 + sx * a,
                             x_inner ? y0 + sy * a : y0 + sy * b);
    return out;
}

// 0x5D2740 (@0x5D311A-@0x5D3150), inside the street-tile,
// non-54 / 37 / 38 branch of a walk step's cell entry. +0x64 bits 8-10 set: one off (
// whatever the class). Clear, a class-16 walker runs 0x408143(pos, 1) = 0x5DD9D0: the three
// draws, then the head of the body list +0x24 (0x40406B -> 0x61F250) of the first visited cell
// that exists, is a street tile (vt+0x20 == 0) and holds a body. A head whose +0x68 marker is set
// is joined (0x407FF4 = 0x5DD910) and the bits go to 7 (L812), joined or not (0x5DD910 returns at
// once for a walker already listed). The flee (case 5) is not this step.
void MovementSystem::street_entry_hook(Entity& e, State& s, IRng& rng) {
    if (fleeing(e, s)) return;
    if (e.body_cool != 0) {
        --e.body_cool;
        return;
    }
    if (e.raw_tag != 16 || s.private_stream) return;
    std::uint32_t head = 0;
    for (const auto& [c, r] : body_scan_order_5DD9D0(e.fine_col, e.fine_row, 1, rng)) {
        if (!grid_ || c < 0 || r < 0 || c >= static_cast<int>(grid_->fine_width()) ||
            r >= static_cast<int>(grid_->fine_height()))
            continue;   // 0x402851: no cell
        const Cell* cl = grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0) continue;
        head = body_head(c, r);
        if (head != 0) break;
    }
    if (head == 0 || !hook_all_ || head > hook_all_->size()) return;
    const std::uint32_t m1 = (*hook_all_)[head - 1].marker1;   // the head's +0x68
    if (m1 == 0 || m1 > records_.size()) return;
    body_join_5DD910(e, s, m1, head, rng);
    e.body_cool = 7;   // +0x64 |= 0x700
}

// 0x5DD910 (05D/005DD910.txt), this = the walker, a2 = the marker, a3 = the body. Only for a walker
// whose +0x68 is 0: +0x68 := marker, marker vt+8 (add him), a spot off the marker's ring
// (0x404656 -> 0x60BAB0 on marker +4), the goals cleared (0x407FD1), order +0xC &= ~0x7C00 (code
// 0), Stop(0, 127 + rand(0x2A7) & 0x7F, body) (0x402DB0 -> 0x565790), the route to the spot over
// it (0x407068, run = rand(0x2A8) & 7 == 0), vt+0x80 (0x5D7110: rand(0x296)). The draws run here;
// the goals, the code and the walk are the director's (take_body_join, its tail pass). REDUCTION
// (named): the walk's own route draws land in that pass, after the update's other walkers.
void MovementSystem::body_join_5DD910(Entity& e, State& s, std::uint32_t marker1,
                                      std::uint32_t body1, IRng& rng) {
    if (e.marker1 != 0) return;
    e.marker1 = marker1;
    Record68& m = records_[marker1 - 1];
    marker_add(m, static_cast<std::uint32_t>(s.entity_index) + 1u);
    BodyJoin j;
    spot_ring_next(m.ring, rng, j.col, j.row, j.sub_x, j.sub_y);
    j.count = static_cast<int>(rng.next_u32() & 0x7Fu) + 127;   // rand(0x2A7)
    j.run = (rng.next_u32() & 7u) == 0;                        // rand(0x2A8)
    j.target1 = body1;   // a3, the body (round 10)
    civ_vt80(e, s, rng);                                        // vt+0x80: rand(0x296)
    s.join = j;
    s.join_pending = true;
}

// Round 10: 0x5D2740 case 0xC past the count test (05D/005D2740.txt).
//  - +15 (frame) != 0 -> LABEL_656 (no face, no draw).
//  - L2677: 0x407356(target +12 -> +4): face him (the 8 / 16 facing rule of face_toward).
//  - r = 0x408D96(0x3E8) % 100: r >= 10 -> +17 := 2; r == 0 and (+0x40 & 3) == 0 ->
//    4; otherwise 5; +89 := 0x4084C2(+88, action) (the anim row).
//  - LABEL_656: +15 += city+0x16D8 (the speed byte); when the row's frame count at
//    his facing (+0x14 -> row +89 -> +14 facing, byte +4) <= the new value, +15 := value % count;
//    +8 := count - speed (a word, no floor).
int MovementSystem::stop12_loop(Entity& e, int count, const Entity* target, IRng& rng,
                                int speed) const {
    if (e.frame == 0) {
        if (target) {
            const int dx = (static_cast<int>(target->fine_col) - e.fine_col) * 96 + target->sub_x -
                           e.sub_x;
            const int dy = (static_cast<int>(target->fine_row) - e.fine_row) * 96 + target->sub_y -
                           e.sub_y;
            std::uint8_t flip = 0;
            face_toward(dx, dy, row_facings(e), e.facing, flip);
        }
        const std::uint32_t r = rng.next_u32() % 100u;
        std::uint8_t act = 5;
        if (r >= 10) act = 2;
        else if (r == 0 && (e.id & 3u) == 0) act = 4;
        e.action = act;
        if (actions_) e.anim_id = actions_->anim_for(e.anim_set, act);
    }
    const int f = (e.frame + speed) & 0xFF;
    const int n = anim_frames(e);
    e.frame = static_cast<std::uint8_t>(n > 0 && n <= f ? f % n : f);
    return static_cast<std::int16_t>(count - speed);
}

bool MovementSystem::take_body_join(std::size_t entity_index, BodyJoin& out) {
    State* s = state_for(entity_index);
    if (!s || !s->join_pending) return false;
    s->join_pending = false;
    out = s->join;
    return true;
}

std::vector<std::uint32_t> MovementSystem::take_body_cell(int col, int row) {
    const auto it = body_cells_.find((static_cast<std::uint32_t>(row) << 16) |
                                    static_cast<std::uint32_t>(col));
    if (it == body_cells_.end()) return {};
    auto bodies = std::move(it->second);
    body_cells_.erase(it);
    return bodies;
}

std::uint32_t MovementSystem::body_head(int col, int row) const {
    if (col < 0 || row < 0) return 0;
    const auto it = body_cells_.find((static_cast<std::uint32_t>(row) << 16) |
                                     static_cast<std::uint32_t>(col));
    return it == body_cells_.end() || it->second.empty() ? 0 : it->second.front();
}

void MovementSystem::body_fall_end(std::vector<Entity>& all, std::size_t index, bool make_marker,
                                   IRng& rng) {
    if (index >= all.size()) return;
    Entity& d = all[index];
    const auto index1 = static_cast<std::uint32_t>(index) + 1u;
    // The cell at the person's +4 / +6 (0x402851; none: no list, no vt calls) takes vt+0x38 =
    // 0x4094EE -> 0x61F1B0: the body at the head of its +0x24 list unless listed already.
    const bool on_map = grid_ && d.fine_col < grid_->fine_width() && d.fine_row < grid_->fine_height();
    if (on_map && d.body_seq == 0) {
        d.body_seq = ++body_seq_;
        auto& l = body_cells_[(static_cast<std::uint32_t>(d.fine_row) << 16) | d.fine_col];
        l.insert(l.begin(), index1);
    }
    if (!make_marker) return;
    // 0x5D2740 LABEL_495: the goals cleared and +0x68 := 0, so the old marker's
    // vt+4 never runs (a dying onlooker stays on his old marker's list).
    d.marker1 = 0;
    // operator new(0x68), 0x4025A9 = the ctor 0x5212C0 (the ring 0x60BE10), +0x68 :=
    // it, mode +0x24 := 3, vt+8 (List_add_unique) the dead man: onto city +0x2A8
    // unless listed (a new object is never listed).
    // L1680 0x4029CD = 0x5214F0(pos): the ring's Pos := the body's (0x606360), 0x608B00 moves it to
    // the nearest street cell (its draws), +0x20 := the serial (record_new), then L1681 0x403783 =
    // 0x60BE90 seeds the ring at the body's Pos with a3 = 2 (rand(0x27D) / 0x27C / 0x27E). The
    // listing on city +0x2A8 comes first in retail; no draw sits between.
    const std::uint32_t r1 = record_new(kRecordBody, d.fine_col, d.fine_row, d.sub_x, d.sub_y, rng);
    Record68& m = records_[r1 - 1];
    marker_add(m, index1);
    spot_ring_seed(m.ring, d.fine_col, d.fine_row, d.sub_x, d.sub_y, 2, rng);
    d.marker1 = r1;
}

std::uint32_t MovementSystem::record_new(std::uint8_t mode, int col, int row, int sub_x, int sub_y,
                                         IRng& rng) {
    Record68 m;
    m.mode = mode;
    m.ring.col = col;
    m.ring.row = row;
    m.ring.sx = static_cast<std::int8_t>(sub_x);
    m.ring.sy = static_cast<std::int8_t>(sub_y);
    spot_ring_snap(m.ring, rng);
    m.serial = marker_serial_++;
    records_.push_back(std::move(m));
    return static_cast<std::uint32_t>(records_.size());
}

void MovementSystem::record_remove(std::uint32_t record1, std::uint32_t person1) {
    if (record1 == 0 || record1 > records_.size()) return;
    auto& l = records_[record1 - 1].people;
    const auto it = std::find(l.begin(), l.end(), person1);
    if (it != l.end()) l.erase(it);
}

void MovementSystem::record_add(std::uint32_t record1, std::uint32_t person1) {
    if (record1 != 0 && record1 <= records_.size()) marker_add(records_[record1 - 1], person1);
}

void MovementSystem::record_spot(std::uint32_t record1, IRng& rng, int& col, int& row, int& sub_x,
                                 int& sub_y) {
    if (record1 == 0 || record1 > records_.size()) return;
    spot_ring_next(records_[record1 - 1].ring, rng, col, row, sub_x, sub_y);
}

void MovementSystem::record_set_done(std::uint32_t record1) {
    if (record1 != 0 && record1 <= records_.size()) records_[record1 - 1].done = true;
}

bool MovementSystem::record_done(std::uint32_t record1) const {
    return record1 == 0 || record1 > records_.size() || records_[record1 - 1].done;
}

void MovementSystem::record_join_5DD870(std::vector<Entity>& all, std::size_t index,
                                        std::uint32_t record1, std::uint32_t face1, IRng& rng, int hold) {
    if (index >= all.size() || record1 == 0 || record1 > records_.size()) return;
    Entity& e = all[index];
    const auto index1 = static_cast<std::uint32_t>(index) + 1u;
    if (e.marker1 != 0) {   // @0x5DD87F-@0x5DD888: the old record's vt+4, then 0x521E00
        record_remove(e.marker1, index1);
        record_set_done(e.marker1);
    }
    e.marker1 = record1;
    Record68& m = records_[record1 - 1];
    marker_add(m, index1);
    BodyJoin j;
    spot_ring_next(m.ring, rng, j.col, j.row, j.sub_x, j.sub_y);
    j.count = hold;    // push 2EE0h @0x5DD8D4
    j.run = true;      // push 1 @0x5DD8EB
    j.target1 = face1;   // a3 (round 10)
    State* s = state_for(index);
    if (!s) return;
    civ_vt80(e, *s, rng);   // vt+0x80 @0x5DD8FD
    s->join = j;
    s->join_pending = true;
}

// 0x521E10 (052/00521E10.txt) on each due marker: an empty list sets done (+0x1C); otherwise each
// listed person by his state code (+0x24 bits 27-29): 2 (dead / removed) on a mode-3 marker reseeds
// the ring at that person's Pos with a3 = 2 (0x403783 -> 0x60BE90) while the list's count +0x34 <=
// side * (side - 1) / 2 (side = ring +0xC, 0x407F4A -> 0x60C0C0); 3 (a detached street object)
// leaves and its id's object joins - no person of the recode carries code 3. State 2 here: dead
// with the fall over, or in custody (0x10000000 is the arrest's too).
void MovementSystem::tick_records(const std::vector<Entity>& all, IRng& rng, bool heavy) {
    const std::uint32_t phase = marker_frame_++ >> 1;
    if (!heavy) return;   // 0x663EF0 L547: records precede city people
    for (Record68& m : records_) {
        if (((phase + m.serial) & 0xFu) != 0) continue;
        if (m.people.empty()) {
            m.done = true;
            continue;
        }
        // On any other mode a code-2 person leaves (vt+4 0x5219D0); the walk goes on
        // from the next node (the cursor +0x30 already stepped past him), so a copy is walked.
        const std::vector<std::uint32_t> walk = m.people;
        for (const std::uint32_t p1 : walk) {
            if (p1 == 0 || p1 > all.size()) continue;
            const Entity& p = all[p1 - 1];
            const bool code2 = (!p.alive && !p.falling && !p.burning) || p.custody;
            if (!code2) continue;
            if (m.mode != kRecordBody) {
                const auto it = std::find(m.people.begin(), m.people.end(), p1);
                if (it != m.people.end()) m.people.erase(it);
                continue;
            }
            const int side = m.ring.side;
            if (static_cast<int>(m.people.size()) <= ((side - 1) * side) >> 1)
                spot_ring_seed(m.ring, p.fine_col, p.fine_row, p.sub_x, p.sub_y, 2, rng);
        }
    }
}

void MovementSystem::week_cleanup_bodies(std::vector<Entity>& all, const std::vector<bool>& held,
                                         const std::vector<std::uint32_t>& limbo,
                                         std::vector<std::uint32_t>& deleted) {
    // the limbo list (city +0x24), in list order. A body held by a crime record (+0x50 != 0,
    // 0x405BFF) is skipped; one of age <= 1 gets one more (+0x40000000); an older one is unlinked
    // (0x40204A) and taken off both cell chains (0x405FD3 -> 0x712810) and deleted (vt0(1)).
    for (const std::uint32_t i1 : limbo) {
        if (i1 == 0 || i1 > all.size()) continue;
        const std::size_t i = i1 - 1;
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.alive || e.falling || e.burning ||
            (e.corpse_swept && !e.limbo))
            continue;
        if (i < held.size() && held[i]) continue;
        if (e.body_age <= 1) {
            ++e.body_age;
            continue;
        }
        e.corpse_swept = true;
        deleted.push_back(i1);
        if (e.body_seq != 0) {
            const auto it = body_cells_.find((static_cast<std::uint32_t>(e.fine_row) << 16) |
                                             e.fine_col);
            if (it != body_cells_.end()) {
                auto& l = it->second;
                l.erase(std::remove(l.begin(), l.end(), i1), l.end());
                if (l.empty()) body_cells_.erase(it);
            }
            e.body_seq = 0;
        }
    }
    // every marker of city +0x2A8 is deleted (vt0(1)) and the list emptied. A body keeps
    // its +0x68 (0x660B70 unlinked it, so neither 0x5D1EC0 nor 0x6635D0's vt+0x54 = 0x5DD6B0 ever
    // clears it): retail reads freed memory there (a use-after-free). CHOICE (named, main's ruling
    // 2026-12-08): every +0x68 left pointing at a deleted marker is cleared with it, so such a body
    // is no longer joinable (0x5DD9D0 finds it, its +0x68 is 0). Live civilians' are 0 already
    // (0x5D1EC0 at step 22).
    for (Entity& e : all) e.marker1 = 0;
    records_.clear();
}

void MovementSystem::week_cleanup_bodies(std::vector<Entity>& all, const std::vector<bool>& held) {
    std::vector<std::uint32_t> bank, deleted;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && !all[i].alive)
            bank.push_back(static_cast<std::uint32_t>(i + 1));
    week_cleanup_bodies(all, held, bank, deleted);
}

void MovementSystem::rebuild_body_cells(const std::vector<Entity>& all) {
    body_cells_.clear();
    std::vector<std::uint32_t> order;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].body_seq != 0 && !all[i].corpse_swept) order.push_back(static_cast<std::uint32_t>(i));
    std::sort(order.begin(), order.end(),
              [&](std::uint32_t a, std::uint32_t b) { return all[a].body_seq > all[b].body_seq; });
    for (const std::uint32_t i : order)
        body_cells_[(static_cast<std::uint32_t>(all[i].fine_row) << 16) | all[i].fine_col].push_back(i + 1u);
}

bool MovementSystem::pinned(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s && s->pinned;
}

// The two ends of a hold. Every release path of the order system
// (and World's prisoner release) calls set_controlled(false), which made the
// released man uncontrolled whatever he had been: a civilian, who is the
// director's (controlled, walking only its errands), joined the ambient
// wander for good. The hold remembers the state under it and the release
// gives it back. An owner's set_controlled(true) on a held man (a rebind of
// his own system) moves the remembered state, not the hold.
void MovementSystem::set_controlled(std::size_t entity_index, bool controlled) {
    State* s = state_for(entity_index);
    if (!s) return;
    if (controlled) {
        if (s->hold_restore != 0) s->hold_restore = 2;
        s->controlled = true;
        return;
    }
    s->controlled = s->hold_restore == 2;
    s->hold_restore = 0;
}

void MovementSystem::hold(std::size_t entity_index) {
    State* s = state_for(entity_index);
    if (!s) return;
    if (s->hold_restore == 0) s->hold_restore = s->controlled ? 2 : 1;
    s->controlled = true;
}

void MovementSystem::set_private_stream(std::size_t entity_index, bool on) {
    if (State* s = state_for(entity_index)) s->private_stream = on;
}

namespace {
inline std::uint32_t pack_cell(int col, int row) {
    return (static_cast<std::uint32_t>(row) << 16) |
           static_cast<std::uint32_t>(col & 0xFFFF);
}
}  // namespace

// Uniform FIFO flood over walkable cells (the recovered planners are BFS-class:
// System B; no costs/heuristics). 4-connected: BOTH
// recovered pedestrian planners emit only axis-aligned legs — System A pushes
// L-dogleg Walk goals with dir (sx,0) then (0,sy) (path_PushLeg), and
// System B floods straight x/y rays. The old 8-connected flood produced
// mostly-diagonal legs, and a diagonal leg moves 2 px on BOTH axes per tick
// (spec §5.2 math) = 2.83 px/tick euclidean — walkers visibly ~40% faster
// than the spec's 2 px/tick walk ("run speed" at 1X). Axis legs restore the
// cadence of one 96-px cell per 48 ticks (validation #6).
// Returns the cell chain from AFTER src to dest (empty when unreachable or
// already there). Flat epoch-stamped workspace: 2,000 concurrent civilians
// replan routinely, so per-search allocation/hashing is the hot path.
std::vector<std::uint32_t> MovementSystem::find_path(int src_col, int src_row,
                                                     int dest_col, int dest_row) const {
    std::vector<std::uint32_t> out;
    if (!grid_) return out;
    if (src_col == dest_col && src_row == dest_row) return out;
    if (!walkable(dest_col, dest_row)) return out;
    // O(1) reachability gate: different walk components can never connect —
    // without this, every unreachable destination flooded the whole map.
    if (cache_valid_ && walk_fast(src_col, src_row)) {
        const std::size_t si =
            static_cast<std::size_t>(src_row) * walk_w_ + src_col;
        const std::size_t di =
            static_cast<std::size_t>(dest_row) * walk_w_ + dest_col;
        if (comp_[si] != comp_[di]) return out;
    }
    const int fw = static_cast<int>(grid_->fine_width());
    const int fh = static_cast<int>(grid_->fine_height());
    const std::size_t n_cells = static_cast<std::size_t>(fw) * fh;
    if (bfs_seen_.size() != n_cells) {
        bfs_seen_.assign(n_cells, 0);
        bfs_parent_.assign(n_cells, 0);
        bfs_epoch_ = 0;
    }
    ++bfs_epoch_;
    if (bfs_epoch_ == 0) {   // stamp wrap: reset
        bfs_seen_.assign(n_cells, 0);
        bfs_epoch_ = 1;
    }
    bfs_queue_.clear();

    static const int kDx[4] = {-1, 0, 0, 1};
    static const int kDy[4] = {0, -1, 1, 0};
    const auto idx_of = [&](int c, int r) {
        return static_cast<std::size_t>(r) * fw + c;
    };
    const std::size_t src = idx_of(src_col, src_row);
    const std::size_t dst = idx_of(dest_col, dest_row);
    bfs_seen_[src] = bfs_epoch_;
    bfs_parent_[src] = static_cast<std::uint32_t>(src);
    bfs_queue_.push_back(static_cast<std::uint32_t>(src));
    bool found = false;
    for (std::size_t head = 0; head < bfs_queue_.size(); ++head) {
        const std::uint32_t cur = bfs_queue_[head];
        if (cur == dst) { found = true; break; }
        const int cc = static_cast<int>(cur % static_cast<std::uint32_t>(fw));
        const int cr = static_cast<int>(cur / static_cast<std::uint32_t>(fw));
        for (int i = 0; i < 4; ++i) {
            const int nc = cc + kDx[i], nr = cr + kDy[i];
            if (nc < 0 || nr < 0 || nc >= fw || nr >= fh) continue;
            const std::size_t ni = idx_of(nc, nr);
            if (bfs_seen_[ni] == bfs_epoch_) continue;
            if (!walkable(nc, nr)) { bfs_seen_[ni] = bfs_epoch_; continue; }
            // A fully fenced edge is impassable, but the CELL may still be
            // reached around the fence line: skip WITHOUT stamping seen.
            if (cache_valid_ && edge_bits_raw(cc, cr, kDx[i], kDy[i]) == 3)
                continue;
            bfs_seen_[ni] = bfs_epoch_;
            bfs_parent_[ni] = cur;
            bfs_queue_.push_back(static_cast<std::uint32_t>(ni));
        }
    }
    if (!found && (bfs_seen_[dst] != bfs_epoch_)) return out;
    // Walk back dst -> src; store reversed (back() = next step).
    std::size_t cur = dst;
    while (cur != src) {
        const int cc = static_cast<int>(cur % static_cast<std::uint32_t>(fw));
        const int cr = static_cast<int>(cur / static_cast<std::uint32_t>(fw));
        out.push_back(pack_cell(cc, cr));
        cur = bfs_parent_[cur];
    }
    return out;
}

// 0x564060 @0x564276 pushes a constant 1 as the LAST argument of
// 0x5642C0. The preceding flag is separate. The last argument reaches
// 0x564850 L171/174 and 0x606700 L22, so only pavement is crossable.
// Apply that rule to the ordinary route and both route_goals arms.
static constexpr int kPavementOnly = 1;

// The route between two walkable cells is checked
// against the recode's walk model cell by cell (walkable, no fully fenced
// edge — the section-11 quadrants / fence props are the recode's, so a
// leg retail's quadrant walker would take may be refused here).
std::vector<std::uint32_t> MovementSystem::ped_path(const Entity& e, const State& s,
                                                    std::uint32_t salt, IRng* rng) const {
    std::vector<std::uint32_t> out;
    const int src_col = e.fine_col, src_row = e.fine_row;
    const int dest_col = s.dest_col, dest_row = s.dest_row;
    if (!grid_ || legacy_walk_ || grid_->fine_height() > 256) return out;
    if (src_col == dest_col && src_row == dest_row) return out;
    if (!walkable(src_col, src_row) || !walkable(dest_col, dest_row)) return out;
    if (!cache_valid_) rebuild_walk_cache();
    PedRouter r(*grid_, river_, salt);
    r.drawing(rng);   // The walk's push rolls on the shared stream
    const PedPos from{src_col, src_row, e.sub_x, e.sub_y};
    PedPos to{dest_col, dest_row, 48, 48};
    // 0x606340 supplies 48 when no explicit point was provided.
    if (s.dest_sx >= 0 && s.dest_sy >= 0) {
        to.sx = s.dest_sx;
        to.sy = s.dest_sy;
    }
    if (!r.route(from, to, kPavementOnly)) return out;
    std::vector<std::uint32_t> chain = r.steps(from, ped_lanes_);
    if (chain.empty()) return out;
    int pc = src_col, pr = src_row;
    for (const std::uint32_t k : chain) {
        const int c = ped_node_col(k), rr = ped_node_row(k);
        if (c == pc && rr == pr) continue;   // a move inside the cell
        if (!walkable(c, rr)) return out;
        if (cache_valid_ && edge_bits_raw(pc, pr, c - pc, rr - pr) == 3) return out;
        pc = c;
        pr = rr;
    }
    if (pc != dest_col || pr != dest_row) return out;
    out.assign(chain.rbegin(), chain.rend());   // back() = the next step
    return out;
}

bool MovementSystem::order_goto(std::size_t entity_index, int dest_col, int dest_row) {
    State* s = state_for(entity_index);
    if (!s) return false;
    Entity* e = nullptr;   // resolved in tick; path from the CURRENT position
    (void)e;
    s->directed = true;
    s->done = false;
    s->arrived = false;
    s->dest_col = static_cast<std::uint16_t>(dest_col);
    s->dest_row = static_cast<std::uint16_t>(dest_row);
    s->path.clear();       // (re)planned on the next directed step
    s->repath = 0;
    s->run = false;        // Each order carries its own run bit
    s->zone_run = false;   // Fresh Walk goals carry speed 0
    s->leg_stop = 0;
    s->dest_sx = s->dest_sy = -1;
    s->point_walk = false;   // d.4
    s->lane_x = s->lane_y = -1;
    s->lane.clear();   // set_lane after the walk is issued
    s->lane_at = 0;
    s->lane_stop_x = s->lane_stop_y = -1;
    s->lane_indoor = false;
    s->exiting = false;
    s->in_col = s->in_row = 0xFFFF;
    s->in_sx = s->in_sy = 48;   // No destination, no leftover point (v269 writes the bytes)
    // The new walk starts from where he stands. Every retail walk
    // install puts its goals at the head of the order's goal list (0x407FD1 = 0x5631B0 empties
    // the list first, or 0x405461 = 0x563080 / 0x40124E = 0x565C30 push on top; the tail append
    // 0x563120 has one caller, 0x569660's list copy), and the step is the head goal's own
    // (0x5D2740 case 2: the stride along the goal's sign bytes from his position).
    // The recode kept a Walk-mode agent on the leg in hand to its cell's centre band before
    // it planned, so every re-issued walk finished the old step first. He now stands between
    // legs (as a directed walker does after each leg) and plans on his next update.
    if (s->mode == Mode::Walk) s->mode = Mode::Stand;
    if (s->mode == Mode::Stand) s->idle_ticks = 0;   // step immediately
    return true;
}

// 0x565120's whole axis rule inside one cell (0x564060 0x565E40 L44's
// same-cell arm): PedRouter::leg already ports @0x565182-@0x52523C (M4 verified the operands),
// so the goals are its push order reversed into walk order (the last pushed walks first).
std::vector<MovementSystem::LaneGoal> MovementSystem::lane_route_cell(int col, int row, int ax,
                                                                      int ay, int bx,
                                                                      int by) const {
    if (!grid_ || legacy_walk_ || grid_->fine_height() > 256) return lane_route(ax, ay, bx, by);
    if (!cache_valid_) rebuild_walk_cache();
    const PedRouter r(*grid_, river_, 0);
    const std::vector<PedGoal> g = r.leg(PedPos{col, row, ax, ay}, PedPos{col, row, bx, by}, false);
    std::vector<LaneGoal> out;
    for (auto it = g.rbegin(); it != g.rend(); ++it) {
        LaneGoal k;
        k.sx = static_cast<std::int8_t>(it->sx);
        k.sy = static_cast<std::int8_t>(it->sy);
        k.gx = static_cast<std::int8_t>(it->dx);
        k.gy = static_cast<std::int8_t>(it->dy);
        out.push_back(k);
    }
    return out;
}

std::vector<MovementSystem::WorldGoal> MovementSystem::leg_goals(int fc, int fr, int fsx, int fsy,
                                                                 int tc, int tr, int tsx,
                                                                 int tsy) const {
    std::vector<WorldGoal> out;
    if (!grid_ || legacy_walk_ || grid_->fine_height() > 256) {
        // The default 0x565120 rule: |dy| <= |dx| runs y (to the start's x) then x,
        // else x (to the start's y) then y; an axis with no distance gets no goal.
        const int ax = fc * 96 + fsx, ay = fr * 96 + fsy, bx = tc * 96 + tsx, by = tr * 96 + tsy;
        const int dx = bx - ax, dy = by - ay;
        const auto sg = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
        const auto iabs = [](int v) { return v < 0 ? -v : v; };
        if (iabs(dy) <= iabs(dx)) {
            if (dy) out.push_back({ax, by, 0, sg(dy), false, false});
            if (dx) out.push_back({bx, by, sg(dx), 0, false, false});
        } else {
            if (dx) out.push_back({bx, ay, sg(dx), 0, false, false});
            if (dy) out.push_back({bx, by, 0, sg(dy), false, false});
        }
        return out;
    }
    if (!cache_valid_) rebuild_walk_cache();
    const PedRouter r(*grid_, river_, 0);
    const std::vector<PedGoal> g = r.leg(PedPos{fc, fr, fsx, fsy}, PedPos{tc, tr, tsx, tsy}, false);
    for (auto it = g.rbegin(); it != g.rend(); ++it)
        out.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, false});
    return out;
}

// 0x565120 (056/00565120.txt) with start and end on one cell, not in a
// building (0x4080C6 false: the L13 test). The goals are pushed at the list head, the
// full-destination goal first, so the second runs first: |dy| <= |dx| runs y (to the
// start's x) then x, else x (to the start's y) then y. An axis with no distance pushes none.
std::vector<MovementSystem::LaneGoal> MovementSystem::lane_route(int ax, int ay, int bx,
                                                                 int by) {
    const int dx = bx - ax, dy = by - ay;
    const auto sgn = [](int v) {
        return static_cast<std::int8_t>(v > 0 ? 1 : (v < 0 ? -1 : 0));
    };
    std::vector<LaneGoal> out;
    LaneGoal gx, gy;
    if (std::abs(dy) <= std::abs(dx)) {
        gy.sx = static_cast<std::int8_t>(ax);
        gy.sy = static_cast<std::int8_t>(by);
        gy.gy = sgn(dy);
        gx.sx = static_cast<std::int8_t>(bx);
        gx.sy = static_cast<std::int8_t>(by);
        gx.gx = sgn(dx);
        if (dy != 0) out.push_back(gy);
        if (dx != 0) out.push_back(gx);
    } else {
        gx.sx = static_cast<std::int8_t>(bx);
        gx.sy = static_cast<std::int8_t>(ay);
        gx.gx = sgn(dx);
        gy.sx = static_cast<std::int8_t>(bx);
        gy.sy = static_cast<std::int8_t>(by);
        gy.gy = sgn(dy);
        if (dx != 0) out.push_back(gx);
        if (dy != 0) out.push_back(gy);
    }
    return out;
}

// 0x563670 and. The three resets use the child list
// of goal 6 (ECX = [edx+0Ch] at 0x4C5699, 0x58216E and 0x744A3E).
std::vector<MovementSystem::WorldGoal> MovementSystem::cut_corners(
    int mx, int my, const std::vector<WorldGoal>& spliced) {
    // 0x563670 opens with 0x563B40: a goal with neither sign goes.
    std::vector<WorldGoal> k;
    for (const WorldGoal& g : spliced)
        if (g.gx != 0 || g.gy != 0) k.push_back(g);
    if (k.size() < 2) return k;
    // 0x5633F0: a goal followed by one of the same signs at the same Pos goes; two goals
    // on one axis the same way become the second's end, and one turning back drops the
    // first.
    for (std::size_t i = 1; i < k.size();) {
        WorldGoal& a = k[i - 1];
        const WorldGoal& b = k[i];
        if (a.cut || b.cut) {
            ++i;
            continue;
        }
        if (a.gx == b.gx && a.gy == b.gy && a.x == b.x && a.y == b.y) {
            k.erase(k.begin() + static_cast<std::ptrdiff_t>(i - 1));
            continue;
        }
        const bool on_x = a.gx != 0 && a.gy == 0 && b.gx == a.gx && b.gy == 0;
        const bool on_y = a.gy != 0 && a.gx == 0 && b.gy == a.gy && b.gx == 0;
        if (on_x || on_y) {
            const int d = on_x ? (b.x - a.x) / a.gx : (b.y - a.y) / a.gy;
            if (d <= 0) {
                k.erase(k.begin() + static_cast<std::ptrdiff_t>(i - 1));
            } else {
                a.x = b.x;
                a.y = b.y;
                k.erase(k.begin() + static_cast<std::ptrdiff_t>(i));
            }
            continue;
        }
        ++i;
    }
    // 0x563670's corner cut over each x-then-y / y-then-x pair with neither goal cut yet;
    // the point before a goal is the goal before it, or his start.
    for (std::size_t i = 1; i < k.size(); ++i) {
        WorldGoal& a = k[i - 1];
        WorldGoal& b = k[i];
        if (a.cut || b.cut) continue;
        const int ppx = i >= 2 ? k[i - 2].x : mx;
        const int ppy = i >= 2 ? k[i - 2].y : my;
        if (a.gx != 0 && a.gy == 0 && b.gx == 0 && b.gy != 0) {
            const int l1 = std::abs(a.x - ppx), l2 = std::abs(b.y - a.y);
            if (l1 > 8 && l2 > 8) {
                WorldGoal d;
                d.x = a.x;
                d.y = a.y + 8 * b.gy;
                d.gx = a.gx;
                d.gy = b.gy;
                d.cut = true;
                a.x = a.x - 8 * a.gx;
                k.insert(k.begin() + static_cast<std::ptrdiff_t>(i), d);
                ++i;   // the next pair is (b, the goal after it)
            } else if (l1 > 8) {
                b.gx = a.gx;
                b.cut = true;
                a.x = a.x - l2 * a.gx;
            } else if (l2 > 8) {
                a.gy = b.gy;
                a.cut = true;
                a.y = a.y + l1 * b.gy;
            }
        } else if (a.gy != 0 && a.gx == 0 && b.gy == 0 && b.gx != 0) {
            const int l1 = std::abs(a.y - ppy), l2 = std::abs(b.x - a.x);
            if (l1 > 8 && l2 > 8) {
                WorldGoal d;
                d.x = a.x + 8 * b.gx;
                d.y = a.y;
                d.gx = b.gx;
                d.gy = a.gy;
                d.cut = true;
                a.y = a.y - 8 * a.gy;
                k.insert(k.begin() + static_cast<std::ptrdiff_t>(i), d);
                ++i;
            } else if (l1 > 8) {
                b.gy = a.gy;
                b.cut = true;
                a.y = a.y - l2 * a.gy;
            } else if (l2 > 8) {
                a.gx = b.gx;
                a.cut = true;
                a.x = a.x + l1 * b.gx;
            }
        }
    }
    return k;
}

bool MovementSystem::has_router() const {
    return grid_ && !legacy_walk_ && grid_->fine_height() <= 256;
}

void MovementSystem::set_goals(std::size_t i, const Entity& e, const std::vector<WorldGoal>& goals,
                               bool cut) {
    State* s = state_for(i);
    if (!s || !s->directed) return;
    s->path.clear();
    s->lane = cut ? cut_world_goals(e.fine_col, e.fine_row,
                                    cut_corners(e.fine_col * 96 + e.sub_x,
                                                e.fine_row * 96 + e.sub_y, goals))
                  : cut_world_goals(e.fine_col, e.fine_row, goals);
    s->lane_at = 0;
    s->lane_stop_x = s->lane_stop_y = -1;
    // Case 2 (0x5D2740) follows the signed goals, including the
    // connector inside a door. Streets retain the existing gate slide.
    s->lane_indoor = !s->lane.empty();
    s->plan_src = 1;
    if (s->lane.empty()) {
        s->directed = false;
        s->done = true;
        s->arrived = e.fine_col == s->dest_col && e.fine_row == s->dest_row;
    }
}

void MovementSystem::set_lane(std::size_t entity_index, const std::vector<LaneGoal>& goals) {
    if (State* s = state_for(entity_index)) {
        s->lane = goals;
        s->lane_at = 0;
        s->lane_stop_x = s->lane_stop_y = -1;
        s->lane_indoor = false;
    }
}

std::vector<MovementSystem::LaneGoal> MovementSystem::lane_of(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? s->lane : std::vector<LaneGoal>{};
}

namespace {
// A lane holds goals across cells (MovementSystem::lane_far).
bool far_lane(const std::vector<MovementSystem::LaneGoal>& lane) {
    for (const MovementSystem::LaneGoal& g : lane)
        if (g.dc != 0 || g.dr != 0 || g.pass) return true;
    return false;
}
}  // namespace

// 0x564060 from one street Pos6 to another, as goals in walk order: the same
// cell -> 0x565120; the same bank -> 0x563DB0 (0x564850's crawler, whose goals carry +4 = 0);
// across the river -> 0x5643A0's bridge point and two halves. PedRouter is that port,
// with hashed rolls for probes and stream draws for actual pushes. M4
// An end off its walkable quadrant is snapped by 0x608140 towards the other end,
// a near pair with a clear box (0x60C3C0) takes one 0x565120, and the connector legs come back
// flagged (+4 bit 0 = WorldGoal::flag), as 0x565F00 / 0x562990 read them.
bool MovementSystem::route_goals(std::size_t entity_index, int fc, int fr, int fsx, int fsy,
                                 int tc, int tr, int tsx, int tsy, std::uint8_t repath,
                                 std::vector<WorldGoal>& out, const RouteArms* arms,
                                 IRng* arm_rng, bool push) const {
    out.clear();
    if (!grid_ || legacy_walk_ || grid_->fine_height() > 256) return false;
    if (!cache_valid_) rebuild_walk_cache();
    // Carry r15 (0x564060, 056/00564060.txt): an end inside a building (0x4080C6 = 0x6064C0,
    // GetType 1..11) is replaced by a copy at the door scan's point outside it (0x4065F0 = 0x6071E0; none
    // found: the master 0x408AEE = 0x5C4610 and the scan again), start first, then the dest. With a
    // building end the near-pair shortcut (v18 / v19 set) never holds, so: the leg start ->
    // start copy (0x4041E7 flag 1, L124 when the copy moved), the route 0x5642C0 start copy -> dest copy
    // (L119, PedRouter; a same-cell pair is 0x565120's L), the leg dest copy -> dest (flag 1, L115). Each
    // is pushed at the head, so the walk runs them in that order. Equal points push one 0x565120 and are
    // the caller's.
    // REDUCTIONS (named): a failed scan leaves the copy on the master's cell as retail's does but its
    // rand draws are the scan's own (CivilianDirector::door_exit: start side, travel-axis sub); the return
    // is whether any goal came out (retail's v7 is the AND of the scans, 0x4041E7 and 0x5642C0 results,
    // which the callers' goals do not read). A probe uses the salted hashes, an actual push draws.
    if (arms && arm_rng && !(fc == tc && fr == tr && fsx == tsx && fsy == tsy)) {
        const auto built = [&](int c, int r) {
            if (c < 0 || r < 0 || c >= static_cast<int>(grid_->fine_width()) ||
                r >= static_cast<int>(grid_->fine_height()))
                return false;
            const Cell* cl = grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            return cl && cl->type >= 1 && cl->type <= 11;
        };
        const bool sb = built(fc, fr), db = built(tc, tr);
        if (sb || db) {
            int c0 = fc, r0 = fr, x0 = fsx, y0 = fsy;   // the start copy (v14)
            int c1 = tc, r1 = tr, x1 = tsx, y1 = tsy;   // the dest copy (v12)
            const auto scan = [&](int& c, int& r, int& sx, int& sy) {
                int oc = 0, orow = 0, osx = 0, osy = 0;
                if (arms->door_exit(c, r, *arm_rng, oc, orow, osx, osy)) {
                    c = oc;
                    r = orow;
                    sx = osx;
                    sy = osy;
                } else {
                    arms->resolve_master(c, r);   // the copy takes the resolved cell
                }
            };
            if (sb) scan(c0, r0, x0, y0);
            if (db) scan(c1, r1, x1, y1);
            const bool smoved = c0 != fc || r0 != fr || x0 != fsx || y0 != fsy;
            const bool dmoved = c1 != tc || r1 != tr || x1 != tsx || y1 != tsy;
            std::vector<WorldGoal> g;
            if (smoved) {
                g = leg_goals(fc, fr, fsx, fsy, c0, r0, x0, y0);
                for (WorldGoal& w : g) w.flag = true;
                out.insert(out.end(), g.begin(), g.end());
            }
            if (!(c0 == c1 && r0 == r1 && x0 == x1 && y0 == y1)) {
                std::vector<WorldGoal> m;
                const std::uint32_t salt =
                    (seed_store_ ? seed_store_->seed_index(entity_index)
                                 : static_cast<std::uint32_t>(entity_index)) *
                        2654435761u ^
                    repath;
                PedRouter pr(*grid_, river_, salt);
                if (push) pr.drawing(arm_rng);
                // 0x563DB0 L94,140-143 ignores the crawler status. Keep
                // the stack between both connectors (0x564060).
                const bool complete =
                    pr.route(PedPos{c0, r0, x0, y0}, PedPos{c1, r1, x1, y1}, kPavementOnly);
                if (!(fix_original_bugs_ && !complete && way_round(c0, r0, x0, y0, c1, r1, x1, y1, m)))
                    for (auto it = pr.goals().rbegin(); it != pr.goals().rend(); ++it)
                        m.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, it->flag});
                out.insert(out.end(), m.begin(), m.end());
            }
            if (dmoved) {
                g = leg_goals(c1, r1, x1, y1, tc, tr, tsx, tsy);
                for (WorldGoal& w : g) w.flag = true;
                out.insert(out.end(), g.begin(), g.end());
            }
            return !out.empty();
        }
    }
    const std::uint32_t salt =
        (seed_store_ ? seed_store_->seed_index(entity_index)
                     : static_cast<std::uint32_t>(entity_index)) *
            2654435761u ^
        repath;
    PedRouter r(*grid_, river_, salt);
    if (push) r.drawing(arm_rng);
    // . A failed 0x564850 can leave a nonempty stack. 0x563DB0
    // returns 1 and 0x5D2740 L461,587,614-627 executes its actual head.
    const bool complete = r.route(PedPos{fc, fr, fsx, fsy}, PedPos{tc, tr, tsx, tsy}, kPavementOnly);
    // With the fix he takes the way round. A place that no way leads to keeps the original's jump: a walk
    // refused would leave him stuck where he is.
    if (fix_original_bugs_ && !complete && way_round(fc, fr, fsx, fsy, tc, tr, tsx, tsy, out)) return true;
    for (auto it = r.goals().rbegin(); it != r.goals().rend(); ++it)
        out.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, it->flag});
    return !out.empty();
}

bool MovementSystem::way_round(int fc, int fr, int fsx, int fsy, int tc, int tr, int tsx, int tsy,
                               std::vector<WorldGoal>& out) const {
    const std::vector<std::uint32_t> cells = find_path(fc, fr, tc, tr);   // the last entry is the first step
    if (cells.empty()) return false;
    struct Run {
        int dx, dy, c0, r0, c, r, lane;   // straight on from (c0, r0) to (c, r), `lane` px across the cells
    };
    std::vector<Run> runs;
    int c = fc, r = fr;
    for (auto it = cells.rbegin(); it != cells.rend(); ++it) {
        const int nc = static_cast<int>(*it & 0xFFFF), nr = static_cast<int>(*it >> 16);
        if (runs.empty() || runs.back().dx != nc - c || runs.back().dy != nr - r)
            runs.push_back({nc - c, nr - r, c, r, c, r, 48});
        runs.back().c = c = nc;
        runs.back().r = r = nr;
    }
    const auto open = [this](const Run& k, int lane) {
        for (int x = k.c0, y = k.r0;; x += k.dx, y += k.dy) {
            for (const int along : {24, 72})
                if (!street_quadrant(x, y, k.dx ? along : lane, k.dx ? lane : along)) return false;
            if (x == k.c && y == k.r) return true;
        }
    };
    for (Run& k : runs) k.lane = open(k, 24) ? 24 : open(k, 72) ? 72 : 48;
    int x = fc * 96 + fsx, y = fr * 96 + fsy;
    const auto to_x = [&](int v) {
        if (v != x) out.push_back({v, y, v > x ? 1 : -1, 0});
        x = v;
    };
    const auto to_y = [&](int v) {
        if (v != y) out.push_back({x, v, 0, v > y ? 1 : -1});
        y = v;
    };
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const Run& k = runs[i];
        const Run* next = i + 1 < runs.size() ? &runs[i + 1] : nullptr;
        if (k.dx) {
            to_y(k.r * 96 + k.lane);
            to_x(k.c * 96 + (next ? next->lane : tsx));
        } else {
            to_x(k.c * 96 + k.lane);
            to_y(k.r * 96 + (next ? next->lane : tsy));
        }
    }
    to_x(tc * 96 + tsx);
    to_y(tr * 96 + tsy);
    return true;
}

bool MovementSystem::snap_toward(std::size_t entity_index, int& col, int& row, int& sx, int& sy,
                                 int ocol, int orow, int osx, int osy) const {
    if (!grid_) return false;
    const std::uint32_t salt =
        (seed_store_ ? seed_store_->seed_index(entity_index)
                     : static_cast<std::uint32_t>(entity_index)) *
        2654435761u;
    PedRouter r(*grid_, river_, salt);
    PedPos p{col, row, sx, sy};
    r.snap(p, PedPos{ocol, orow, osx, osy});
    col = p.x;
    row = p.y;
    sx = p.sx;
    sy = p.sy;
    return true;
}

// 0x747F90 -> 0x565F00 for a post man off the squad's first goal's cell. The
// prefix 0x565E40 pushes is 0x564060(his Pos6, that goal's Pos6, its speed, 0): across cells
// that is 0x5642C0's route (route_goals); 0x562990 rolls its unflagged goals and the squad's
// goals after them (lane_chain), 0x565F00 re-makes the flagged connector legs by 0x565120 from
// the point before them (M4, PedRouter::leg in world px), and 0x563670 merges and cuts the lot.
// The mover walks a goal per cell: a goal along one axis through several cells is cut into pass
// goals (the cells crossed) and the goal's end in the last cell.
bool MovementSystem::lane_far(std::size_t entity_index, int col, int row, int sx, int sy,
                              const std::vector<WorldGoal>& squad, IRng& rng,
                              std::vector<LaneGoal>& out, const RouteArms* arms, bool push) const {
    out.clear();
    if (squad.empty() || !grid_) return false;
    const WorldGoal& f = squad.front();
    std::vector<WorldGoal> l;
    // 0x565F00 re-roots the list at this member. An empty approach
    // still refuses the copy. A surviving goal is an actual approach.
    if ((col != f.x / 96 || row != f.y / 96 || sx != f.x % 96 || sy != f.y % 96) &&
        !route_goals(entity_index, col, row, sx, sy, f.x / 96, f.y / 96, f.x % 96, f.y % 96, 0,
                     l, arms, &rng, push))
        return false;
    l.insert(l.end(), squad.begin(), squad.end());
    const int mx = col * 96 + sx, my = row * 96 + sy;
    const auto quad = [this](int x, int y) {
        return x >= 0 && y >= 0 && street_quadrant(x / 96, y / 96, x % 96, y % 96);
    };
    // M4 (0x565F00): 0x565120(the point before, the goal's end, its speed, 1) in world px.
    const PedRouter legs(*grid_, river_, 0u);
    const auto leg = [&legs](int px, int py, int x, int y) {
        std::vector<WorldGoal> s;
        if (px < 0 || py < 0 || x < 0 || y < 0) return s;
        const PedPos from{px / 96, py / 96, px % 96, py % 96};
        const PedPos to{x / 96, y / 96, x % 96, y % 96};
        const std::vector<PedGoal> p = legs.leg(from, to, true);
        for (auto it = p.rbegin(); it != p.rend(); ++it)
            s.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, true});
        return s;
    };
    const std::vector<WorldGoal> k = lane_chain(mx, my, std::move(l), rng, quad, leg);
    out = cut_world_goals(col, row, k);
    return !out.empty();
}

// 0x5DF4C0: 0x407068 pushes onto the child list before the
// +0xCC reset. Keep that uncut list for every member. A refused route
// (0x5642C0) is a supported push that made no goals.
bool MovementSystem::pushed_goals(std::size_t i, const Entity& e, IRng& rng,
                                  const RouteArms* arms, std::vector<WorldGoal>& out) const {
    const State* s = state_for(i);
    if (!has_router() || !s || !s->directed || !e.on_map()) return false;
    route_goals(i, e.fine_col, e.fine_row, e.sub_x, e.sub_y, s->dest_col, s->dest_row,
                s->dest_sx >= 0 ? s->dest_sx : 48, s->dest_sy >= 0 ? s->dest_sy : 48,
                1, out, arms, &rng, true);
    return true;
}

// 0x4C5550 0x582060 and 0x744930: re-root at this
// man's Pos6 via 0x565F00. His last rolled point can differ from the head's.
bool MovementSystem::copy_goals(std::size_t i, const Entity& e, IRng& rng,
                                const RouteArms* arms, const std::vector<WorldGoal>& goals,
                                bool run) {
    if (!has_router() || !e.on_map()) return false;
    std::vector<LaneGoal> lane;
    if (!lane_far(i, e.fine_col, e.fine_row, e.sub_x, e.sub_y, goals, rng, lane, arms, true)) {
        cancel_goto(i);
        return false;
    }
    int col = e.fine_col, row = e.fine_row;
    for (const auto& leg : lane) {
        col += leg.dc;
        row += leg.dr;
    }
    ensure_agent(i);
    if (!order_goto(i, col, row)) return false;
    set_dest_sub(i, lane.back().sx, lane.back().sy);
    set_run(i, run);
    State* s = state_for(i);
    s->lane = std::move(lane);
    s->lane_indoor = true;
    return true;
}

// The cut of lane_far, shared by the indoor legs.
std::vector<MovementSystem::LaneGoal> MovementSystem::cut_world_goals(
    int col, int row, const std::vector<WorldGoal>& k) {
    std::vector<LaneGoal> out;
    const auto sgn = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    int ccol = col, crow = row;
    for (const WorldGoal& g : k) {
        const int ecol = g.x / 96, erow = g.y / 96;
        LaneGoal p;
        p.sx = static_cast<std::int8_t>(g.x % 96);
        p.sy = static_cast<std::int8_t>(g.y % 96);
        p.gx = static_cast<std::int8_t>(g.gx);
        p.gy = static_cast<std::int8_t>(g.gy);
        p.pass = true;
        // . A stranded Walk can start several cells off the axis
        // on which it moves. Keep the offset in v87 unit deltas. These
        // perpendicular entries are consumed together on the first step.
        if (g.gx && !g.gy) {
            while (crow != erow) {
                p.dr = static_cast<std::int8_t>(sgn(erow - crow));
                out.push_back(p);
                crow += p.dr;
            }
        } else if (g.gy && !g.gx) {
            while (ccol != ecol) {
                p.dc = static_cast<std::int8_t>(sgn(ecol - ccol));
                out.push_back(p);
                ccol += p.dc;
            }
        }
        while (g.gy == 0 && std::abs(ecol - ccol) > 1) {
            p.dc = static_cast<std::int8_t>(sgn(ecol - ccol));
            p.dr = 0;
            out.push_back(p);
            ccol += p.dc;
        }
        while (g.gx == 0 && std::abs(erow - crow) > 1) {
            p.dc = 0;
            p.dr = static_cast<std::int8_t>(sgn(erow - crow));
            out.push_back(p);
            crow += p.dr;
        }
        p.pass = false;
        p.cut = g.cut;
        p.flag = g.flag;
        p.dc = static_cast<std::int8_t>(std::clamp(ecol - ccol, -1, 1));
        p.dr = static_cast<std::int8_t>(std::clamp(erow - crow, -1, 1));
        out.push_back(p);
        ccol = ecol;
        crow = erow;
    }
    return out;
}

bool MovementSystem::order_board_walk(std::size_t index, const Entity& p, int col, int row,
                                       int sx, int sy, bool mark) {
    if (!order_goto(index, col, row)) return false;
    set_dest_sub(index, sx, sy);
    // The original puts goal 10 under the walk and ORs bit 0 into its predecessor
    // (0x4C5940,128-149). A goal-less walk has no predecessor to mark.
    // REDUCTION: keep the mover's ordinary building-exit and failed-router paths,
    // and never truncate a walk to fit the per-cell lane's byte cursor.
    if (door_start(p.fine_col, p.fine_row)) return true;
    std::vector<WorldGoal> goals;
    if (!route_goals(index, p.fine_col, p.fine_row, p.sub_x, p.sub_y, col, row, sx, sy,
                     1, goals) || goals.empty())
        return true;
    if (mark) goals.back().flag = true;
    auto lane = cut_world_goals(p.fine_col, p.fine_row, goals);
    if (lane.size() > 255) return true;
    set_lane(index, lane);
    return true;
}

std::vector<MovementSystem::WorldGoal> MovementSystem::board_walk_goals(std::size_t index) const {
    std::vector<WorldGoal> out;
    const State* s = state_for(index);
    if (!s || !s->directed || s->lane.empty() || s->exiting) return out;
    // dc/dr are from the previous leg. Recover absolute ends backwards from
    // the destination, even if the walker is in the middle of a pass cell.
    int c = s->dest_col, r = s->dest_row;
    std::size_t first = s->lane_at;
    if (first && s->mode == Mode::Walk) --first;
    for (std::size_t i = s->lane.size(); i > first; --i) {
        const auto& g = s->lane[i - 1];
        if (!g.pass)
            out.push_back({c * 96 + g.sx, r * 96 + g.sy, g.gx, g.gy, g.cut, g.flag});
        c -= g.dc;
        r -= g.dr;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void MovementSystem::set_dest_sub(std::size_t entity_index, int sub_x, int sub_y) {
    if (State* s = state_for(entity_index)) {
        s->dest_sx = static_cast<std::int8_t>(sub_x);
        s->dest_sy = static_cast<std::int8_t>(sub_y);
    }
}

void MovementSystem::set_point_walk(std::size_t entity_index, bool on) {
    if (State* s = state_for(entity_index)) s->point_walk = on;
}

void MovementSystem::set_run(std::size_t entity_index, bool run) {
    if (State* s = state_for(entity_index)) s->run = run;
}
bool MovementSystem::running(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s != nullptr && s->run;
}
std::uint8_t MovementSystem::zone_of_agent(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? s->zone : 0xFF;
}
bool MovementSystem::zone_running(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s != nullptr && s->zone_run;
}

bool MovementSystem::goto_done(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? s->done : true;   // no agent = nothing will ever move: done
}
bool MovementSystem::goto_arrived(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? (s->done && s->arrived) : false;
}
std::string MovementSystem::debug_indoor_leg(std::size_t i) const {
    const State* s = state_for(i);
    if (!s) return "none";
    std::string out;
    for (const int v : {static_cast<int>(s->lane_indoor), static_cast<int>(s->exiting),
                        static_cast<int>(s->in_col), static_cast<int>(s->in_row),
                        static_cast<int>(s->in_sx), static_cast<int>(s->in_sy),
                        static_cast<int>(s->mode), static_cast<int>(s->directed),
                        // everything else a load has to bring back
                        static_cast<int>(s->done), static_cast<int>(s->arrived), static_cast<int>(s->controlled),
                        static_cast<int>(s->pinned), static_cast<int>(s->private_stream), static_cast<int>(s->held_now),
                        static_cast<int>(s->repath), static_cast<int>(s->plan_wait), static_cast<int>(s->run),
                        static_cast<int>(s->zone), static_cast<int>(s->zone_run), static_cast<int>(s->leg_stop),
                        static_cast<int>(s->dest_sx), static_cast<int>(s->dest_sy), static_cast<int>(s->lane_x),
                        static_cast<int>(s->lane_y), static_cast<int>(s->lane_at), static_cast<int>(s->lane.size()),
                        static_cast<int>(s->lane_stop_x), static_cast<int>(s->lane_stop_y), static_cast<int>(s->act_hold),
                        static_cast<int>(s->act_gate), static_cast<int>(s->vt80_clear), static_cast<int>(s->path.size()),
                        s->idle_ticks, s->dx, s->dy, s->frame_accum, static_cast<int>(s->target_col),
                        static_cast<int>(s->target_row), static_cast<int>(s->dest_col), static_cast<int>(s->dest_row)})
        out += (out.empty() ? "" : " ") + std::to_string(v);
    return out;
}

std::uint8_t MovementSystem::plan_source(std::size_t entity_index) const {
    const State* st = state_for(entity_index);
    return st ? st->plan_src : 0;
}
MovementSystem::WalkProbe MovementSystem::walk_probe(std::size_t entity_index) const {
    WalkProbe p;
    const State* s = state_for(entity_index);
    if (!s) return p;
    p.has_agent = true;
    p.walking = s->mode == Mode::Walk;
    p.directed = s->directed;
    p.done = s->done;
    p.arrived = s->arrived;
    p.controlled = s->controlled;
    p.held = s->held_now;
    p.zone = s->zone;
    p.plan_src = s->plan_src;
    p.dest_col = s->dest_col;
    p.dest_row = s->dest_row;
    // The signed street route replaces the old per-cell path. Count
    // pending nodes for the patrol / stall probes, excluding the active
    // node and the unplanned set_lane copies (e.g. a post man's walk).
    p.path_len = static_cast<std::uint32_t>(s->path.size());
    if (s->lane_indoor && s->lane_at < s->lane.size())
        p.path_len += static_cast<std::uint32_t>(s->lane.size() - s->lane_at);
    p.idle_ticks = s->idle_ticks;
    p.indoor = s->lane_indoor && (s->exiting || building_cell(s->target_col, s->target_row) ||
                                    building_cell(s->dest_col, s->dest_row));
    // A 0x564060 departure can cross a non-pavement frontage
    // between the building and its first street tile. The whole list
    // was cut at once (0x5D25A0 L48), so look back through those nodes
    // up to the last street tile, instead of treating the route as
    // indoor until its final destination.
    if (s->lane_indoor && !p.indoor) {
        int c = s->target_col, r = s->target_row;
        for (std::size_t k = s->lane_at; k > 0; --k) {
            c -= s->lane[k - 1].dc;
            r -= s->lane[k - 1].dr;
            if (walkable(c, r)) break;
            if (building_cell(c, r)) {
                p.indoor = true;
                break;
            }
        }
    }
    p.plan_wait = s->plan_wait;
    p.drift_replans = s->drift_replans;
    return p;
}
bool MovementSystem::goto_active(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s && s->directed && !s->done;
}
void MovementSystem::cancel_goto(std::size_t entity_index) {
    if (State* s = state_for(entity_index)) {
        s->directed = false;
        s->done = false;
        s->arrived = false;
        s->lane.clear();   // The goals go with the walk
        s->lane_at = 0;
        s->lane_stop_x = s->lane_stop_y = -1;
        s->lane_indoor = false;
        s->exiting = false;
        s->in_col = s->in_row = 0xFFFF;
        s->in_sx = s->in_sy = 48;
    }
}

void MovementSystem::halt_walk(Entity& e, std::size_t entity_index, IRng& rng) {
    State* s = state_for(entity_index);
    if (s == nullptr || s->directed || s->mode != Mode::Walk) return;
    // A corpse keeps his death pose (tick never moves him again anyway).
    if (!e.alive) return;
    start_stand(e, *s, s->private_stream ? static_cast<IRng&>(press_rng_) : rng);
}

void MovementSystem::flee_ended(Entity& e, std::size_t entity_index, IRng& rng) {
    if (!e.alive) return;
    State* s = state_for(entity_index);
    if (s == nullptr) {
        stand_block(e, false, true);
        return;
    }
    if (s->directed) return;
    start_stand(e, *s, s->private_stream ? static_cast<IRng&>(press_rng_) : rng);
}

bool MovementSystem::crossing_held(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s != nullptr && s->held_now;
}

bool MovementSystem::walk_dir(std::size_t entity_index, int& dx, int& dy) const {
    const State* s = state_for(entity_index);
    if (s == nullptr || s->mode != Mode::Walk) return false;
    dx = s->dx;
    dy = s->dy;
    return true;
}

// Resolve a door for the start of a directed route.
// S39: 0x564060's door scan (0x6071E0, then the master 0x5C4610 and the scan again) finds a
// door for a start inside a building at (fc, fr). The scan's own draws only order the sides,
// so whether one is found reads the sides without them (CivilianDirector::has_door).
bool MovementSystem::door_start(int fc, int fr) const {
    // The start arm's test is 0x6064C0 (a building), not a failed walkable().
    if (!door_finder_ || !grid_ || !building_cell(fc, fr)) return false;
    if (door_finder_->has_door(fc, fr, *this)) return true;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    return c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF) &&
           door_finder_->has_door(c->master_col, c->master_row, *this);
}

// The next lane goal, each a leg on its sign bytes (both set: a diagonal), ending on
// its bytes (0x5D2740's Walk goal clamps each axis onto them) in the cell it names
// (dc / dr from his cell; a pass goal ends at the centre band); the last one ends the walk.
void MovementSystem::run_lane_goal(Entity& e, State& s) const {
    if (s.lane_at < s.lane.size()) {
        LaneGoal g = s.lane[s.lane_at++];
        int col = e.fine_col, row = e.fine_row;
        while (g.pass && s.lane_at < s.lane.size() &&
               ((g.gx && !g.gy && g.dr) || (g.gy && !g.gx && g.dc))) {
            col += g.dc;
            row += g.dr;
            g = s.lane[s.lane_at++];
        }
        start_walk(e, s, g.gx, g.gy);
        s.leg_stop = 0;
        s.lane_stop_x = g.gx != 0 && !g.pass ? g.sx : -1;
        s.lane_stop_y = g.gy != 0 && !g.pass ? g.sy : -1;
        // 0x5D2740: the cross axis belongs to this goal,
        // even when an earlier turn or a sidestep left us off its lane.
        s.lane_x = g.gx != 0 ? static_cast<std::int8_t>(-1) : g.sx;
        s.lane_y = g.gy != 0 ? static_cast<std::int8_t>(-1) : g.sy;
        s.target_col = static_cast<std::uint16_t>(col + g.dc);
        s.target_row = static_cast<std::uint16_t>(row + g.dr);
        s.path.clear();
        return;
    }
    s.lane.clear();
    s.lane_at = 0;
    s.lane_stop_x = s.lane_stop_y = -1;
    s.lane_indoor = false;
    if (s.exiting) {
        // 0x564060's start arm walked him out to the door point; the
        // route from there is the next goal (planned on his next update).
        s.exiting = false;
        s.path.clear();
        return;
    }
    if (s.in_col != 0xFFFF && enter_after_door(e, s)) return;
    s.directed = false;
    s.done = true;
    s.arrived = e.fine_col == s.dest_col && e.fine_row == s.dest_row;
}

// (lane gaps1to1 r4): 0x565120 (056/00565120.txt) from his Pos6 to the
// target Pos6 in world px (PedRouter::leg: `to` in a building walks |dy| > |dx| first), cut into
// the mover's per-cell lane goals. Retail's Walk goal (0x5D2740 case 2) steps along its sign
// bytes with no cell test, so the leg crosses the building's edge: lane_indoor lifts the
// recode's walkable / fence tests for it.
bool MovementSystem::indoor_leg(Entity& e, State& s, int tc, int tr, int tsx, int tsy,
                                bool flag) const {
    std::vector<WorldGoal> k;
    if (grid_ && !legacy_walk_ && grid_->fine_height() <= 256) {
        if (!cache_valid_) rebuild_walk_cache();
        const PedRouter r(*grid_, river_, 0);
        const std::vector<PedGoal> g =
            r.leg(PedPos{e.fine_col, e.fine_row, e.sub_x, e.sub_y}, PedPos{tc, tr, tsx, tsy}, flag);
        for (auto it = g.rbegin(); it != g.rend(); ++it)
            k.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, flag});
    } else {
        k = leg_goals(e.fine_col, e.fine_row, e.sub_x, e.sub_y, tc, tr, tsx, tsy);
    }
    std::vector<LaneGoal> lane = cut_world_goals(e.fine_col, e.fine_row, k);
    if (lane.empty()) return false;
    // A goal inside the start cell carries no cell step; mark the lane far so it runs from
    // where he stands, ahead of the arrival tests.
    s.lane = std::move(lane);
    s.lane_at = 0;
    s.lane_indoor = true;
    s.path.clear();
    run_lane_goal(e, s);
    return true;
}

// 0x564060 (056/00564060.txt) for a destination inside a building (0x4080C6 = 0x6064C0
// true, v19): its door point v12 is the route's end and 0x4041E7 = 0x565120(v12, a4, a5, 1) the
// last goal, pushed first: from the door onto the destination's own Pos6 in the built cell.
bool MovementSystem::enter_after_door(Entity& e, State& s) const {
    if (s.in_col == 0xFFFF) return false;
    const int tc = s.in_col, tr = s.in_row, tsx = s.in_sx, tsy = s.in_sy;
    s.in_col = s.in_row = 0xFFFF;
    s.in_sx = s.in_sy = 48;
    s.dest_col = static_cast<std::uint16_t>(tc);
    s.dest_row = static_cast<std::uint16_t>(tr);
    s.dest_sx = static_cast<std::int8_t>(tsx);
    s.dest_sy = static_cast<std::int8_t>(tsy);
    return indoor_leg(e, s, tc, tr, tsx, tsy, true);
}

bool MovementSystem::walk_onto(std::size_t entity_index, int col, int row, int sx, int sy) {
    if (!order_goto(entity_index, col, row)) return false;
    set_dest_sub(entity_index, sx, sy);
    // The leg is built from where he stands at his next update (pick_directed_step: the
    // destination is the indoor point itself).
    State* s = state_for(entity_index);
    s->in_col = static_cast<std::uint16_t>(col);
    s->in_row = static_cast<std::uint16_t>(row);
    s->in_sx = static_cast<std::int8_t>(sx);
    s->in_sy = static_cast<std::int8_t>(sy);
    return true;
}

bool MovementSystem::walk_out_to(Entity& e, std::size_t entity_index, int col, int row, int sx,
                                 int sy) {
    State* s = state_for(entity_index);
    if (!s) return false;
    if (e.fine_col == col && e.fine_row == row) return false;   // on the door point: no goal
    if (!indoor_leg(e, *s, col, row, sx, sy, true)) return false;
    s->exiting = true;
    return true;
}

void MovementSystem::pick_directed_step(Entity& e, State& s, IRng& rng) const {
    // A post man's copy across cells (lane_far) runs from wherever he stands;
    // he walks retail's goals, not a planned path.
    if (!s.lane.empty() && (s.lane_indoor || far_lane(s.lane))) {
        run_lane_goal(e, s);
        return;
    }
    // walk_onto's 0x565120, built from where he stands.
    if (s.in_col != 0xFFFF && s.dest_col == s.in_col && s.dest_row == s.in_row) {
        if (!enter_after_door(e, s)) {
            s.directed = false;
            s.done = true;
            s.arrived = true;
        }
        return;
    }
    if (e.fine_col == s.dest_col && e.fine_row == s.dest_row) {
        // 0x564060: the same-cell arm pushes 0x565120
        // against the full destination, irrespective of person class.
        // A walk with in-cell goals (set_lane: a post
        // man's 0x565F00 copy, his head's 0x565120 route) runs them in order, each a leg on
        // its sign bytes (both set: a diagonal), ending on its bytes (0x5D2740's Walk goal
        // clamps each axis onto them); the last one ends the walk.
        if (!s.lane.empty()) {
            run_lane_goal(e, s);
            return;
        }
        if (s.dest_sx >= 0 && s.dest_sy >= 0 &&
            (e.sub_x != s.dest_sx || e.sub_y != s.dest_sy) && s.repath < 8) {
            ++s.repath;   // GUARD (not retail): eight installs that never reach the bytes end the walk
            s.lane = lane_route_cell(e.fine_col, e.fine_row, e.sub_x, e.sub_y, s.dest_sx,
                                     s.dest_sy);
            s.lane_at = 0;
            s.lane_stop_x = s.lane_stop_y = -1;
            if (!s.lane.empty()) {
                run_lane_goal(e, s);
                return;
            }
        }
        s.directed = false;
        s.done = true;
        s.arrived = true;
        return;
    }
    if (s.path.empty()) {
        if (s.repath >= 8) {           // consecutive failed plans only
            s.directed = false;
            s.done = true;
            s.arrived = false;         // unreachable / repeatedly blocked
            return;
        }
        // Per-tick plan budget spent: stay put and retry next tick (keeps the
        // sim tick cost flat at fast-forward instead of scaling with the
        // replan rate; no repath charge — this is deferral, not failure).
        // Retail has no such budget. The budget goes in agent
        // order, and police agents are made last (ensure_agent at the first
        // order), so at speed 4 every officer's next leg waited for a tick the
        // civilians left spare: 36 patrols stood a mean 15,945 ticks. Police
        // plan outside it. Everyone else keeps it: lifting it for all moves the
        // AI's first 100 blocks from week 3-4 to week 1-2 (retail 4).
        // Gang persons keep the budget. The stall that
        // once exempted them was the drift rule's needless re-plans
        // with that fixed the demand is ~5.5 plans a tick against 24.
        const bool budgeted = !(e.raw_tag >= 17 && e.raw_tag <= 20);
        if (budgeted && plan_budget_ <= 0) {
            if (s.plan_wait < 0xFFFF) ++s.plan_wait;
            return;
        }
        s.plan_wait = 0;
        ++s.repath;
        if (budgeted) --plan_budget_;
        // S39: a walk that starts inside a building starts from its door.
        // The route entry 0x564060 (from 0x407068) copies the start Pos6 and, when
        // 0x6064C0 reads it inside a building, runs the door scan 0x6071E0 on the copy
        // (@0x5640E4; none found, the master 0x5C4610 and the scan again @0x564130). It
        // routes from that door point, and the start-to-door leg is the indoor walk
        // 0x565120. g3's HQ (82,67) is a type-2 premises at a block centre: the scan jumps
        // to its link words (+0x56 / +0x58), the front tile (81,67), whose west door opens
        // onto (80,67): C18.2's 24 of 24 departures
        // from (81,67) straight onto (80,67). The recode found the first walkable cell of
        // the radius-2 ring below, (80,65). (lane gaps1to1 r4): the
        // start-to-door leg is walked (0x4041E7 = 0x565120(a3, &v14, a5, 1), L74, the last
        // push, so the first goal), not a set-down at the door point; the route is planned
        // from the door once that leg ends (State::exiting).
        if (door_finder_ && building_cell(e.fine_col, e.fine_row)) {   // 0x6064C0
            CivilianDirector::DoorPoint door;
            // None found -> 0x5C4610 on every cell and the scan again.
            const bool found =
                door_finder_->door_exit_5c4610(e.fine_col, e.fine_row, *this, rng, door);
            if (found && walkable(door.col, door.row)) {
                // (On the door point already: no goal, the route runs from here.)
                if (indoor_leg(e, s, door.col, door.row, door.sub_x, door.sub_y, true)) {
                    s.exiting = true;
                    return;
                }
            }
        }
        // S39: the destination arm of 0x564060 (@0x564159 onward): when 0x6064C0 reads the
        // destination copy inside a building, the same door scan 0x6071E0 (none found: the
        // master 0x5C4610 and the scan again) moves it to that building's door point, and the
        // walk ends there (the door-to-dest leg is indoors, 0x565120). So a walk from inside
        // a building to the same building is door to door. The order system hands a built
        // destination through when MovementSystem::door_start finds its door; one with none
        // still goes to its ring anchor. (lane gaps1to1 r4): the route
        // ends on the door point's Pos6 (v12) and the leg from there onto the destination's
        // own Pos6 is walked (enter_after_door: 0x4041E7 = 0x565120(&v12, a4, a5, 1), L72),
        // so the man ends ON the built cell. A destination with no door found keeps its cell.
        if (door_finder_ && building_cell(s.dest_col, s.dest_row)) {   // 0x6064C0
            CivilianDirector::DoorPoint door;
            const bool found =
                door_finder_->door_exit_5c4610(s.dest_col, s.dest_row, *this, rng, door);
            if (found && walkable(door.col, door.row)) {
                s.in_col = s.dest_col;
                s.in_row = s.dest_row;
                s.in_sx = static_cast<std::int8_t>(s.dest_sx >= 0 ? s.dest_sx : 48);
                s.in_sy = static_cast<std::int8_t>(s.dest_sy >= 0 ? s.dest_sy : 48);
                s.dest_col = static_cast<std::uint16_t>(door.col);
                s.dest_row = static_cast<std::uint16_t>(door.row);
                s.dest_sx = static_cast<std::int8_t>(door.sub_x);
                s.dest_sy = static_cast<std::int8_t>(door.sub_y);
            }
        }
        if (e.fine_col == s.dest_col && e.fine_row == s.dest_row) {
            if (enter_after_door(e, s)) return;
            s.directed = false;
            s.done = true;
            s.arrived = true;
            return;
        }
        // 0x564060 -> 0x5642C0 0x564850.
        // The order fails on an empty goal list. There is no second
        // planner, ring teleport, or rejection of a returned goal on the
        // recode's fence map. Ordinary Walk lists have no 0x563670 pass.
        if (has_router() && ped_lanes_) {
            std::vector<WorldGoal> goals;
            IRng* stream = s.private_stream ? static_cast<IRng*>(const_cast<Msvc1998Rng*>(&press_rng_)) : &rng;
            s.plan_src = 1;
            if (route_goals(s.entity_index, e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                            s.dest_col, s.dest_row, s.dest_sx < 0 ? 48 : s.dest_sx,
                            s.dest_sy < 0 ? 48 : s.dest_sy, s.repath, goals, nullptr, stream, true)) {
                s.lane = cut_world_goals(e.fine_col, e.fine_row, goals);
                s.lane_at = 0;
                s.lane_indoor = true;   // case 2 steps its own signs across cell edges
                run_lane_goal(e, s);
            } else {
                s.directed = false;
                s.done = true;
                s.arrived = false;
            }
            return;
        }
        // Legacy walkability and earlier diagnostic only.
        s.path = ped_path(e, s,
                          (seed_store_ ? seed_store_->seed_index(s.entity_index) : s.entity_index) *
                                  2654435761u ^
                              s.repath,
                          s.private_stream ? static_cast<IRng*>(const_cast<Msvc1998Rng*>(&press_rng_)) : &rng);
        s.lane_x = s.lane_y = -1;
        s.plan_src = 1;
        if (s.path.empty()) {
            s.plan_src = 2;
            s.path = find_path(e.fine_col, e.fine_row, s.dest_col, s.dest_row);
        }
        if (s.path.empty()) {
            s.plan_src = 3;
            // Enclosed pocket (walkable yard ringed by buildings): step out
            // through the radius-1..2 ring like a door anchor, then route.
            bool deferred = false;
            for (int radius = 1; radius <= 2 && s.path.empty() && !deferred;
                 ++radius) {
                for (int dy = -radius; dy <= radius && s.path.empty() && !deferred;
                     ++dy) {
                    for (int dx = -radius;
                         dx <= radius && s.path.empty() && !deferred; ++dx) {
                        const int m = std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
                        if (m != radius) continue;
                        const int nc = e.fine_col + dx, nr = e.fine_row + dy;
                        if (!walkable(nc, nr)) continue;
                        // The radius-1 hop is a doorway step, not a wall
                        // pass: an axis-adjacent exit must not jump a fully
                        // fenced edge (deeper hops model interior doors).
                        if (radius == 1 && (dx == 0 || dy == 0) &&
                            edge_blocked_bits(e.fine_col, e.fine_row, dx,
                                              dy) == 3)
                            continue;
                        // A ring cell that cannot reach the
                        // destination (the component map: no search runs)
                        // costs nothing. Each used to take a unit of the
                        // tick's budget before that test, so one walker with
                        // nowhere to go spent all 24 plans, every tick it
                        // was asked, and everybody behind it in agent order
                        // waited.
                        if (!(nc == s.dest_col && nr == s.dest_row) &&
                            !reachable(nc, nr, s.dest_col, s.dest_row))
                            continue;
                        if (budgeted && plan_budget_ <= 0) { deferred = true; break; }
                        if (budgeted) --plan_budget_;
                        std::vector<std::uint32_t> alt =
                            find_path(nc, nr, s.dest_col, s.dest_row);
                        if (alt.empty() &&
                            !(nc == s.dest_col && nr == s.dest_row))
                            continue;
                        e.fine_col = static_cast<std::uint16_t>(nc);
                        e.fine_row = static_cast<std::uint16_t>(nr);
                        e.sub_x = 48;
                        e.sub_y = 48;
                        s.path = std::move(alt);
                    }
                }
            }
            if (deferred && s.path.empty()) {
                if (s.plan_wait < 0xFFFF) ++s.plan_wait;
                // The scan was cut short by the budget, not by the
                // map: retry next tick, and the plan does not count as a
                // failed one (eight deferrals used to read "unreachable"
                // with no scan ever finished).
                if (s.repath > 0) --s.repath;
                return;
            }
            if (s.path.empty() &&
                !(e.fine_col == s.dest_col && e.fine_row == s.dest_row)) {
                s.directed = false;
                s.done = true;
                s.arrived = false;
                return;
            }
        }
    }
    if (s.path.empty()) {   // ring hop landed exactly on the destination
        if (enter_after_door(e, s)) return;
        s.directed = false;
        s.done = true;
        s.arrived = true;
        return;
    }
    // Consume nodes we already stand on (axis-blocked diagonals drift onto
    // the next planned cell); only a genuinely non-adjacent node desyncs.
    int dx = 0, dy = 0;
    int stop = -1;
    bool in_cell = false;
    while (!s.path.empty()) {
        const std::uint32_t next = s.path.back();
        const int nc = ped_node_col(next);
        const int nr = ped_node_row(next);
        dx = nc - static_cast<int>(e.fine_col);
        dy = nr - static_cast<int>(e.fine_row);
        stop = ped_node_sub(next);
        if (dx == 0 && dy == 0) {
            // A goal that ends inside this cell walks to its byte
            // (the corner a leg just reached carries the next leg's lane).
            if (stop >= 0) {
                const bool along_y = ped_node_axis(next) != 0;
                const int cur = along_y ? e.sub_y : e.sub_x;
                if (cur != stop) {
                    (along_y ? dy : dx) = sign(stop - cur);
                    in_cell = true;
                    break;
                }
                // CIVROW1: a goal already at its end pops (LABEL_646); GAP-MOVE-VT80: another
                // goal under it for a non-civilian's draw.
                s.path.pop_back();
                civ_vt80(e, s, rng, !s.path.empty());
                return;   // 0x5D2740 -> LABEL_646 exits this update
            }
            s.path.pop_back();
            continue;
        }
        break;
    }
    if (s.path.empty()) return;   // consumed to the end: arrival check next call
    if (dx < -1 || dx > 1 || dy < -1 || dy > 1) {
        s.path.clear();   // desynced from the plan; replan next tick
        return;
    }
    s.path.pop_back();
    s.repath = 0;         // progress resets the replan budget
    start_walk(e, s, dx, dy);
    s.leg_stop = static_cast<std::uint8_t>(stop + 1);
    if (stop >= 0) {
        if (s.dx != 0) s.lane_x = static_cast<std::int8_t>(stop);
        else s.lane_y = static_cast<std::int8_t>(stop);
    }
    if (in_cell) {
        s.target_col = e.fine_col;
        s.target_row = e.fine_row;
    }
}

void MovementSystem::bind(EntityStore& entities) {
    seed_store_ = &entities;
    states_.clear();
    auto& all = entities.all_mutable();
    agent_of_.assign(all.size(), -1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        // A press walker is bound indoors too: his org sends him out (source
        // 0xF9, ReporterPatrol). Everyone else indoors stays put.
        const bool press = e.source_section == 0xF9;
        if (!press && !walkable(e.fine_col, e.fine_row)) continue;
        State s;
        s.entity_index = static_cast<std::uint32_t>(i);
        s.controlled = press;
        s.private_stream = press;
        s.mode = Mode::Stand;
        s.idle_ticks = static_cast<int>((e.id * 37u) % 268u) + 30;  // staggered start
        agent_of_[i] = static_cast<std::int32_t>(states_.size());
        states_.push_back(s);
    }
}

void MovementSystem::step_agent(State& s, std::vector<Entity>& all, IRng& rng, int tick_scale) {
    const DrawScope draw_scope(s.entity_index, DrawSys::Walk);
    if (s.entity_index >= all.size()) return;
    s.held_now = false;
    s.act_gate = false;   // CIVACT: var_58 is per update (0x5D2740 L438)
    s.vt80_clear = false;   // CIVROW1: applied by the tail pass of the same update
    Entity& e = all[s.entity_index];
    if (!e.alive || e.custody) return;   // corpses hold their cell; jail is off-map
    if (e.aboard) return;   // riding hidden in a car (driving system)
    if (s.pinned) return;     // Goal 13 has him
    if (s.act_hold) return;   // CIVACT: the act goal (kind 14) is on top of his walk
    // Carry r12: goal 5's straight run is the order system's own step
    // (OrderSystem::flee_run_update); the mover holds him (no leg, no wander).
    if (e.flee_from1 != 0 && !e.flee_walk && !s.directed) return;

    if (s.mode == Mode::Stand) {
        // S18: a directed walker between two legs is a
        // walker, not a stander. The shuffle below is the recode's own
        // (df6f8315: retail's walk goal 0x5D2740 never moves a person
        // aside for a car, and its vehicle mover never brakes for one);
        // the recode's one-tick Stand between legs let it push a walker
        // across a cell edge every tick. Scene1's g2 lawyer (his week-0
        // chief bribe) and the civilians behind him, with a car held at
        // walking pace behind them on the kerb lane of (139,80), were
        // pushed into (139,81); the diagonal leg back to (138,80) was
        // axis-blocked at (138,81), only re-entered (139,80) off the
        // plan, and they stood again, all week. A walker now takes his
        // next node first.
        const bool was_directed = s.directed;
        if (was_directed) pick_directed_step(e, s, rng);
        if (was_directed) {
            if (s.mode == Mode::Stand) return;   // arrived / gave up / stalled
        } else if (s.controlled) {
            return;   // waits for its controller (director/orders)
        } else if (e.gang >= 0) {
            // Gang-affiliated persons never join the ambient idle
            // wander: retail made men hold their post between goals
            // (the 0x34 wander payloads + civilian errands are the
            // ONLY ambient walkers — 16_city_generation step 19,).
            // The idle shuffle detached whole
            // crews from their racket district week over week
            // Lieutenants drifted, weekly musters anchored
            // at the drift point, and the collection walks starved.
            return;
        } else if (e.raw_tag == 17 || e.raw_tag == 19 ||
                   e.raw_tag == 21 || e.raw_tag == 22) {
            // The constable, F.B.I. agent, judge and D.A. stand
            // on an empty goal stack - 0x516A70 0x425A90
            // push the kind-1 Stop, and 0x5D2740 gates the
            // wander brain on tag 16 (L451 / L462). No idle
            // countdown, no draw; they walk only when an order directs.
            return;
        } else {
            s.idle_ticks -= tick_scale;
            if (s.idle_ticks > 0) return;
            // Pick a random adjacent walkable cell (8-neighbourhood, like
            // the wander errands); re-idle when boxed in. Axis picks may
            // not start into a fully fenced edge (diagonals resolve
            // per-axis below and get the same gate there).
            const int dir = static_cast<int>(rng.next_u32() & 7u);
            static const int kDx[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
            static const int kDy[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
            const int dx = kDx[dir], dy = kDy[dir];
            if (walkable(e.fine_col + dx, e.fine_row + dy) &&
                !((dx == 0 || dy == 0) &&
                  edge_bits_raw(e.fine_col, e.fine_row, dx, dy) == 3)) {
                start_walk(e, s, dx, dy);
            } else {
                start_stand(e, s, rng);
                return;
            }
        }
    }

    // 0x5D2740 L587 compares the current Pos6 BEFORE the stride or
    // rand(0x287). Equal: pop, vt+0x80, return.
    // The arrived Walk and its stop bytes are already part of GOCS. A
    // pass cell inside one long goal has no stop and consumes no pop tick.
    if (s.directed && e.fine_col == s.target_col && e.fine_row == s.target_row) {
        const bool lane_end = (s.lane_stop_x >= 0 || s.lane_stop_y >= 0) &&
                              (s.lane_stop_x < 0 || e.sub_x == s.lane_stop_x) &&
                              (s.lane_stop_y < 0 || e.sub_y == s.lane_stop_y) &&
                              (s.lane_x < 0 || e.sub_x == s.lane_x) &&
                              (s.lane_y < 0 || e.sub_y == s.lane_y);
        const bool node_end = s.leg_stop && (s.dx ? e.sub_x : e.sub_y) == s.leg_stop - 1;
        if (lane_end || node_end) {
            s.mode = Mode::Stand;
            s.idle_ticks = 0;
            const bool remaining = s.lane_at < s.lane.size() || !s.path.empty() ||
                                   s.exiting || s.in_col != 0xFFFF;
            civ_vt80(e, s, rng, remaining);
            s.lane_stop_x = s.lane_stop_y = -1;
            s.leg_stop = 0;
            // 0x564060 pushed the indoor connector before the
            // route. At its final pop expose the connector (if any),
            // so the same-cell door check cannot finish the whole walk.
            if (s.lane_at == s.lane.size() && !s.lane.empty())
                run_lane_goal(e, s);   // no stride until the next update
            return;
        }
    }

    // --- Walk (spec §5.2/§5.3): stride-locked stepping ---
    const AnimFacingShape* sh = shape(e);
    const int n_frames = (sh && sh->n_frames > 0) ? sh->n_frames : 12;
    int stride = 2;   // PeopleSprites anim-0 stride bytes are all 2
    if (sh && e.frame < sh->strides.size())
        stride = sh->strides[e.frame];
    // A kerb-held walker carries the STAND pose (stride 0) while its
    // mode stays Walk; probe with the walk stride so the crossing
    // re-check runs every tick and the step resumes the moment the
    // road clears (the retail Stop goal re-checked after 16 ticks).
    // A directed run walks the Run row (goal speed byte 1).
    std::uint8_t walk_act = walk_action(e, s);
    if (e.action != walk_act && stride <= 0) stride = 2;

    int step_px = tick_scale * stride;
    // The flee goal (0x5D2740 case 5) moves 4 px a
    // person update, speed class 4 on 0x60AC10 / 0x60AC50, with no tickSpeed factor (the
    // Walk goal's step is tickSpeed x the stride byte) and no 1-in-32 jitter
    // draw (case 5 calls no 0x408D96). REDUCTION: the recode's flee is still a walk to a
    // point 11 cells away (start_flee), so the 4 px run along its legs, not on retail's
    // 0..255 heading from the threat (0x60A970).
    if (fleeing(e, s)) {
        step_px = kFleeStepPx;
    } else {
        IRng& jitter = s.private_stream ? static_cast<IRng&>(press_rng_) : rng;
        if ((jitter.next_u32() & 31u) == 0)   // 1-in-32 jitter (spec §5.2 :609)
            step_px += static_cast<int>(jitter.next_u32() % 3u) - 1;
    }
    if (step_px < 0) step_px = 0;
    // 0x5D2740 case 5: the flee's step runs no kerb scan and no footprint test;
    // only the walk goal (case 2) calls 0x405083 -> 0x5DC8C0. So a fleeing man never
    // waits on the cars' +0x2C claim counters (gaptraffic r15: the retail mover's claims held
    // the recode's flee at every street it crossed).
    const bool flee_step = fleeing(e, s);

    // Axis-sequential move with 96-px wrap (sub_609A00) and per-axis
    // walkability: a diagonal step may not cut through a built corner
    // cell (the original's next-cell picker only emits legal cells).
    // Cell-boundary crossings additionally respect the fence half-edge
    // masks: a fenced half blocks the crossing; when the OTHER half is
    // open (a gate), the step is spent sliding along the fence toward
    // the gate instead — walkers visibly funnel through gaps in the
    // fence line rather than clipping through the art.
    const int pcol = e.fine_col, prow = e.fine_row, px = e.sub_x, py = e.sub_y;
    int col = e.fine_col, row = e.fine_row;
    int x = e.sub_x, y = e.sub_y;
    // Crossing hold: a Hold-gated substep is NOT applied — the walker
    // waits at the boundary (kerb line) and re-probes next tick.
    bool held = false;
    bool deflected = false;   // A fence slide this tick
    // A lane goal's overshoot clamps onto the goal in world
    // position, cell included, before the step is tested. 0x5D2740 case 2 (005D2740.txt:
    // 609-620) adds the stride, re-reads the sign to the goal per axis (0x609B30 /
    // 0x609B70) and, when it no longer matches the goal's sign byte, sets that axis to the
    // goal's cell and byte. The recode clamped only inside the goal's cell, so a stride
    // (20 px at speed 4) that crossed the cell edge carried the walker past the goal into
    // the next cell, and the goals after it ran from the wrong cell.
    const auto lane_clamp = [&](int pos, int cell, int dir, int stop, int target) {
        if (!s.directed || stop < 0 || dir == 0) return pos;
        const int goal = target * 96 + stop, nw = cell * 96 + pos;
        return (dir > 0 ? nw >= goal : nw <= goal) ? goal - cell * 96 : pos;
    };
    // (STR-A1, 0x5D2740 @0x5D2BE3-@0x5D2C10): a routed leg's stop byte
    // is a goal's Pos6 too, so the stride that reaches or passes it clamps onto it (cell
    // and byte) before the cell-change / walkability / fence tests, at any speed. The
    // travel axis is x for a leg with dx, else y (the axis pick_directed_step wrote the
    // stop byte for). Without it a 16-20 px stride crossed the target cell's edge and
    // the step was dropped or the leg ended off-plan.
    // A 0x565120 leg across a building edge (lane_indoor) steps
    // with no cell test (0x5D2740 case 2 has none; the walkable / fence tests are the
    // recode's own, for routed legs).
    const bool indoor = s.directed && s.lane_indoor;
    // 0x564060 includes the door connectors. Their steps may
    // cross the building edge. Retain the existing street-furniture
    // fence guard between two street cells, including on signed lists.
    // REDUCTION: the gate slide is a recode presentation constraint.
    // It does not run a second route search.
    const auto edge = [&](int c, int r, int dx, int dy) -> std::uint8_t {
        if (indoor && (building_cell(c, r) || building_cell(c + dx, r + dy))) return 0;
        const auto mask = edge_bits_raw(c, r, dx, dy);
        // If there is no opening at all, the furniture plane cannot
        // provide a slide. A signed 0x5D2740 Walk follows the
        // pavement route across that boundary, with no secondary search.
        return indoor && mask == 3 ? 0 : mask;
    };
    const int stop_x = s.lane_stop_x >= 0 ? s.lane_stop_x
                       : (s.leg_stop && s.dx != 0 ? s.leg_stop - 1 : -1);
    const int stop_y = s.lane_stop_y >= 0 ? s.lane_stop_y
                       : (s.leg_stop && s.dy != 0 && s.dx == 0 ? s.leg_stop - 1 : -1);
    {
        int nx = lane_clamp(x + step_px * s.dx, col, s.dx, stop_x, s.target_col);
        int ncol = col;
        while (nx < 0) { nx += 96; --ncol; }
        while (nx >= 96) { nx -= 96; ++ncol; }
        if (ncol == col) {
            if (nx != x) {
                const StepGate g = flee_step ? StepGate::Clear : substep_gate(col, row, x, y, col, row,
                                                nx, y, s.dx, 0, s);
                if (g == StepGate::Clear) x = nx;
                else held = true;
            }
        } else if (indoor || walkable(ncol, row)) {
            const std::uint8_t eb = edge(col, row, sign(ncol - col), 0);
            const std::uint8_t half = (y < 48) ? 1 : 2;
            if ((eb & half) == 0) {
                const StepGate g = flee_step ? StepGate::Clear : substep_gate(col, row, x, y, ncol, row,
                                                nx, y, s.dx, 0, s);
                if (g == StepGate::Clear) {
                    x = nx;
                    col = ncol;
                } else {
                    held = true;
                }
            } else if ((eb & 3) != 3) {   // gate on the other half
                deflected = true;
                int ny = y + step_px * ((half == 1) ? 1 : -1);
                if (ny < 4) ny = 4;
                if (ny > 91) ny = 91;
                y = ny;
            }
        }
    }
    {
        int ny = lane_clamp(y + step_px * s.dy, row, s.dy, stop_y, s.target_row);
        int nrow = row;
        while (ny < 0) { ny += 96; --nrow; }
        while (ny >= 96) { ny -= 96; ++nrow; }
        if (nrow == row) {
            if (ny != y) {
                const StepGate g = flee_step ? StepGate::Clear : substep_gate(col, row, x, y, col, row,
                                                x, ny, 0, s.dy, s);
                if (g == StepGate::Clear) y = ny;
                else held = true;
            }
        } else if (indoor || walkable(col, nrow)) {
            const std::uint8_t eb = edge(col, row, 0, sign(nrow - row));
            const std::uint8_t half = (x < 48) ? 1 : 2;
            if ((eb & half) == 0) {
                const StepGate g = flee_step ? StepGate::Clear : substep_gate(col, row, x, y, col, nrow,
                                                x, ny, 0, s.dy, s);
                if (g == StepGate::Clear) {
                    y = ny;
                    row = nrow;
                    // The slide's open half must survive the crossing
                    // itself. Resume the lane snap on the next stride.
                    if (eb && s.lane_x >= 0 && (eb & (s.lane_x < 48 ? 1 : 2))) deflected = true;
                } else {
                    held = true;
                }
            } else if ((eb & 3) != 3) {
                deflected = true;
                int nx2 = x + step_px * ((half == 1) ? 1 : -1);
                if (nx2 < 4) nx2 = 4;
                if (nx2 > 91) nx2 = 91;
                x = nx2;
            }
        }
    }
    // 0x5D2740: a zero sign that disagrees with the sign
    // to the goal sets that coordinate directly. A rejected step holds.
    if (s.directed && !held && !deflected) {
        if (s.dx == 0 && s.lane_x >= 0) {
            x = s.lane_x;
            if (s.lane_at && s.target_col < grid_->fine_width()) col = s.target_col;
        }
        if (s.dy == 0 && s.lane_y >= 0) {
            y = s.lane_y;
            if (s.lane_at && s.target_row < grid_->fine_height()) row = s.target_row;
        }
    }
    e.sub_x = static_cast<std::int8_t>(x);
    e.sub_y = static_cast<std::int8_t>(y);
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);

    // On a cell entry the zone byte +0x6C follows the cell
    // (0x5D2740 0x5D1E50); entering a boulevard (54) or a
    // median (37 / 38) forces the walk goal's speed byte to Run (+0x64
    // bit 1 marks it), any other zone drops a forced run back to Walk;
    // vt+0x80 refreshes the anim at once. A walk already at Run keeps it.
    const bool entered = e.fine_col != pcol || e.fine_row != prow;
    if (entered || s.zone == 0xFF) {
        const Cell* zc = grid_ ? grid_->at(e.fine_col, e.fine_row) : nullptr;
        s.zone = !zc ? 54 : (zc->type != 0 ? 41 : zc->shape);
        const bool fast_lane = zc && zc->type == 0 &&
                               (zc->shape == 54 || zc->shape == 37 || zc->shape == 38);
        const bool before = s.zone_run;
        if (fast_lane) {
            if (!(s.directed && s.run) && !s.zone_run) s.zone_run = true;
        } else if (s.zone_run) {
            s.zone_run = false;
        }
        // CIVROW1: each toggle's vt+0x80 (L790 / L800) draws 0x5D7110's rand(0x296).
        if (entered && s.zone_run != before) civ_vt80(e, s, rng);
        // A street tile that is not a boulevard / median.
        if (entered && zc && zc->type == 0 && !fast_lane) street_entry_hook(e, s, rng);
        if (s.zone_run != before && !fleeing(e, s)) {   // the flee keeps action 3
            walk_act = walk_action(e, s);
            if (e.action != static_cast<std::uint8_t>(data::PersonAction::Stand)) {
                e.action = walk_act;
                if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
                e.frame = 0;
                s.frame_accum = 0;
            }
        }
    }

    const bool moved = (e.fine_col != pcol || e.fine_row != prow ||
                        e.sub_x != px || e.sub_y != py);
    s.held_now = held && !moved;
    // CIVACT (0x5D2740 case 2 @0x5D2C40-@0x5D2CB0, var_58): a class-16 walker's
    // step that ends in the cell it started in (v410 / v411 == +4 / +6) and on the same side
    // of 47 on both axes, with his zone byte +0x6C <= 0x14 or 41, whose quadrant there is
    // walkable in the game+0x1220 plane, and no multiplayer session (0x46B540 = map+0x170,
    // always 0 here). The order-record arm (+0x54 +0x10 set or +0xC bit 8 clear) holds for
    // every director errand. The tail calls 0x5DDDC0 (@0x5D6A3F) when it is set: the
    // director's tail_acts, after this pass. A kerb-held step pushes the Stop goal instead
    // (LABEL_121), so it never sets it; the recode's sidestep / fence slide do not either.
    if (e.raw_tag == 16 && s.directed && !fleeing(e, s) && !held && !deflected &&
        e.fine_col == pcol && e.fine_row == prow && (x > 47) == (px > 47) &&
        (y > 47) == (py > 47) && (s.zone <= 0x14 || s.zone == 41) &&
        s.zone < quad_rows_.size() &&
        (quad_rows_[s.zone] & (1u << (2 * (x > 47 ? 1 : 0) + (y > 47 ? 1 : 0)))) != 0)
        s.act_gate = true;
    if (held && !moved) {
        // Fully held at the kerb: stand pose, frame frozen (retail
        // LABEL_121 pushes Stop + refreshes the stand anim).
        const std::uint8_t stand_act =
            static_cast<std::uint8_t>(data::PersonAction::Stand);
        if (e.action != stand_act) {
            e.action = stand_act;
            if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
            e.frame = 0;
            s.frame_accum = 0;
        }
    } else {
        if (moved && e.action != walk_act) {
            // Resumed from a kerb hold: back to the walk cycle.
            e.action = walk_act;
            if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
            e.frame = 0;
            s.frame_accum = 0;
        }
        // Frame advance: frame += tickScale, wrap % nFrames (loops).
        s.frame_accum += tick_scale;
        e.frame = static_cast<std::uint8_t>(s.frame_accum % n_frames);
    }

    // Arrived at the target cell's centre band -> next leg (directed) or
    // stand. A fully blocked step (moveState 4 analogue) stands down too;
    // a crossing HOLD is an intentional wait, not a blocked step — the
    // walker keeps its leg and re-probes (no repath, no journey abort).
    const bool at_cell = (e.fine_col == s.target_col && e.fine_row == s.target_row);
    // A goal's last cell stops on the goal's byte (0x5D2740
    // clamps the overshoot onto it); any other cell at its centre.
    const int stop_at = s.directed && s.leg_stop ? s.leg_stop - 1 : 48;
    // A lane goal's axes clamp onto its bytes one by one (0x5D2740)
    // and an axis that has arrived stops.
    const bool lane_leg = s.directed && (s.lane_stop_x >= 0 || s.lane_stop_y >= 0);
    if (lane_leg && at_cell) {
        if (s.dx != 0 && (s.dx > 0 ? e.sub_x >= s.lane_stop_x : e.sub_x <= s.lane_stop_x)) {
            e.sub_x = s.lane_stop_x;
            s.dx = 0;
        }
        if (s.dy != 0 && (s.dy > 0 ? e.sub_y >= s.lane_stop_y : e.sub_y <= s.lane_stop_y)) {
            e.sub_y = s.lane_stop_y;
            s.dy = 0;
        }
    }
    const bool x_done = (s.dx == 0) ||
                        (!lane_leg && (s.dx > 0 ? e.sub_x >= stop_at : e.sub_x <= stop_at));
    const bool y_done = (s.dy == 0) ||
                        (!lane_leg && (s.dy > 0 ? e.sub_y >= stop_at : e.sub_y <= stop_at));
    if (s.directed && s.leg_stop && at_cell && x_done && y_done) {
        if (s.dx != 0) e.sub_x = static_cast<std::int8_t>(stop_at);
        if (s.dy != 0) e.sub_y = static_cast<std::int8_t>(stop_at);
    }
    const bool stuck = (step_px > 0 && !moved && !held);
    const bool cell_changed = (e.fine_col != pcol || e.fine_row != prow);
    if (s.directed) {
        // Directed legs end on arrival, on any off-plan cell change (an
        // axis-blocked diagonal drifts into a different cell -> resync),
        // or when fully blocked.
        if ((at_cell && x_done && y_done) ||
            // An eight-pixel diagonal can cross the two cell edges on different
            // steps. The first crossing is still part of that same Walk.
            (cell_changed && !at_cell && !lane_leg) || stuck) {
            // Leave the Walk on top for the next update's equality test.
            if (at_cell && x_done && y_done && (s.leg_stop != 0 || lane_leg)) return;
            if (cell_changed && !at_cell && !far_lane(s.lane) && !s.lane_indoor) {
                // Off-plan drift: replan ONLY when the next path node is
                // no longer adjacent. At fast-forward, cells are crossed
                // every tick and blocked-corner diagonals drift
                // constantly; nuking the path each time turned every
                // drift into a full-map BFS (the 10X "mov" blow-up).
                bool keep = false;
                if (!s.path.empty()) {
                    const std::uint32_t nx = s.path.back();
                    const int nc = ped_node_col(nx);
                    const int nr = ped_node_row(nx);
                    const int ddx = nc - static_cast<int>(e.fine_col);
                    const int ddy = nr - static_cast<int>(e.fine_row);
                    keep = ddx >= -1 && ddx <= 1 && ddy >= -1 && ddy <= 1 &&
                           (ddx != 0 || ddy != 0);
                }
                // The leg's own target was popped when
                // the leg began (pick_directed_step), so on a diagonal leg the
                // test above reads the node AFTER it, two cells from where the
                // walker stands when one axis crossed first (a lane-offset
                // walker's x and y reach the cell edge on different ticks).
                // Every such leg cleared its path and re-planned: some 500
                // civilians planned every second heavy tick and spent the whole
                // per-tick budget. A drift that leaves the walker beside his
                // leg's target is not off the plan: the target goes back on
                // the path and he finishes the leg.
                if (!keep &&
                    std::max(std::abs(static_cast<int>(e.fine_col) - static_cast<int>(s.target_col)),
                             std::abs(static_cast<int>(e.fine_row) - static_cast<int>(s.target_row))) == 1) {
                    s.path.push_back((static_cast<std::uint32_t>(s.target_row) << 16) | s.target_col);
                    keep = true;
                }
                if (!keep) {
                    s.path.clear();   // replan
                    ++s.drift_replans;
                }
            }
            s.mode = Mode::Stand;
            s.idle_ticks = 0;
        }
    } else if ((at_cell && x_done && y_done) || stuck ||
               (cell_changed && !at_cell)) {
        // A wander leg is a ONE-CELL stroll. Deflections (kerb holds,
        // box sidesteps, fence slides, the 1-in-32 jitter) can push the
        // step off its planned cell; without this arm the leg's target
        // never matches again and the walker BEELINES in its last
        // direction until physically stuck — the cold-seed AI
        // starvation: idle gang members drained to the map border,
        // weekly musters anchored at the stranded lieutenants, and the
        // racket-collection walks never reached the district. Any
        // off-plan cell change now parks the walker exactly like an
        // arrival (the directed branch resyncs via replan; a wander
        // leg has nothing to resync — it just ends).
        start_stand(e, s, s.private_stream ? static_cast<IRng&>(press_rng_) : rng);
    }
}

void MovementSystem::tick(EntityStore& entities, IRng& rng, int tick_scale) {
    if (!grid_ || tick_scale <= 0) return;
    walk_pass_begin(entities);
    auto& all = entities.all_mutable();
    for (State& s : states_) step_agent(s, all, rng, tick_scale);
    walk_pass_end();
}

// S2: tick() split. The frame work ahead of the walkers (the hook's store, the walk
// cache, the plan budget), then each man's step inside his own update (World::run_sim_tick's heavy
// block), then the pass end.
bool MovementSystem::walk_pass_begin(EntityStore& entities, bool same_layout) {
    if (!grid_) return false;
    hook_all_ = &entities.all_mutable();   // B: the hook reads the bodies' +0x68 off the store
    // 0x564060: reuse only the terrain, fence and component tables.
    // Routes, bodies and every walker still run in the same order.
    if (!same_layout || !cache_valid_) rebuild_walk_cache();
    // P2 (lane DSP1, the user's ruling "1:1 with retail, fix every
    // compromise", 2026-12-01): no plan budget. Retail builds a walk's route in the call that
    // sets the walk: the order compiler 0x568870 case 0 calls 0x407068 = 0x564060, which
    // returns the goal list there and then (0x5642C0 / 0x563DB0 / 0x565120, the PedRouter
    // port, route_goals); nothing queues or defers it, and found no per-tick cap.
    // The recode's flat 24 plans a tick held late agents (the gang's men, made after the
    // city's walkers) for ten times the game time at 10X: at the commit the crews stood at
    // the HQ to t ~ 1700 of the week where 1X let them out before t = 200 (investigation
    // runs k / l). SP1's fast path is not involved (it sets only how many ticks a frame
    // runs). Moves the AI's pacing at speed 4 (crossing 100 blocks in week 1-2
    // with no budget, retail 4): that gap is another deviation the budget was hiding.
    plan_budget_ = std::numeric_limits<int>::max();
    return true;
}

void MovementSystem::walk_pass_end() { hook_all_ = nullptr; }

bool MovementSystem::step_person(std::size_t entity_index, EntityStore& entities, IRng& rng,
                                 int tick_scale) {
    if (!grid_ || tick_scale <= 0 || entity_index >= agent_of_.size()) return false;
    const std::int32_t k = agent_of_[entity_index];
    if (k < 0 || static_cast<std::size_t>(k) >= states_.size()) return false;
    step_agent(states_[static_cast<std::size_t>(k)], entities.all_mutable(), rng, tick_scale);
    return true;
}

}  // namespace goc::core
