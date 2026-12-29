#include "core/move/traffic.h"

#include "core/move/traffic_mover.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "core/move/car_planner.h"
#include "core/move/movement.h"
#include "core/move/template_exits.h"
#include "core/move/vehicle_aux.h"
#include "data/xtx/vehicle_script.h"

namespace goc::core {
namespace {

// [tperf] timer helper: seconds since `a` (only called when GOC_TPERF=1).
inline double tperf_secs(std::chrono::steady_clock::time_point a) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - a)
        .count();
}

// Directed lane shape -> unit direction, straight
// (0/8 southbound on x%5==4/0 columns, 1/9 northbound, 2/10 westbound on
// y%5==4/0 rows, 3/11 eastbound). Verified against the row-major cell walk:
// every shape-0/1 cell sits in a single fine COLUMN and runs along +/-row,
// every 2/3 in a single fine ROW (100%).
bool lane_direction(std::uint8_t shape, int& dx, int& dy) {
    switch (shape & 0x7F) {
        case 0: case 8: dx = 0; dy = 1; return true;    // south = +row
        case 1: case 9: dx = 0; dy = -1; return true;   // north = -row
        case 2: case 10: dx = -1; dy = 0; return true;  // west  = -col
        case 3: case 11: dx = 1; dy = 0; return true;   // east  = +col
        default: return false;
    }
}

// Vehicle facing (16-facing furniture records) from our unit direction.
// Pinned EMPIRICALLY from the bank-1 car sprites (contact sheet of type 9,
// details[0]): the 16 facings rotate CLOCKWISE on screen starting at
// f0 = screen-NW — f2 is a tail view (north), f4 points NE, f6 east, f8 SE,
// f10 is a head-on front view (south), f12 SW, f14 west. Our grid axes on
// screen: +col = NE, -col = SW, +row = SE, -row = NW (draw_vehicle anchor
// math), so:
std::uint8_t heading_of(int dx, int dy) {
    if (dx > 0) return 4;    // +col = screen NE
    if (dx < 0) return 12;   // -col = screen SW
    if (dy > 0) return 8;    // +row = screen SE
    return 0;                // -row = screen NW
}


}  // namespace

namespace {
// force_perf latch (tests): -1 = follow the env, else 0/1 override.
int g_tperf_force = -1;
}  // namespace

bool TrafficSystem::perf_enabled() {
    if (g_tperf_force >= 0) return g_tperf_force != 0;
    static const bool on = [] {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_TPERF");
        return len != 0;
#else
        return std::getenv("GOC_TPERF") != nullptr;
#endif
    }();
    return on;
}

void TrafficSystem::force_perf(bool on) { g_tperf_force = on ? 1 : 0; }

bool TrafficSystem::drivable(const Cell* c) {
    // ROADWAY whitelist: directed lanes 0-3/8-11, junction corners 4..19,
    // boulevard through lane 54. Stricter than the raw BFS cell test
    // (0x5F6880 admits medians 37/38 and stray shape 39 too): ambient cars
    // must never sit on the grassed/lamp-lined median strips or any
    // pavement-family cell, so those are fenced out of the drive set.
    if (!c || c->type != 0 || c->shape == 0xFF) return false;
    return c->shape <= 19 || c->shape == 54;
}

std::size_t TrafficSystem::driving_count() const {
    std::size_t n = 0;
    for (const Car& c : cars_)
        if (!c.stop_bit) ++n;
    return n;
}

// 0x53B0A0 0x450F80: the blocks of contents 1..4, 6..18,
// 39, 42..57, count / 5, capped at 150.
std::size_t TrafficSystem::stock_traffic_target(const CityGrid& grid, std::size_t max_cars) {
    std::size_t built_blocks = 0;
    for (std::size_t blk = 0; blk < grid.width() * grid.height(); ++blk) {
        const std::uint32_t z = grid.block_zone(blk);
        if ((z >= 1 && z <= 18 && z != 5) || z == 39 || (z >= 42 && z <= 57)) ++built_blocks;
    }
    return std::min(built_blocks / 5, max_cars);
}

std::size_t TrafficSystem::spawn_ambient(EntityStore& entities, IRng& rng,
                                         const DoorStep6071E0& door_step) const {
    if (!grid_) return 0;
    const CityGrid& grid = *grid_;
    const int w = static_cast<int>(grid.fine_width());
    const int h = static_cast<int>(grid.fine_height());
    if (w <= 0 || h <= 0) return 0;
    const std::size_t target = stock_traffic_target(grid, max_cars_);
    if (fix_original_bugs_ && !target) return 0;   // // 0x53B0A0

    // The +0x2C 0x80 holds the 0x6161E0 spiral reads (& 0xE0): every vehicle's cell, and each
    // placed car's seat (0x610F50 sets it before the next car's spiral). Nothing has a
    // target (0x40 / 0x20) before the first tick.
    std::vector<std::uint8_t> held(static_cast<std::size_t>(w) * h, 0);
    const auto hold = [&](int c, int r) {
        if (c >= 0 && r >= 0 && c < w && r < h) held[static_cast<std::size_t>(r) * w + c] = 1;
    };
    for (const Entity& e : entities.all())
        if (e.kind == EntityKind::Vehicle) hold(e.fine_col, e.fine_row);
    const auto claimed = [&](int c, int r) {
        return c >= 0 && r >= 0 && c < w && r < h && held[static_cast<std::size_t>(r) * w + c] != 0;
    };

    // 0x53B0A0, per car in retail's order. The count is max(1, min(built / 5, 150)): every
    // car is placed (a spiral miss stands at its last position), so a fresh World::load recreates the
    // store size a save expects. Is a do-while (`while (v29 > ++v28)`): it makes one car
    // even when v29 is 0 (fewer than 5 built blocks). Kept as read
    std::size_t spawned = 0;
    std::size_t n = 0;
    do {
        const bool van = rng.next_u32() % 2u == 0;   // L114 @0x53B142: rand(0x124) % 2
        // On the stack Pos6 v30: 0x606340 (-1, -1, 48, 48); 0x606AF0(0), a destination
        // building with no source (there: the sample, subs 48 / 48); 0x6071E0 (its door
        // onto pavement, in place; the return is not read); 0x607B10 (the lane point).
        int bc = 0, br = 0;
        if (!pick_destination(nullptr, nullptr, rng, bc, br))
            continue;   // GUARD: no acceptable building, where retail's 0x606AF0 never returns
        int col = bc, row = br, sx = 48, sy = 48;
        if (door_step) door_step(col, row, sx, sy, rng);
        CarPos p;
        p.x = col;
        p.y = row;
        p.sub_x = static_cast<std::uint8_t>(sx);
        p.sub_y = static_cast<std::uint8_t>(sy);
        lane_point_607b10(grid, p, rng);

        Entity e;
        e.kind = EntityKind::Vehicle;
        e.source_section = kAmbientSource;
        e.gang = -1;
        // The constructor's draws: the base ctor 0x60FCA0 rand(0x2EB) first (+0x54 bits 3-6,
        // the stop-short gap, carried to the mover by bind), then the van
        // 0x605EB0 rand(0x21F) % 4 (sprite word 8 / 16 / 17 / 18), else the car 0x5FA0D0 and
        // 0x5FA280's type, 1 on rand(0x180) % 10 == 0 (sprite 14, else 9).
        e.ctor_gap54 = ctor_gap54_of(rng.next_u32());
        if (van) {
            static constexpr std::uint16_t kVan[4] = {8, 16, 17, 18};
            e.raw_tag = 12;
            e.sprite_row = kVan[rng.next_u32() % 4u];
        } else {
            e.raw_tag = 13;
            e.type_index = rng.next_u32() % 10u == 0 ? 1 : 0;
            e.sprite_row = e.type_index == 1 ? 14 : 9;
        }

        // vt+0x30 = 0x610F50 (the van's through 0x605FE0) with v30. L49: 0x6161E0(v30, mode 1), its
        // return not read. 0x6161E0 copies v30 (cell and subs) first; a new car's route is
        // empty (> LABEL_109) and its +0x4A 0, so the spiral steps north first and draws
        // nothing. A miss leaves the last spiral position with v30's subs.
        int sc = p.x, sr = p.y, lc = p.x, lr = p.y;
        if (!parking_spiral(grid, p.x, p.y, 0, -1, claimed, sc, sr, lc, lr)) {
            if (fix_original_bugs_) continue;
            sc = lc;
            sr = lr;
        }
        const Cell* seat = (sc >= 0 && sr >= 0)
                               ? grid.at(static_cast<std::uint32_t>(sc), static_cast<std::uint32_t>(sr))
                               : nullptr;
        if (!seat) {   // GUARD: retail reads a null cell here (L50); stand at the 0x607B10 point
            sc = p.x;
            sr = p.y;
            seat = grid.at(static_cast<std::uint32_t>(sc), static_cast<std::uint32_t>(sr));
        }
        // the seat's code sets the subs and +0x4A: 0/8 (52, 48) n/2, 1/9 (44, 48) 0, 2/A
        // (48, 52) 3n/4, 3/B (48, 44) n/4 (the lane's heading; the cross sub 52 / 44, where a driving
        // car runs at 72 / 24). Any other code: v30's subs, +0x4A untouched (0).
        int sub_x = p.sub_x, sub_y = p.sub_y;
        std::uint8_t facing = 0;
        int dx = 0, dy = 0;
        if (seat && lane_direction(seat->shape, dx, dy) && (seat->shape & 0x80u) == 0) {
            const int cross = (dy > 0 || dx < 0) ? 52 : 44;
            sub_x = dx != 0 ? 48 : cross;
            sub_y = dx != 0 ? cross : 48;
            facing = heading_of(dx, dy);
        }
        e.fine_col = static_cast<std::uint16_t>(sc);
        e.fine_row = static_cast<std::uint16_t>(sr);
        e.sub_x = static_cast<std::int8_t>(sub_x);
        e.sub_y = static_cast<std::int8_t>(sub_y);
        e.facing = facing;
        hold(sc, sr);   // the seat's +0x2C |= 0x80
        // The stop roll, L155 @0x6111F1 (rand(0x2EC) % 7; an ambient car is not
        // mounted, +0x54 bit 2 clear). The bind seeds the rest of 0x610F50 at the seat.
        e.pcore_suppressed = (rng.next_u32() % 7u) == 0;
        entities.add(e);
        ++spawned;
    } while (++n < target);
    return spawned;
}

void TrafficSystem::weekly_reseat_walk(EntityStore& entities, IRng& rng,
                                       const VehicleAuxTable* aux) {
    if (!grid_ || !rmw_) return;   // no mover: nothing to re-seat
    rmw_->weekly_reseat(*this, entities, rng, aux);   // 0x47F150 + 0x615B90 on the retail mover's state
}

namespace {
// (civilian_director.cpp type_cell): a part (class 0x781260, ctor 0x6B7540)
// answers GetType (vt+0x20), the flag window (vt+0x88) and the works state (vt+0xC8) with its
// master's (+0x6C); every other class answers for itself. Null for a part whose master is missing.
const Cell* type_cell_of(const CityGrid& grid, const Cell& c) {
    if (c.cls != CellClass::BusinessB || (c.master_col == 0xFFFF && c.master_row == 0xFFFF))
        return &c;
    return grid.at(c.master_col, c.master_row);
}
}  // namespace

// 0x60C0D0 (thunk 0x407509), read whole (060/0060C0D0.txt).
bool TrafficSystem::door_step_60c0d0(int x, int y, IRng* rng, CarPos& out) const {
    if (!grid_ || x < 0 || y < 0) return false;
    const auto at = [&](int c, int r) -> const Cell* {
        if (c < 0 || r < 0) return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    };
    const Cell* v4 = at(x, y);
    const Cell* t = v4 ? type_cell_of(*grid_, *v4) : nullptr;
    if (!t || t->type < 1 || t->type > 10) return false;   // GetType > 0 && < 11
    int px = x, py = y;
    if (x % 5 == 2 && y % 5 == 2) {   // L43: a block centre moves first, with no re-test
        if (t->type == 2) {           // the link words +0x56 / +0x58
            if (!v4->premises || v4->premises->tile_col == 0xFFFF) return false;   // GUARD
            px = v4->premises->tile_col;
            py = v4->premises->tile_row;
        } else {
            px = x - 1;
        }
        v4 = at(px, py);
        if (!v4) return false;   // GUARD: retail reads a null cell here
    }
    // the door row of the cell's own template (vt+0x1C = this + 12), in the stock rec20
    // table (the install file's copy is not handed to the traffic system).
    const TemplateExits doors = stock_template_exits(v4->word_0c);
    const MovementSystem* mv = movement_;
    static const MovementSystem stock_plane;   // the stock section-11 quadrant plane
    const auto& quads = (mv ? *mv : stock_plane).walk_quad_rows();
    static constexpr int kSx[4] = {-1, 0, 0, 1};   // sides 0 west, 1 south, 2 north, 3 east
    static constexpr int kSy[4] = {0, 1, -1, 0};
    int side = rng ? static_cast<int>(rng->next_u32() % 4u) : 0;   // rand(0x13) % 4
    bool found = false;
    for (int k = 0; k < 4 && !found; ++k) {
        const std::uint8_t door = doors[static_cast<std::size_t>(side)];
        if (door != 0xFF) {
            const Cell* n = at(px + kSx[side], py + kSy[side]);
            // GetType 0, `+0x28 & 2`, a nonzero quadrant row for the shape (+0x29).
            if (n && n->type == 0 && (n->attr & 2u) != 0 && n->shape < quads.size() &&
                quads[n->shape] != 0)
                found = true;
        }
        if (!found) side = (side + 1) & 3;
    }
    if (!found) return false;
    out.x = px;
    out.y = py;
    out.sub_x = 48;
    out.sub_y = 48;
    const std::uint8_t door = doors[static_cast<std::size_t>(side)];
    // one rand(0x13) % 12 on the travel axis, the door byte on the cross axis.
    const int jitter = rng ? static_cast<int>(rng->next_u32() % 12u) : 0;
    if (kSx[side] < 0) out.sub_x = static_cast<std::uint8_t>(92 - jitter);
    else if (kSx[side] > 0) out.sub_x = static_cast<std::uint8_t>(jitter + 4);
    if (kSy[side] < 0) out.sub_y = static_cast<std::uint8_t>(92 - jitter);
    else if (kSy[side] > 0) out.sub_y = static_cast<std::uint8_t>(jitter + 4);
    if (kSx[side] != 0) out.sub_y = door;   // sides 0 / 3: the door byte is +5
    else out.sub_x = door;                  // sides 1 / 2: the door byte is +4
    out.x += kSx[side];
    out.y += kSy[side];
    return true;
}

bool TrafficSystem::building_6064c0(int x, int y) const {
    if (!grid_ || x < 0 || y < 0) return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    const Cell* t = c ? type_cell_of(*grid_, *c) : nullptr;
    return t && t->type >= 1 && t->type <= 11;
}

void TrafficSystem::door_fix_60c0d0(CarPos& p, IRng& rng) const {
    CarPos out;
    if (door_step_60c0d0(p.x, p.y, &rng, out)) {
        p = out;
        return;
    }
    // A miss: 0x60C0D0 moved the Pos6 itself before the side scan (type 1..10, a block
    // centre: a type-2 cell to its link words +0x56 / +0x58, else x - 1).
    if (!grid_ || p.x < 0 || p.y < 0 || p.x % 5 != 2 || p.y % 5 != 2) return;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(p.x), static_cast<std::uint32_t>(p.y));
    const Cell* t = c ? type_cell_of(*grid_, *c) : nullptr;
    if (!t || t->type < 1 || t->type > 10) return;
    if (t->type == 2) {
        if (!c->premises || c->premises->tile_col == 0xFFFF) return;   // GUARD (as door_step_60c0d0)
        p.x = c->premises->tile_col;
        p.y = c->premises->tile_row;
    } else {
        p.x -= 1;
    }
}

bool TrafficSystem::pick_destination(const int* from_col, const int* from_row, IRng& rng,
                                     int& dest_col, int& dest_row) const {
    if (!grid_) return false;
    const int W5 = static_cast<int>(grid_->fine_width());
    const int H5 = static_cast<int>(grid_->fine_height());
    if (W5 <= 10 || H5 <= 10) return false;
    const bool from_set = from_col && from_row;
    // 0x606AF0: the redraw loop has no exit but its own condition. GUARD: a window that
    // covers every sample the draw can give (x, y in [5, 5W-6] x [5, 5H-6]) would spin forever.
    if (from_set && *from_col - 10 < 5 && *from_col + 10 > W5 - 6 && *from_row - 10 < 5 &&
        *from_row + 10 > H5 - 6)
        return false;
    const auto draw = [&]() { return static_cast<int>(rng.next_u32() & 0x7FFFFFFF); };
    // rng(0x11) % 10 -> the land value threshold; 1 also waives the river.
    static constexpr int kThreshold[10] = {10, 30, 140, 140, 110, 90, 70, 50, 30, 20};
    const int roll = draw() % 10;
    const int threshold = kThreshold[roll];
    const bool any_side = roll == 1;
    bool accepted = false, stop = false;
    // v13 is a byte (L22), no round cap.
    std::uint8_t samples = 0;
    std::uint32_t empty_run = 0;
    bool probed = false;
    const auto acceptable_exists = [&]() {   // GUARD scan, no draws
        for (int y = 5; y <= H5 - 6; ++y)
            for (int x = 5; x <= W5 - 6; ++x) {
                if (from_set && std::abs(x - *from_col) < 10 && std::abs(y - *from_row) < 10)
                    continue;
                const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                          static_cast<std::uint32_t>(y));
                const Cell* t = c ? type_cell_of(*grid_, *c) : nullptr;
                if (!t || t->type < 1 || t->type > 11) continue;
                if ((t->order_flags & 0x4C0u) != 0 || t->works_state != 0) continue;
                CarPos door;
                if (!door_step_60c0d0(x, y, nullptr, door)) continue;
                if (!any_side && from_set) {
                    const int a = river_.side(*from_col, *from_row);
                    const int b = river_.side(x, y);
                    if (a != 0 && b != 0 && a != b) continue;
                }
                return true;
            }
        return false;
    };
    while (!stop) {
        if (samples >= 100 && accepted) break;   // L78
        if (!accepted && !probed && ++empty_run > kHangProbe) {
            probed = true;
            if (!acceptable_exists()) return false;   // GUARD: retail never returns
        }
        int x = 0, y = 0;
        do {   // redraw while BOTH axes lie within 10 of a2
            x = draw() % (W5 - 10) + 5;   // rng(0x12)
            y = draw() % (H5 - 10) + 5;   // rng(0x12)
        } while (from_set && std::abs(x - *from_col) < 10 && std::abs(y - *from_row) < 10);
        ++samples;   // L121 (every round, accepted or not)
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        const Cell* t = c ? type_cell_of(*grid_, *c) : nullptr;
        // GetType 1..11 (a Lot passes), the window (vt+0x88) & 0x4C0 clear, the works
        // state (vt+0xC8) zero, all virtual on the sampled object (a part: its master's).
        if (!t || t->type < 1 || t->type > 11) continue;
        if ((t->order_flags & 0x4C0u) != 0) continue;
        if (t->works_state != 0) continue;
        // L98: 0x60C0D0 on a COPY of the sample (rand(0x13) % 4, and % 12 on a hit).
        CarPos door;
        if (!door_step_60c0d0(x, y, &rng, door)) continue;
        // L100: 0x606540 on the SAMPLE against a2 (the building's bank, not the door's).
        if (!any_side && from_set) {
            const int a = river_.side(*from_col, *from_row);
            const int b = river_.side(x, y);
            if (a != 0 && b != 0 && a != b) continue;
        }
        if (threshold < c->land_value) {   // block +0x68
            if ((draw() & 0xFF) < c->land_value) stop = true;   // rng(0x11)
        }
        accepted = true;
        // the SAMPLE, the building cell (subs 48 / 48), not the door point.
        dest_col = x;
        dest_row = y;
    }
    return accepted;
}

std::size_t TrafficSystem::stopped_count() const {
    std::size_t n = 0;
    for (const Car& car : cars_)
        if (car.stop_bit) ++n;
    return n;
}

void TrafficSystem::rebuild_index() {
    index_dirty_ = false;
    if (!grid_) return;
    river_ = RiverCourse::from_grid(*grid_);
}

// S2: 0x610430 L~175: both seat / door-timer arrays hold 12 * typeRec[10] bytes, zero. The vans
// (tag 12) use type record 3, the cars (tag 13) their typeIdx (section 14 reader).
static void fit_seat_timers(VehicleMoverState& m, const Entity& e) {
    const auto& bank = goc::data::stock_traffic_type_records();
    const std::size_t idx = e.raw_tag == 12 ? 3u : std::min<std::size_t>(e.type_index, 2u);
    const std::size_t units = bank[idx].seat_units();
    if (m.door_a.size() != units) m.door_a.assign(units, MoverSeatTimer{});
    if (m.door_b.size() != units) m.door_b.assign(units, MoverSeatTimer{});
}

// The state as 0x6121F0 left it (the save's v198 block).
VehicleMoverState TrafficSystem::car_mover_image(std::size_t k, const EntityStore& entities) const {
    (void)entities;
    return cars_[k].mv;
}

void TrafficSystem::rebuild_movers(const EntityStore& entities) {
    for (std::size_t k = 0; k < cars_.size(); ++k) {
        Car& car = cars_[k];
        car.mv = VehicleMoverState{};
        if (car.entity_index < entities.all().size()) {
            const Entity& e = entities.all()[car.entity_index];
            if (e.pcore_mover) car.mv = *e.pcore_mover;
            fit_seat_timers(car.mv, e);
        }
        car.mv = car_mover_image(k, entities);
    }
}

namespace {
// Round 18: a car on a gang's list (stepped by 0x6D7AD0): a live tag-12 / tag-13 Vehicle with a gang
// and a list (a car in limbo is kind Unknown, on kCarNoList).
bool listed_gang_car(const Entity& e) {
    return e.kind == EntityKind::Vehicle && (e.raw_tag == 12 || e.raw_tag == 13) && e.gang >= 0 &&
           e.alive && e.car_holder1 != Entity::kCarNoList &&
           e.source_section != TrafficSystem::kPoliceSource;
}
// Round 19: a police car (the recode's precinct fleet, kPoliceSource): stepped by the police lists
// (0x56CD30 -> 0x743CD0, 0x4F3C80 -> 0x5815B0), 0x663EF0.
bool listed_police_car(const Entity& e) {
    return e.kind == EntityKind::Vehicle && (e.raw_tag == 12 || e.raw_tag == 13) && e.alive &&
           TrafficSystem::police_vehicle(e);
}
// Legacy precinct cars and unassigned slots have no squad list position.
int police_car_class(const Entity& e) {
    const std::uint32_t k = e.id >> 24;
    return k == 0xFAu ? 2 : k == 0xFBu ? 1 : 0;
}
}  // namespace

void TrafficSystem::bind(EntityStore& entities, const CityGrid& grid) {
    grid_ = &grid;
    cars_.clear();
    rebuild_index();
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        // Tag 13 cars and the tag-12 vans (section 14) share the lanes.
        if (e.kind != EntityKind::Vehicle || (e.raw_tag != 13 && e.raw_tag != 12)) continue;
        if (e.gang >= 0) continue;   // the gang cars follow (round 18)
        if (police_vehicle(e)) continue;  // the police cars follow (round 19)
        Car car;
        car.entity_index = static_cast<std::uint32_t>(i);
        car.col = e.fine_col;
        car.row = e.fine_row;
        car.dest_col = e.target_col;   // The PCORE's +0x12C (0xFFFF = none)
        car.dest_row = e.target_row;
        // The PCORE's +0x60 bit 7 (0x610430 loads it as it is), or the spawn's roll
        // (0x610F50 @0x6111F1, spawn_ambient). The car stands at its stored position and facing.
        car.stop_bit = e.pcore_suppressed;
        if (e.pcore_mover) car.mv = *e.pcore_mover;   // S2: the PCORE image, else the ctor defaults
        fit_seat_timers(car.mv, e);
        cars_.push_back(car);
    }
    // Round 18: the gang cars, after the ambient ones (storage order; a pre-v255 save's positional
    // car blocks hold the ambient ones only). TrafficMoverWorld::bind seats them by 0x614E10.
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!listed_gang_car(e)) continue;
        Car car;
        car.entity_index = static_cast<std::uint32_t>(i);
        car.col = e.fine_col;
        car.row = e.fine_row;
        car.gang = true;
        fit_seat_timers(car.mv, e);
        cars_.push_back(car);
    }
    // Round 19: the police cars, after the gang cars (a pre-v256 save's car blocks end before them).
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!listed_police_car(e)) continue;
        Car car;
        car.entity_index = static_cast<std::uint32_t>(i);
        car.col = e.fine_col;
        car.row = e.fine_row;
        car.police = true;
        fit_seat_timers(car.mv, e);
        cars_.push_back(car);
    }
    synced_n_ = all.size();
    reset_van_list(entities);   // round 21: +0x23C in store order (a scene's section 14, 0x53B0A0)
    order_dirty_ = true;
    if (retail_on_ && !rmw_)
        rmw_.emplace(rmw_scripts_ ? rmw_scripts_ : default_vehicle_scripts());
    if (rmw_) rmw_->bind(*this, entities);   // a re-bind re-seeds the retail mover's world
}

const data::VehicleScriptTable*& TrafficSystem::default_vehicle_scripts() {
    static const data::VehicleScriptTable* t = nullptr;
    return t;
}

// On since gaptraffic round 12 (the flip); round 13 removed the agent mover, so there is no other
// mover to switch to (off = the cars stand, a test seam).
bool& TrafficSystem::retail_mover_default() {
    static bool on = true;
    return on;
}

void TrafficSystem::set_retail_mover(bool on, EntityStore& entities, const data::VehicleScriptTable* scripts) {
    retail_on_ = on;
    rmw_scripts_ = scripts;
    if (!on) {
        rmw_.reset();
        return;
    }
    if (!grid_) return;
    rmw_.emplace(scripts);
    rmw_->bind(*this, entities);
}

std::size_t TrafficSystem::gang_car_count() const {
    std::size_t n = 0;
    for (const Car& c : cars_) n += c.gang ? 1u : 0u;
    return n;
}

std::size_t TrafficSystem::police_car_count() const {
    std::size_t n = 0;
    for (const Car& c : cars_) n += c.police ? 1u : 0u;
    return n;
}

bool TrafficSystem::journey_617010(EntityStore& entities, std::size_t i, MoverPos6& dest, IRng& rng) {
    if (!rmw_ || !grid_) return false;
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].entity_index == i) {   // any car on the mover (a city van too)
            rmw_->journey_617010(*this, entities, rng, k, dest);
            return true;
        }
    return false;
}

bool TrafficSystem::arrive_615730(EntityStore& entities, std::size_t i, IRng& rng) {
    if (!rmw_ || !grid_) return false;
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].entity_index == i && cars_[k].listed()) {
            rmw_->arrive_615730(*this, entities, rng, k);
            return true;
        }
    return false;
}

void TrafficSystem::set_gang_step_order(const std::vector<std::uint32_t>& gang_order) {
    if (gang_order != gang_order_) {
        gang_order_ = gang_order;
        order_dirty_ = true;
    }
}

void TrafficSystem::set_police_step_order(const std::vector<std::uint32_t>& order) {
    if (order != police_order_) {
        police_order_ = order;
        order_dirty_ = true;
    }
}

// 0x663EF0: the gangs' walks (0x6D7AD0, World's order), the police lists (L148 the backup
// squads' cars, L149 the raid details' cars), then +0x23C (the vans), then +0x25C (the cars). The ambient cars keep their storage order within each list (a scenario's
// section-14 lists, 0x53B0A0's appends).
void TrafficSystem::rebuild_step_order(const EntityStore& entities) {
    step_order_.clear();
    const auto& all = entities.all();
    std::vector<std::int32_t> car_of(all.size(), -1);
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].gang && cars_[k].entity_index < all.size())
            car_of[cars_[k].entity_index] = static_cast<std::int32_t>(k);
    for (const std::uint32_t i : gang_order_)
        if (i < car_of.size() && car_of[i] >= 0) {
            step_order_.push_back(static_cast<std::uint32_t>(car_of[i]));
            car_of[i] = -1;   // once
        }
    // 0x743CD0 steps a squad's +0xB8 and 0x5815B0 a
    // detail's +0xB4. Slot reuse can invert store order. Never step twice.
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].police && cars_[k].entity_index < all.size())
            car_of[cars_[k].entity_index] = static_cast<std::int32_t>(k);
    for (const auto i : police_order_) {
        if (i >= car_of.size() || car_of[i] < 0) continue;
        const auto k = static_cast<std::uint32_t>(car_of[i]);
        if (!cars_[k].police) continue;
        step_order_.push_back(k);
        car_of[i] = -1;
    }
    // Unassigned fleet and old saves without owner links.
    for (const int cls : {2, 1, 0}) {
        std::vector<std::uint32_t> pol;
        for (std::size_t k = 0; k < cars_.size(); ++k)
            if (cars_[k].police && cars_[k].entity_index < all.size() &&
                car_of[cars_[k].entity_index] >= 0 &&
                police_car_class(all[cars_[k].entity_index]) == cls)
                pol.push_back(static_cast<std::uint32_t>(k));
        std::sort(pol.begin(), pol.end(), [&](std::uint32_t a, std::uint32_t b) {
            return cars_[a].entity_index < cars_[b].entity_index;
        });
        step_order_.insert(step_order_.end(), pol.begin(), pol.end());
    }
    // Round 21: +0x23C in its list order (a ledger truck is off it: 0x41DFA0 steps it), then +0x25C.
    for (const std::uint32_t i : van_list_) {
        const std::size_t k = car_index_of(i);
        if (k != static_cast<std::size_t>(-1) && !cars_[k].listed() && !cars_[k].truck &&
            all[i].raw_tag == 12)
            step_order_.push_back(static_cast<std::uint32_t>(k));
    }
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (!cars_[k].listed() && !cars_[k].truck && cars_[k].entity_index < all.size() &&
            all[cars_[k].entity_index].raw_tag == 13)
            step_order_.push_back(static_cast<std::uint32_t>(k));
    order_dirty_ = false;
}

std::size_t TrafficSystem::car_index_of(std::size_t i) const {
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].entity_index == i) return k;
    return static_cast<std::size_t>(-1);
}

void TrafficSystem::reset_van_list(const EntityStore& entities) {
    van_list_.clear();
    const auto& all = entities.all();
    for (const Car& c : cars_)
        if (!c.listed() && !c.truck && c.entity_index < all.size() && all[c.entity_index].raw_tag == 12)
            van_list_.push_back(c.entity_index);
    order_dirty_ = true;
}

// 0x41DB30 (041/0041DB30.txt): the cursor +0x244 starts at the head of +0x23C; the van it
// names is unlinked (its node to the pool +0x24C / +0x250), and the cursor, which named it, falls back
// to the head: so every item takes the van at the head, until the list is empty (LABEL_45).
std::size_t TrafficSystem::take_van_41DB30() {
    if (van_list_.empty()) return static_cast<std::size_t>(-1);
    const std::uint32_t i = van_list_.front();
    van_list_.erase(van_list_.begin());
    const std::size_t k = car_index_of(i);
    if (k != static_cast<std::size_t>(-1)) cars_[k].truck = true;
    order_dirty_ = true;
    return i;
}

// 0x41DB30 LABEL_45 -> 0x407964 = 0x605EB0 (060/00605EB0.txt): the base ctor 0x60FCA0 (+4 := -1,
// -1; its rand(0x2EB) for +0x54 bits 3-6), vtable 0x780728, +0xA := 12, the sprite word by
// rand(0x21F) % 4. On no list; 0x618A20 places it (vt+0x30).
std::size_t TrafficSystem::new_van_605EB0(EntityStore& entities, IRng& rng) {
    static constexpr std::uint16_t kFamily[4] = {8, 16, 17, 18};
    Entity e;
    e.ctor_gap54 = ctor_gap54_of(rng.next_u32());   // 0x60FCA0: rand(0x2EB), +0x54 bits 3-6
    e.id = 0xFFC00000u + static_cast<std::uint32_t>(entities.id_size());
    e.kind = EntityKind::Vehicle;
    e.raw_tag = 12;
    e.source_section = 0xFE;   // a runtime vehicle (the v109 tail carries its kind)
    e.gang = -1;
    e.sprite_row = kFamily[rng.next_u32() % 4u];
    e.fine_col = 0xFFFF;
    e.fine_row = 0xFFFF;
    e.sub_x = 48;
    e.sub_y = 48;
    entities.add(e);
    const std::size_t i = entities.size() - 1;
    Car car;
    car.entity_index = static_cast<std::uint32_t>(i);
    car.col = 0xFFFF;
    car.row = 0xFFFF;
    car.truck = true;
    car.mv.flags54 = (car.mv.flags54 & ~0x78u) | e.ctor_gap54;   // 0x60FCA0
    fit_seat_timers(car.mv, entities.all()[i]);
    cars_.push_back(car);
    if (rmw_) rmw_->add_car();
    order_dirty_ = true;
    return i;
}

// 0x422100 (042/00422100.txt): a van already on the list stays where it is; else a new node at the
// tail.
void TrafficSystem::release_van_422100(std::size_t i) {
    const std::size_t k = car_index_of(i);
    if (k != static_cast<std::size_t>(-1)) cars_[k].truck = false;
    if (std::find(van_list_.begin(), van_list_.end(), static_cast<std::uint32_t>(i)) == van_list_.end())
        van_list_.push_back(static_cast<std::uint32_t>(i));
    order_dirty_ = true;
}

void TrafficSystem::unmount_released_vans() {
    for (const std::uint32_t i : van_list_)
        if (const std::size_t k = car_index_of(i); k != static_cast<std::size_t>(-1) && !cars_[k].truck &&
                                                   cars_[k].mv.state == 0 && cars_[k].mv.errand_tag == 0)
            cars_[k].mv.flags54 &= ~4u;
}

VehicleMoverState* TrafficSystem::truck_mover(std::size_t i) {
    const std::size_t k = car_index_of(i);
    return k == static_cast<std::size_t>(-1) ? nullptr : &cars_[k].mv;
}

void TrafficSystem::step_truck(EntityStore& entities, IRng& rng, std::size_t i, int tick_scale) {
    if (!grid_ || !rmw_) return;
    const std::size_t k = car_index_of(i);
    if (k != static_cast<std::size_t>(-1)) rmw_->step_one(*this, entities, rng, k, tick_scale);
}

bool TrafficSystem::resolve_stop_6161E0(EntityStore& entities, IRng& rng, std::size_t i,
                                        const MoverPos6& at, MoverPos6& out) {
    if (!grid_ || !rmw_) return false;
    const std::size_t k = car_index_of(i);
    if (k == static_cast<std::size_t>(-1)) return false;
    return rmw_->resolve_stop(*this, entities, rng, k, at, out);
}

void TrafficSystem::send_618A20(EntityStore& entities, IRng& rng, std::size_t i, std::uint8_t fc,
                                std::uint8_t fr, std::uint8_t tc, std::uint8_t tr, bool a6) {
    if (!grid_ || !rmw_) return;
    const std::size_t k = car_index_of(i);
    if (k == static_cast<std::size_t>(-1)) return;
    rmw_->send_618A20(*this, entities, rng, k, MoverPos6{fc, fr, 48, 48}, MoverPos6{tc, tr, 48, 48}, a6);
}

bool TrafficSystem::set_truck_mounted(std::size_t i, bool on) {
    const std::size_t k = car_index_of(i);
    if (k == static_cast<std::size_t>(-1)) return false;   // any car: ph2 runs on a van 0x41DFA0 released too
    if (on) cars_[k].mv.flags54 |= 4u;
    else cars_[k].mv.flags54 &= ~4u;
    return true;
}

void TrafficSystem::pop_route_head_618C50(std::size_t i) {
    const std::size_t k = car_index_of(i);
    if (k != static_cast<std::size_t>(-1)) (void)mover_pop_node(cars_[k].mv);
}

std::size_t TrafficSystem::truck_count() const {
    std::size_t n = 0;
    for (const Car& c : cars_) n += c.truck ? 1u : 0u;
    return n;
}

void TrafficSystem::remove_car_at(std::size_t k) {
    const auto vi = std::find(van_list_.begin(), van_list_.end(), cars_[k].entity_index);
    if (vi != van_list_.end()) van_list_.erase(vi);   // round 21: off +0x23C too
    cars_.erase(cars_.begin() + static_cast<std::ptrdiff_t>(k));
    order_dirty_ = true;
}

void TrafficSystem::adopt_gang_car(EntityStore& entities, std::size_t i) {
    const auto& all = entities.all();
    if (!grid_ || i >= all.size()) return;
    const bool gang = listed_gang_car(all[i]), police = listed_police_car(all[i]);
    if (!gang && !police) return;
    for (const Car& c : cars_)
        if (c.entity_index == i) return;
    Car car;
    car.entity_index = static_cast<std::uint32_t>(i);
    car.col = all[i].fine_col;
    car.row = all[i].fine_row;
    car.gang = gang;
    car.police = police;
    fit_seat_timers(car.mv, all[i]);
    cars_.push_back(car);
    order_dirty_ = true;
    if (rmw_) {
        rmw_->add_car();
        rmw_->seat_614E10(*this, entities, cars_.size() - 1, /*fresh=*/true);
    }
}

void TrafficSystem::reseat_gang_car(EntityStore& entities, std::size_t i) {
    if (!rmw_) return;
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].entity_index == i && cars_[k].listed()) {
            rmw_->seat_614E10(*this, entities, k, /*fresh=*/false);
            return;
        }
}

void TrafficSystem::week_reset_gang_car(EntityStore& entities, std::size_t i, IRng& rng,
                                        const VehicleAuxTable* aux) {
    if (!rmw_ || !grid_) return;
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].entity_index == i && cars_[k].listed()) {
            rmw_->reseat_615B90(*this, entities, rng, k, aux);
            return;
        }
}

void TrafficSystem::drop_car(EntityStore& entities, std::size_t i) {
    for (std::size_t k = 0; k < cars_.size(); ++k)
        if (cars_[k].entity_index == i) {
            if (rmw_) rmw_->remove_car(*this, entities, k);
            remove_car_at(k);
            return;
        }
}

void TrafficSystem::sync_gang_cars(EntityStore& entities) {
    const auto& all = entities.all();
    for (std::size_t k = cars_.size(); k-- > 0;) {
        const Car& c = cars_[k];
        if (!c.listed()) continue;
        if (c.entity_index < all.size() &&
            (c.gang ? listed_gang_car(all[c.entity_index]) : listed_police_car(all[c.entity_index])))
            continue;
        if (rmw_) rmw_->remove_car(*this, entities, k);
        remove_car_at(k);
    }
    if (all.size() != synced_n_) {
        for (std::size_t i = synced_n_ < all.size() ? synced_n_ : 0; i < all.size(); ++i)
            if (listed_gang_car(all[i]) || listed_police_car(all[i])) adopt_gang_car(entities, i);
        synced_n_ = all.size();
    }
}

void TrafficSystem::tick(EntityStore& entities, IRng& rng, int tick_scale, RailSystem* trams) {
    if (!grid_ || !rmw_) return;   // no mover: the cars stand
    const bool tp = perf_enabled();
    const auto t0 = std::chrono::steady_clock::now();
    rider_calls_.clear();
    sync_gang_cars(entities);
    if (order_dirty_) rebuild_step_order(entities);
    rmw_->tick(*this, entities, rng, tick_scale, trams);   // Retail's mover (traffic_mover.h)
    if (tp) {
        tperf_.t_cars += tperf_secs(t0);
        ++tperf_.ticks;
    }
}

}  // namespace goc::core
