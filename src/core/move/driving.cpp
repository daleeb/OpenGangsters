#include "core/move/driving.h"
#include "core/orders/order_system.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include "core/entity/crew_list.h"
#include "core/move/traffic.h"
#include "core/move/traffic_mover.h"
#include "core/sim/sim_log.h"

namespace goc::core {
namespace {

// Per-abort "[sim] journey abort:" lines (cause/stage/geometry) on
// top of the always-on cause counters. Opt-in like GOC_SND_DEBUG so the
// weekly digest row stays the default soak surface.
bool drive_debug_enabled() {
    static const bool on = []() {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_DRIVE_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_DRIVE_DEBUG") != nullptr;
#endif
    }();
    return on;
}

// Directed lane shape -> unit direction (traffic.cpp lane model; duplicated
// file-locally so the ambient system's file stays untouched — the two copies
// pin the SAME spec table).
bool lane_direction(std::uint8_t shape, int& dx, int& dy) {
    switch (shape & 0x7F) {
        case 0: case 8: dx = 0; dy = 1; return true;    // south = +row
        case 1: case 9: dx = 0; dy = -1; return true;   // north = -row
        case 2: case 10: dx = -1; dy = 0; return true;  // west  = -col
        case 3: case 11: dx = 1; dy = 0; return true;   // east  = +col
        default: return false;
    }
}

// Vehicle facing from the unit direction (empirical furniture facing order,
// traffic.cpp: f0 = screen-NW, clockwise; +col = NE, +row = SE).
std::uint8_t heading_of(int dx, int dy) {
    if (dx > 0) return 4;
    if (dx < 0) return 12;
    if (dy > 0) return 8;
    if (dy < 0) return 0;
    return 8;
}

// THE parking pattern of the authored stock (every section-14/15 tag-13
// record on all stock scenes): a STRAIGHT
// lane cell, travel axis 48, cross axis 44/52 — the sub_610F50 road-
// placement table ("0/8 -> lane 52, 1/9 -> 44, 2/A -> 52,
// 3/B -> 44", spec axes transposed). The walk-quadrant plane (section 11)
// puts the kerb line at 48, so 44/52 is 4 px inside the carriageway,
// hugging the kerb — a PARKED car sits at the road edge, while the 24/72
// points are the mid-lane DRIVING offsets (parking there was the "car
// parked in the middle of the road" QA report). Facing along the lane.
// Never junction corners, never boulevard/tram-track 54 cells.
bool lane_park_pose(std::uint8_t shape, int& sub_x, int& sub_y,
                    std::uint8_t& facing) {
    int dx = 0, dy = 0;
    if (!lane_direction(shape, dx, dy)) return false;
    const int band = (dy > 0 || dx < 0) ? 52 : 44;
    sub_x = (dx != 0) ? 48 : band;
    sub_y = (dx != 0) ? band : 48;
    facing = heading_of(dx, dy);
    return true;
}

inline std::uint32_t pack_cell(int c, int r) {
    return (static_cast<std::uint32_t>(r) << 16) |
           static_cast<std::uint32_t>(c & 0xFFFF);
}

int cheb(int ac, int ar, int bc, int br) {
    return std::max(std::abs(ac - bc), std::abs(ar - br));
}

bool is_car(const Entity& e) {
    return e.kind == EntityKind::Vehicle && e.raw_tag == 13;
}

// KIT1: a gang's van (a tag-12 0x164 on a gang list: the sections 6-9 loader 0x4474A0 and
// the buy 0x684660 make them). A person drives it as he drives a car (0x4BFEE0 boards the
// list's vehicle whatever its class). Its speed is its own type record 3 (city+9479, [4]): the
// mover reads it (TrafficMoverWorld::type_of: tag 12 -> record 3; 0x610F50 L100 / 0x614E10 L84),
// not car type 0's (gaptraffic r22; the stock bank's [4] is 3 on both).
bool is_gang_van(const Entity& e) {
    return e.kind == EntityKind::Vehicle && e.raw_tag == 12 && e.gang >= 0;
}

// Lane trucks r2: a city van on no gang's list (the +0x23C vans 0x53B0A0 makes, a ledger
// truck once taken, 0x605EB0's new ones). The Export man's +0x154 holds one after his order
// (0x4CB340 @0x4CB54B, never put back), and 0x4C5810 boards whatever that slot names.
bool is_city_van(const Entity& e) {
    return e.kind == EntityKind::Vehicle && e.raw_tag == 12 && e.gang < 0;
}

// The police classes (tags 17..20, World::is_police): the riders World puts
// aboard a squad car and sets down itself.
bool is_police_person(const Entity& e) {
    return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20;
}

// A cell of the ambient lane net, the median refuges (37 / 38 with attr
// bit 0) a street crosses included (TrafficSystem::rebuild_index; 0x5F6880
// drives straight over them). A car caught on one by a save keeps its driver,
// so the load pairs drivers with the same cars as the running game.
bool on_lane_net(const Cell* c) {
    if (TrafficSystem::drivable(c)) return true;
    return c != nullptr && c->type == 0 && (c->shape == 37 || c->shape == 38) &&
           (c->attr & 1u) != 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// Load-time seeding
// ---------------------------------------------------------------------------

std::vector<std::uint32_t> DrivingSystem::legacy_driver_cars(const EntityStore& entities,
                                                            const CityGrid& grid) {
    // The pre-v96 seeding's walk (seed_ambient_drivers): every neutral tag-13 car with no
    // driver link standing on the lane net, in store order; parked scenery had none.
    std::vector<std::uint32_t> cars;
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_car(e) || e.gang >= 0) continue;   // gang cars: garage model
        if (e.driver_index1 != 0) continue;
        if (!on_lane_net(grid.at(e.fine_col, e.fine_row))) continue;
        cars.push_back(static_cast<std::uint32_t>(i));
    }
    return cars;
}

Entity DrivingSystem::legacy_driver(std::uint32_t car_idx, const Entity& car) {
    // The pre-v96 synthetic driver (the buy-vehicle executors' driver pattern, a tag-12
    // walker riding hidden for the car's whole life). Retail has no such person.
    Entity d;
    d.id = 0xFDC00000u + car_idx;
    d.kind = EntityKind::Person;
    d.raw_tag = 12;
    d.source_section = kSeedSource;
    d.gang = -1;
    d.fine_col = car.fine_col;
    d.fine_row = car.fine_row;
    d.sub_x = car.sub_x;
    d.sub_y = car.sub_y;
    d.sprite_row = 8;   // walker sprite family {8,16,17,18}; never drawn
    d.aboard = true;
    d.vehicle_index1 = car_idx + 1;
    return d;
}

bool DrivingSystem::ambient_traffic(const Entity& e, const CityGrid& grid) {
    // TrafficSystem::bind's adoption (neutral tag 12 / 13, not the police fleet) less the
    // parked scenery anchor() leaves off the roadway.
    if (e.kind != EntityKind::Vehicle || (e.raw_tag != 13 && e.raw_tag != 12)) return false;
    if (e.gang >= 0 || TrafficSystem::police_vehicle(e)) return false;
    return on_lane_net(grid.at(e.fine_col, e.fine_row));
}


bool DrivingSystem::hq_parking_cell(const EntityStore& entities, const CityGrid& grid,
                                    int col, int row, int& out_col, int& out_row,
                                    int* last_col, int* last_row, const TrafficMoverWorld* claims) {
    // 0x6161E0: both lanes test +0x2C bits 5-7, including a
    // reservation with no body on the cell. Before mover bind use placements.
    std::vector<std::uint32_t> veh_cells;
    if (!claims)
        for (const Entity& e : entities.all())
            if (e.kind == EntityKind::Vehicle && e.alive)
                veh_cells.push_back(pack_cell(e.fine_col, e.fine_row));
    auto claimed = [&](int c, int r) {
        if (claims) return (claims->claims_at_cell(c, r) & 0xE0u) != 0;
        const std::uint32_t key = pack_cell(c, r);
        return std::find(veh_cells.begin(), veh_cells.end(), key) != veh_cells.end();
    };
    // 0x6161E0 LABEL_109: +0x4A (0 on a new car, 0x60FCA0) -> v55 = 0, v57 = -1.
    int last_c = col, last_r = row;
    const bool hit =
        parking_spiral(grid, col, row, 0, -1, claimed, out_col, out_row, last_c, last_r);
    if (last_col) *last_col = last_c;
    if (last_row) *last_row = last_r;
    return hit;
}

bool DrivingSystem::park_new_car_at_hq(const EntityStore& entities, const CityGrid& grid,
                                       int hq_col, int hq_row, Entity& car, IRng* rng,
                                       const TrafficMoverWorld* claims) {
    // vt+0x3C (0x5FA380 -> 0x614E10) with the command's +0x2D0: the 0x6161E0 spiral from
    // the HQ, then the subs and +0x4A by the lane code (seed_gang_garages' Y4 arm).
    int c = 0, r = 0, lc = hq_col, lr = hq_row;
    const bool hit = hq_parking_cell(entities, grid, hq_col, hq_row, c, r, &lc, &lr, claims);
    if (!hit) {
        if (grid.fix_original_bugs()) return false;
        // 0x614E10 L53 ignores the return; v29 / v30 is the last position.
        c = lc;
        r = lr;
    }
    const Cell* cell = (c >= 0 && r >= 0)
                           ? grid.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r))
                           : nullptr;
    if (!cell) return false;   // off the map: retail's null-cell read (L60); caller's stand-in
    int sx = 48, sy = 48;
    std::uint8_t face = car.facing;
    int pose_sx = 0, pose_sy = 0;
    std::uint8_t pose_face = 0;
    if (lane_park_pose(cell->shape, pose_sx, pose_sy, pose_face)) {
        sx = pose_sx;
        sy = pose_sy;
        face = pose_face;
    }   // any other code (L87 default): the start's subs 48 / 48, +0x4A unchanged
    car.fine_col = static_cast<std::uint16_t>(c);
    car.fine_row = static_cast<std::uint16_t>(r);
    car.sub_x = static_cast<std::int8_t>(sx);
    car.sub_y = static_cast<std::int8_t>(sy);
    car.facing = face;
    if (rng) (void)rng->next_u32();   // 0x614E10 L170: rand(0x2F3) -> +0x60 bit 7
    return true;
}

std::size_t DrivingSystem::seed_gang_garages(
    EntityStore& entities, const CityGrid& grid,
    const std::vector<GangDef>& gangs, const std::vector<int>& stock_counts,
    int min_garage, bool model_zero, bool hq_spiral,
    const std::vector<std::vector<AuthoredCar>>* authored, IRng* rng, int max_garage) {
    std::size_t spawned = 0;
    // Cells already carrying a vehicle are not parking candidates.
    std::vector<std::uint32_t> veh_cells;
    for (const Entity& e : entities.all())
        if (e.kind == EntityKind::Vehicle)
            veh_cells.push_back(pack_cell(e.fine_col, e.fine_row));
    auto occupied = [&](int c, int r) {
        const std::uint32_t key = pack_cell(c, r);
        for (std::uint32_t v : veh_cells)
            if (v == key) return true;
        return false;
    };
    for (std::size_t g = 0; g < gangs.size(); ++g) {
        const GangDef& gd = gangs[g];
        if (!gd.active || gd.hq_col < 0 || gd.hq_row < 0) continue;
        // Already-authored gang cars count toward the garage.
        int have = 0;
        for (const Entity& e : entities.all())
            if (is_car(e) && e.gang == static_cast<int>(g)) ++have;
        int want = (g < stock_counts.size()) ? stock_counts[g] : 0;
        if (want < min_garage) want = min_garage;   // staged task-46 top-up (min garage)
        if (want > max_garage) want = max_garage;   // the staged rule's ceiling (none now)
        int need = want - have;
        const std::vector<AuthoredCar>* list =
            (authored && g < authored->size()) ? &(*authored)[g] : nullptr;
        std::size_t kth = 0;   // this gang's seeded cars so far (the list entry)
        auto place = [&](int c, int r, int sx, int sy, std::uint8_t face, std::uint8_t gap54 = 0) {
            Entity e;
            e.id = 0xFDA00000u + static_cast<std::uint32_t>(g * 16 + spawned);
            e.kind = EntityKind::Vehicle;
            e.raw_tag = 13;
            e.source_section = kSeedSource;
            e.gang = static_cast<int>(g);
            e.type_index = static_cast<std::uint16_t>(model_zero ? 0 : need % 3);
            e.sprite_row = (e.type_index == 0) ? 9 : (e.type_index == 1) ? 14 : 13;
            // KIT1: the k-th entry of the gang's authored list (0x4474A0: tag 12 -> a 0x164
            // van, 13 -> a 0x168 car whose vt+0x20 reads the +0x164 model byte).
            if (list && kth < list->size()) {
                const AuthoredCar& a = (*list)[kth];
                e.raw_tag = a.tag;
                e.type_index = a.tag == 13 ? a.model : 0;
                e.sprite_row = a.sprite_row;
                // 0x4474A0 constructs the car, THEN loads its PCORE. Both
                // 0x5FA1D0 L18 and 0x606030 L13 call 0x610430, replacing
                // the ctor's rand(0x2EB) nibble before vt+0x3C. No session draw.
                gap54 = a.gap54;
            }
            ++kth;
            e.fine_col = static_cast<std::uint16_t>(c);
            e.fine_row = static_cast<std::uint16_t>(r);
            e.sub_x = static_cast<std::int8_t>(sx);
            e.sub_y = static_cast<std::int8_t>(sy);
            e.facing = face;
            e.ctor_gap54 = gap54;
            entities.add(e);
            veh_cells.push_back(pack_cell(c, r));
            ++spawned;
            --need;
        };
        // Y4 ((3)): a generated city's starting cars, as 0x6CC190's first loop
        // parks each new 0x168 car: vt+0x3C (0x5FA380 -> 0x614E10) with the command's +0x2D0,
        // the HQ position (0x6566A0 L890), whose 0x6161E0 spiral picks the cell; 0x614E10
        // then sets the subs and +0x4A by the lane code (0/8 (52, 48) n/2, 1/9 (44, 48) 0,
        // 2/A (48, 52) 3n/4, 3/B (48, 44) n/4: lane_park_pose's pose) and the cell's bit 0x80.
        // No cell in 10,000 steps (retail parks off the walk's end): the lane berth (CHOICE).
        // No break on a miss (0x614E10 parks at the spiral's last position), and one
        // rand(0x2F3) per car. Only an off-map last position (retail crashes) falls to the berths.
        // 0x6CC190 news each car (0x403B9D -> 0x60FCA0:
        // rand(0x2EB), +0x54 bits 3-6) before vt+0x3C (0x614E10's rand(0x2F3)). The authored-list
        // cars (0x4474A0: the saved nibble, see place) and the berth stand-in draw nothing from rng.
        while (hq_spiral && need > 0) {
            Entity tmp;
            const std::uint8_t gap54 = rng ? ctor_gap54_of(rng->next_u32()) : std::uint8_t{0};
            if (!park_new_car_at_hq(entities, grid, gd.hq_col, gd.hq_row, tmp, rng)) break;
            place(tmp.fine_col, tmp.fine_row, tmp.sub_x, tmp.sub_y, tmp.facing, gap54);
        }
        // Berths: deterministic spiral around the HQ over STRAIGHT lane
        // cells, parked at the kerb-side band facing along the lane — the
        // authored stock's exact pattern (every section-14/15 tag-13
        // record: lane cell, subs {48, 44|52}, facing = lane heading; the
        // original parks bought cars at the HQ road node, task 46
        // §9-46). Kerb bulbs, medians and boulevard 54 cells are NOT berths.
        for (int rad = 1; rad <= 12 && need > 0; ++rad) {
            for (int dy = -rad; dy <= rad && need > 0; ++dy) {
                for (int dx = -rad; dx <= rad && need > 0; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad)
                        continue;
                    const int c = gd.hq_col + dx, r = gd.hq_row + dy;
                    const Cell* cell =
                        (c >= 0 && r >= 0)
                            ? grid.at(static_cast<std::uint32_t>(c),
                                      static_cast<std::uint32_t>(r))
                            : nullptr;
                    if (!TrafficSystem::drivable(cell)) continue;
                    int sx = 0, sy = 0;
                    std::uint8_t face = 0;
                    if (!lane_park_pose(cell->shape, sx, sy, face))
                        continue;   // corners / boulevard 54: no berth
                    if (occupied(c, r)) continue;
                    place(c, r, sx, sy, face);
                }
            }
        }
    }
    return spawned;
}

// ---------------------------------------------------------------------------
// Binding (transient state rebuild — load + save-restore)
// ---------------------------------------------------------------------------

const char* DrivingSystem::abort_cause_name(int cause) {
    static const char* kNames[kAbortCauseCount] = {
        "rider-lost", "car-lost",         "walk-overdue",
        "trip-overdue", "walk-unroutable", "stale-ids"};
    return (cause >= 0 && cause < kAbortCauseCount) ? kNames[cause] : "?";
}

bool DrivingSystem::debug_enabled() { return drive_debug_enabled(); }

void DrivingSystem::count_abort(int cause, const Journey& j,
                                const EntityStore& entities) {
    ++journeys_aborted;
    if (cause >= 0 && cause < kAbortCauseCount) ++abort_causes[cause];
    if (!drive_debug_enabled()) return;
    const auto& all = entities.all();
    const Entity* p =
        (j.person1 > 0 && j.person1 <= all.size()) ? &all[j.person1 - 1] : nullptr;
    const Entity* car =
        (j.car1 > 0 && j.car1 <= all.size()) ? &all[j.car1 - 1] : nullptr;
    sim_log("journey abort: %s stage %d age %d person (%d,%d) car (%d,%d) "
            "dest (%u,%u)",
            abort_cause_name(cause), static_cast<int>(j.stage), j.ticks,
            p ? p->fine_col : -1, p ? p->fine_row : -1,
            car ? car->fine_col : -1, car ? car->fine_row : -1, j.dest_col,
            j.dest_row);
}

void DrivingSystem::bind(EntityStore& entities, const CityGrid& grid) {
    grid_ = &grid;
    route_dirty_ = true;
    journeys_.clear();
    journeys_started = journeys_completed = journeys_aborted = 0;
    journeys_recalled = 0;
    for (int c = 0; c < kAbortCauseCount; ++c) abort_causes[c] = 0;
    driverless_moves = 0;
    rebuild_river();

    auto& all = entities.all_mutable();
    // Bindings are transient: reset (the v13 overlay restores the journeys' riders).
    // (GOCS v96): no driver is paired with the ambient traffic;
    // retail's 0x53B0A0 cars carry no person and move themselves (0x7125C0).
    for (Entity& e : all) {
        if (e.kind == EntityKind::Person) {
            e.aboard = false;
            e.vehicle_index1 = 0;
        } else if (e.kind == EntityKind::Vehicle) {
            e.driver_index1 = 0;
        }
    }
    // The cars a person drives: the gang fleets and the parked neutral cars. The
    // raid-squad police fleet is driven by the squad ride and never sampled for driverless
    // moves (it only ever moves under its ride journey's driver); the ambient traffic
    // moves itself and is not ours either.
    veh_indices_.clear();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!(is_car(e) || is_gang_van(e)) || TrafficSystem::police_vehicle(e))
            continue;
        if (ambient_traffic(e, grid)) continue;
        veh_indices_.push_back(static_cast<std::uint32_t>(i));
    }
    veh_prev_pos_.assign(veh_indices_.size(), 0xFFFFFFFFu);
}

void DrivingSystem::adopt_car(const EntityStore& entities, std::size_t i) {
    // KIT1: a gang car built at run time (World::mint_gang_car) joins the fleet bind() would
    // list for it (it is the store's last entity, so bind's store order is kept).
    const auto& all = entities.all();
    if (i >= all.size() || !(is_car(all[i]) || is_gang_van(all[i]))) return;
    if (all[i].gang < 0) return;
    veh_indices_.push_back(static_cast<std::uint32_t>(i));
    veh_prev_pos_.push_back(0xFFFFFFFFu);
}

void DrivingSystem::rebuild_river() {
    route_dirty_ = false;
    if (!grid_) return;
    river_ = RiverCourse::from_grid(*grid_);   // (0x606540 table)
}

bool DrivingSystem::car_called(std::uint32_t car1) const {
    if (!traffic_ || car1 == 0) return false;
    const auto& calls = traffic_->rider_calls();
    return std::find(calls.begin(), calls.end(), car1 - 1) != calls.end();
}

// ---------------------------------------------------------------------------
// The order-travel hook (0x4BFE00)
// ---------------------------------------------------------------------------

bool DrivingSystem::riding(std::size_t person_index) const {
    const std::uint32_t p1 = static_cast<std::uint32_t>(person_index) + 1;
    for (const Journey& j : journeys_)
        if (j.person1 == p1) return true;
    return false;
}

int DrivingSystem::car_goal_sub_state(std::size_t person_index, std::uint32_t* car1) const {
    const std::uint32_t p1 = static_cast<std::uint32_t>(person_index) + 1;
    for (const Journey& j : journeys_) {
        if (j.person1 != p1) continue;
        if (car1) *car1 = j.car1;
        switch (j.stage) {
            case Journey::Stage::Board: return 1;
            case Journey::Stage::Drive: return 2;
            case Journey::Stage::Alight: return 3;
            default: return 0;
        }
    }
    if (car1) *car1 = 0;
    return 0;
}

bool DrivingSystem::fetching(std::size_t person_index) const {
    const std::uint32_t p1 = static_cast<std::uint32_t>(person_index) + 1;
    for (const Journey& j : journeys_)
        if (j.person1 == p1) return j.stage == Journey::Stage::WalkToCar;
    return false;
}

void DrivingSystem::end_ride(EntityStore& entities, std::size_t person_index,
                             MovementSystem& movement) {
    const auto p1 = static_cast<std::uint32_t>(person_index) + 1;
    auto& all = entities.all_mutable();
    for (std::size_t k = 0; k < journeys_.size(); ++k) {
        const Journey& j = journeys_[k];
        if (j.person1 != p1) continue;
        if (j.car1 > 0 && j.car1 <= all.size() && all[j.car1 - 1].driver_index1 == p1)
            all[j.car1 - 1].driver_index1 = 0;
        all[person_index].vehicle_index1 = 0;
        all[person_index].aboard = false;
        movement.cancel_goto(person_index);
        ++journeys_recalled;   // r17b: the rider's goal ended (order replaced / reset), counted
        journeys_.erase(journeys_.begin() + static_cast<std::ptrdiff_t>(k));
        return;
    }
}

void DrivingSystem::unlink_staff_rider(EntityStore& entities, std::size_t person_index,
                                      std::size_t car_index) {
    auto& all = entities.all_mutable();
    if (person_index >= all.size() || car_index >= all.size()) return;
    Entity& p = all[person_index];
    // The car's +28 list holds riders, not people still approaching the door.
    if (!p.aboard || p.vehicle_index1 != car_index + 1) return;
    Entity& car = all[car_index];
    if (car.driver_index1 == person_index + 1) car.driver_index1 = 0;
    p.aboard = false;
    p.vehicle_index1 = 0;
    for (auto it = journeys_.begin(); it != journeys_.end(); ++it) {
        if (it->person1 != person_index + 1 || it->car1 != car_index + 1) continue;
        // Keep the mover's part of a driver trip. A passenger owns no mover.
        if (it->stage == Journey::Stage::Drive && !it->co_rider && !it->squad_head1) {
            it->person1 = 0;
        } else {
            count_abort(kAbortRiderLost, *it, entities);
            journeys_.erase(it);
        }
        break;
    }
}

bool DrivingSystem::reset_trip(EntityStore& entities, std::size_t person_index,
                               MovementSystem& movement) {
    const auto p1 = static_cast<std::uint32_t>(person_index) + 1;
    auto& all = entities.all_mutable();
    if (person_index >= all.size()) return false;
    Entity& p = all[person_index];
    bool ended = false;
    for (std::size_t k = 0; k < journeys_.size(); ++k) {
        Journey& j = journeys_[k];
        if (j.person1 != p1) continue;
        const bool car_ok = j.car1 > 0 && j.car1 <= all.size();
        const bool limbo = car_ok && car_in_limbo(all[j.car1 - 1]);
        if (car_ok && all[j.car1 - 1].driver_index1 == p1) all[j.car1 - 1].driver_index1 = 0;
        ended = true;
        // Lane squads r11: a squad man's goal is his own (the head's trip is the head's); his
        // end is just his goal gone, never a riderless trip.
        if (car_ok && !limbo && j.stage == Journey::Stage::Drive && j.squad_head1 == 0) {
            // 0x460300 deletes the order (and with it the goal-10 in phase 2); the car is
            // not touched, so it keeps its target and route on the mover, is still ticked
            // from its list and parks alone (0x6121F0 case 2). Riderless: person1 0.
            j.person1 = 0;   // counted when the trip finishes: completed (or reset if removed)
        } else {
            ++journeys_reset;
            ++journeys_recalled;   // r17b: the order died (0x460300): a dropped trip is counted
            // WalkToCar / Board: the car never got a target (0x617010 runs at phase 1's
            // end, 0x4C3DD0 L756); a door request already made still opens. Alight: the
            // car stands parked at its target. A limbo car's frozen trip ends with no
            // continuation (it is never ticked).
            if (car_ok && !limbo && j.stage == Journey::Stage::Alight && j.squad_head1 == 0)
                park_car_half(j, entities);
            journeys_.erase(journeys_.begin() + static_cast<std::ptrdiff_t>(k));
        }
        break;
    }
    p.vehicle_index1 = 0;
    p.aboard = false;
    movement.cancel_goto(person_index);
    return ended;
}

void DrivingSystem::end_car_week(EntityStore& entities, std::size_t car_index,
                                 MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (car_index >= all.size()) return;
    const auto c1 = static_cast<std::uint32_t>(car_index) + 1;
    for (std::size_t k = journeys_.size(); k-- > 0;) {
        const Journey& j = journeys_[k];
        if (j.car1 != c1) continue;
        if (j.person1 != 0 && j.person1 <= all.size()) {
            Entity& p = all[j.person1 - 1];
            p.vehicle_index1 = 0;
            p.aboard = false;
            movement.cancel_goto(j.person1 - 1);
        }
        ++journeys_reset;
        ++journeys_recalled;   // r17b: a dropped trip is counted
        journeys_.erase(journeys_.begin() + static_cast<std::ptrdiff_t>(k));
    }
    all[car_index].driver_index1 = 0;
}

bool DrivingSystem::cancel_stale_fetch(std::size_t person_index,
                                       std::uint16_t dest_col,
                                       std::uint16_t dest_row,
                                       EntityStore& entities,
                                       MovementSystem& movement) {
    const auto p1 = static_cast<std::uint32_t>(person_index) + 1;
    for (std::size_t k = 0; k < journeys_.size(); ++k) {
        Journey& j = journeys_[k];
        if (j.person1 != p1) continue;
        if (j.stage != Journey::Stage::WalkToCar) return false;  // committed
        if (j.dest_col == dest_col && j.dest_row == dest_row)
            return false;   // this order's own fetch: keep walking to it
        auto& all = entities.all_mutable();
        if (j.person1 <= all.size()) all[j.person1 - 1].vehicle_index1 = 0;
        if (j.car1 > 0 && j.car1 <= all.size() &&
            all[j.car1 - 1].driver_index1 == p1)
            all[j.car1 - 1].driver_index1 = 0;   // release the reservation
        movement.cancel_goto(person_index);
        ++journeys_recalled;
        if (drive_debug_enabled())
            sim_log("journey recall: #%zu fetch for (%u,%u) dropped "
                    "(re-tasked to (%u,%u))",
                    person_index, j.dest_col, j.dest_row, dest_col, dest_row);
        journeys_.erase(journeys_.begin() + static_cast<std::ptrdiff_t>(k));
        return true;
    }
    return false;
}

bool DrivingSystem::maybe_start_journey(EntityStore& entities,
                                        std::size_t person_index,
                                        std::uint16_t dest_col,
                                        std::uint16_t dest_row,
                                        MovementSystem& movement) {
    if (!grid_) return false;
    if (route_dirty_) rebuild_river();
    auto& all = entities.all_mutable();
    if (person_index >= all.size()) return false;
    Entity& p = all[person_index];
    // Stage 3: a command held standing keeps his goals, his rides
    // with them (0x4616D0 skips class 30); the escorted man does not drive.
    if (p.kind != EntityKind::Person || !p.on_map() || (p.arrested && !p.held_standing))
        return false;
    if (p.gang < 0) return false;   // civilians own no cars
    if (riding(person_index)) return false;
    if (dest_col == 0xFFFF) return false;

    // The person's car (retail person+0xAC / +0x154), staged: the nearest
    // free gang car within kFetchDistCells (the schedule's team-car attach
    // as a proximity pick — no destination-dependent filter: retail tests
    // ITS car against the destination, below).
    // Candidates must be REACHABLE on foot — a car whose kerb ring
    // sits in another walk component (bridge-cut riverbank, fenced yard)
    // used to start a journey whose walk leg could only give-up/re-issue
    // until the watchdog killed it. The component check is O(1); the
    // boarding spot the walk leg targets is resolved per candidate the
    // same way the walk leg does below.
    const auto board_spot = [&](const Entity& c, int& wc, int& wr) {
        wc = c.fine_col;
        wr = c.fine_row;
        if (movement.walkable(wc, wr)) return true;
        for (int rad = 1; rad <= 2; ++rad)
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(c.fine_col + dx, c.fine_row + dy)) {
                        wc = c.fine_col + dx;
                        wr = c.fine_row + dy;
                        return true;
                    }
                }
        return false;
    };
    // The walk leg starts from the person's own (possibly stepped-out)
    // walkable anchor; off-pavement starts resolve like the pocket exit.
    int pc = p.fine_col, pr = p.fine_row;
    if (!movement.walkable(pc, pr)) {
        bool out = false;
        for (int rad = 1; rad <= 2 && !out; ++rad)
            for (int dy = -rad; dy <= rad && !out; ++dy)
                for (int dx = -rad; dx <= rad && !out; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(p.fine_col + dx, p.fine_row + dy)) {
                        pc = p.fine_col + dx;
                        pr = p.fine_row + dy;
                        out = true;
                    }
                }
        if (!out) return false;   // sealed building: the executor handles it
    }
    std::size_t best_car = SIZE_MAX;
    bool co_rider = false;
    {
        // (lane teamsched): the gangster's travel 0x4C5810 boards his own car slot
        // +0x154 (this[85]) and walks without one; nothing in it reads a
        // gang list or a distance to other cars. The slot's writers are the commit's deal
        // 0x49C530 and the group head's copy in 0x495C00 (World::deal_team_cars /
        // team_handout); a hood riding his head's car is 0x6F22D0 case 0xA (start_crew_riders).
        // Reduction kept (named, as the lawyer's own-car travel below): the walk-component
        // test stays (the recode's walk leg to an unreachable car would only re-issue;
        // retail has no reachability test either, its walker would stand at a failed
        // 0x564060). A car another man holds IS taken (r24, below).
        // Only a 0x160 team-class record (class 28 / 31) has the field; a 0xCC hood walks.
        const std::uint32_t s1 = p.raw_tag == 28 || p.raw_tag == 31 ? p.car_slot1 : 0;
        if (s1 == 0 || s1 > all.size()) return false;   // no car: walk
        const Entity& c = all[s1 - 1];
        // The slot may name a city van (the Export's, left there by 0x4CB340 ph1).
        if (!(is_car(c) || is_gang_van(c) || is_city_van(c)) || !c.alive) return false;   // gone: walk
        // Lane gaptraffic r24 ((i); 0x4C5810, 0x4C5940): retail
        // tests no driver. A car another man holds is taken all the same: he boards as a second
        // rider and his 0x617010 replaces the trip (Journey::co_rider).
        co_rider = c.driver_index1 != 0;
        int wc = 0, wr = 0;
        if (!board_spot(c, wc, wr)) return false;
        if (!movement.reachable(pc, pr, wc, wr)) return false;
        best_car = s1 - 1;
    }
    if (best_car == SIZE_MAX) return false;   // no car: walk (0x4BFE00 :+0)
    int wc = 0, wr = 0;
    if (!board_spot(all[best_car], wc, wr)) return false;
    return stage_journey(entities, person_index, best_car, pc, pr, wc, wr, dest_col, dest_row,
                         movement, co_rider);
}

bool DrivingSystem::stage_journey(EntityStore& entities, std::size_t person_index,
                                  std::size_t car_index, int pc, int pr, int wc, int wr,
                                  std::uint16_t dest_col, std::uint16_t dest_row,
                                  MovementSystem& movement, bool co_rider) {
    if (fix_original_bugs_ && co_rider) return false;
    auto& all = entities.all_mutable();
    Entity& p = all[person_index];
    Entity& car = all[car_index];

    // The 0x4BFE00 gate (disasm 0x4BFE14..0x4BFE9C). Fine-unit deltas from
    // the destination (sub_60AC90 / sub_60ACC0: 96*dcell - sub + sub'); the
    // destination is taken at its cell centre (sub 48). The order executors
    // hand in the walk anchor beside a built target — retail's execs do the
    // same: 21 of the 26 0x4C5810 callers turn a built target into its
    // street door (0x607530 / 0x6071E0) before BeginTravel, so the
    // built-cell short-circuit only applies to unconverted targets.
    if (!vehicle_wanted(p, car, dest_col, dest_row)) return false;   // walk

    Journey j;
    j.person1 = static_cast<std::uint32_t>(person_index) + 1;
    j.car1 = static_cast<std::uint32_t>(car_index) + 1;
    j.dest_col = dest_col;
    j.dest_row = dest_row;
    j.co_rider = co_rider;
    // No target here: retail hands the destination to the car's mover when the
    // driver boards (0x4C3DD0 @0x4C457D -> 0x617010), at the Board stage's end.

    // Step out of a building first (the executors' pocket-ring exit) — onto
    // the walkable anchor the candidate scan validated reachability from.
    // Stage 2 (lane gaps1to1 r5): a building whose door the scan finds is
    // walked out of: 0x4BFEE0's walk-to-door is 0x401B5E = 0x568870 case 0 -> 0x564060, whose
    // start arm walks him to the door point first (L74; MovementSystem's exiting leg), so no
    // set-down. A building with no door keeps the set-down (REDUCTION, named: 0x564060 then
    // routes from inside the building, which the recode's planner cannot).
    if (!movement.walkable(p.fine_col, p.fine_row) &&
        !movement.door_start(p.fine_col, p.fine_row)) {
        p.fine_col = static_cast<std::uint16_t>(pc);
        p.fine_row = static_cast<std::uint16_t>(pr);
        p.sub_x = 48;
        p.sub_y = 48;
    }
    // Walk leg to the car (0x4BFEE0's walk-to-door) — the boarding spot the
    // candidate scan resolved (car cell, or its kerb ring).
    // (0x4C5940, 0x4BFEE0, 0x75ED20): the door is picked NOW (0x615410 on his own
    // Pos, the cursor moving on) and he walks to its point 0x615140; the Board stage starts when
    // that walk is spent. Without a part table, or with the door point off the pavement or out of
    // reach, he walks to the board spot as before (REDUCTION, named: the recode's walkers do not
    // stand on the road cells a door point falls on).
    if (tick_aux_ && tick_aux_->ready() && aux_vehicle(car) && !is_police_person(p)) {
        j.door = aux_pick_door(car, p, *tick_aux_);
        const DoorPoint d = door_point_615140(car, j.door, *tick_aux_);
        if (d.col >= 0 && d.row >= 0 && movement.walkable(d.col, d.row) &&
            movement.reachable(pc, pr, d.col, d.row)) {
            wc = d.col;
            wr = d.row;
            j.door_walk = true;
        }
    }
    movement.ensure_agent(person_index);
    if (!push_board_walk(j, p, car, wc, wr, movement)) return false;

    // Reservation = the schedule's car-to-team attach (flags84|=4 on buy):
    // the car is assigned before anyone sits in it.
    if (!co_rider) car.driver_index1 = j.person1;   // a second rider reserves nothing (r24)
    p.vehicle_index1 = j.car1;
    journeys_.push_back(j);
    ++journeys_started;
    start_crew_riders(entities, person_index, movement);
    return true;
}

// (0x4C5940): the head's embark gives every man of his +0x114 list a goal 10 of
// his own, in list order, wherever he is: his door (0x615410 on the HEAD's Pos, the cursor moving
// on), his walk to its point (0x564060 from his own Pos). The man's journey is the squad man's
// (start_squad_man_ride: boards when that walk is spent, hides, rides, steps out at his own door
// at the arrival). REDUCTION: custody, dead and detached men have no live rider. The
// separate Kidnap captive check follows the member scan in men_waiting_board.
void DrivingSystem::start_crew_riders(EntityStore& entities, std::size_t head_index,
                                      MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (head_index >= all.size() || is_police_person(all[head_index])) return;
    const std::uint32_t head1 = static_cast<std::uint32_t>(head_index) + 1;
    // The +0x114 list's order (crew_list: insertion order, GOCS v285), then any follower of the
    // order system's squad the list does not name (REDUCTION, named: the recode's followers are
    // the squad, a man outside it is on his own business and gets no goal).
    std::vector<std::uint32_t> men = crew_list(all, head1);
    men.erase(std::remove_if(men.begin(), men.end(),
                             [&](std::uint32_t m1) { return all[m1 - 1].squad_leader1 != head1; }),
              men.end());
    for (const std::uint32_t m1 : all[head_index].squad)
        if (std::find(men.begin(), men.end(), m1) == men.end()) men.push_back(m1);
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size() || all[m1 - 1].squad_leader1 != head1) continue;
        (void)start_squad_man_ride(entities, m1 - 1, head_index, movement);
    }
}

// The head's alight waits for his men (0x4C3DD0): any rider journey of his still open.
bool DrivingSystem::men_waiting_alight(std::uint32_t head1) const {
    for (const Journey& j : journeys_)
        if (j.squad_head1 == head1 && j.squad_head1 != 0) return true;
    return false;
}

// (lane police2): the lawyer's travel. 0x75EC00 (thunk 0x405718; callers 0x75E0E0,
// 0x75F940, 0x75FFF0) reads his car slot this[59] (+0xEC): with a car, when 0x6064C0 (the dest a
// building, type 1..11) fails or he stands more than 1800 from the dest on an axis, a car more
// than 1800 from the dest on an axis drives (0x40852B = 0x75ED20); so does 0x606670 (the river);
// else the walk 0x401B5E. 0x75ED20 builds the type-10 goal on THAT car (+8 = this[59], +16 the
// order's dest, +22 the seat 0x615410), and walks him to the seat's point 0x615140 wherever the car
// stands. The slot is a single pointer: Give vehicle's lawyer arm (0x683F10 -> 0x4086E3 =
// 0x531CF0) unlinks the garage car and stores it at +0xEC over the old one; the recode keeps his
// cars by car_holder1, so the slot is the last one given (the highest car_seq). Reduction kept
// (named): the walk-component test stays (the recode's walk leg to an unreachable car would
// only re-issue). Lane gaptraffic r25: 0x75ED20 tests no driver (the goal's +8 :=
// this[59], then the door and the walk), so a car another man holds is taken all the same: he
// boards as a second rider (Journey::co_rider, as the gangster's travel since r24).
bool DrivingSystem::maybe_start_own_car_journey(EntityStore& entities, std::size_t person_index,
                                                std::uint16_t dest_col, std::uint16_t dest_row,
                                                MovementSystem& movement) {
    if (!grid_) return false;
    if (route_dirty_) rebuild_river();
    auto& all = entities.all_mutable();
    if (person_index >= all.size()) return false;
    const Entity& p = all[person_index];
    if (p.kind != EntityKind::Person || !p.on_map() || (p.arrested && !p.held_standing))
        return false;
    if (p.gang < 0 || riding(person_index) || dest_col == 0xFFFF) return false;
    const auto me1 = static_cast<std::uint32_t>(person_index) + 1;
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& c = all[i];
        if (!(is_car(c) || is_gang_van(c)) || !c.alive || c.gang != p.gang ||
            c.car_holder1 != me1)
            continue;
        if (car == SIZE_MAX || c.car_seq > all[car].car_seq) car = i;
    }
    if (car == SIZE_MAX) return false;   // no car in the slot: the walk
    const bool co_rider = all[car].driver_index1 != 0 && all[car].driver_index1 != me1;   // r25
    const auto walkable_near = [&](int c0, int r0, int& oc, int& orow) {
        oc = c0;
        orow = r0;
        if (movement.walkable(oc, orow)) return true;
        for (int rad = 1; rad <= 2; ++rad)
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(c0 + dx, r0 + dy)) {
                        oc = c0 + dx;
                        orow = r0 + dy;
                        return true;
                    }
                }
        return false;
    };
    int pc = 0, pr = 0, wc = 0, wr = 0;
    if (!walkable_near(p.fine_col, p.fine_row, pc, pr)) return false;
    if (!walkable_near(all[car].fine_col, all[car].fine_row, wc, wr)) return false;
    if (!movement.reachable(pc, pr, wc, wr)) return false;   // (named above)
    return stage_journey(entities, person_index, car, pc, pr, wc, wr, dest_col, dest_row,
                         movement, co_rider);
}

// The 0x4BFE00 gate above, and the police squad's move 0x744A70 (disasm
// 0x744A84..0x744B0C), which is the same test: a vehicle goal when the car is
// more than 1800 fine units (0x708) from the destination on an axis (unless the
// destination is a building the walker already stands within 1800 of), or when
// walker and destination are on opposite river banks (0x606670); else a walk.
bool DrivingSystem::vehicle_wanted(const Entity& p, const Entity& car, int dest_col,
                                   int dest_row, int sub_x, int sub_y) const {
    if (!grid_) return false;
    const auto dx_from_dest = [&](const Entity& e) {
        return std::abs(96 * (static_cast<int>(e.fine_col) - dest_col) -
                        sub_x + e.sub_x);
    };
    const auto dy_from_dest = [&](const Entity& e) {
        return std::abs(96 * (static_cast<int>(e.fine_row) - dest_row) -
                        sub_y + e.sub_y);
    };
    const Cell* dcell = grid_->at(static_cast<std::uint32_t>(dest_col),
                                   static_cast<std::uint32_t>(dest_row));
    const bool dest_built = dcell && dcell->type >= 1 && dcell->type <= 11;
    const bool near_target = dest_built && dx_from_dest(p) <= kDriveDistUnits &&
                             dy_from_dest(p) <= kDriveDistUnits;
    bool drive = false;
    if (!near_target && (dx_from_dest(car) > kDriveDistUnits ||
                         dy_from_dest(car) > kDriveDistUnits))
        drive = true;   // the car is far from the destination: vehicle goal
    // 0x606670 (sub_408A3F): opposite river banks -> vehicle goal.
    if (!drive && river_.opposite_banks(p.fine_col, p.fine_row, dest_col,
                                        dest_row))
        drive = true;
    return drive;
}

bool DrivingSystem::start_squad_ride(EntityStore& entities,
                                     std::size_t person_index,
                                     std::size_t car_index,
                                     std::uint16_t dest_col,
                                     std::uint16_t dest_row,
                                     MovementSystem& movement) {
    if (!grid_) return false;
    if (route_dirty_) rebuild_river();
    auto& all = entities.all_mutable();
    if (person_index >= all.size() || car_index >= all.size()) return false;
    Entity& p = all[person_index];
    Entity& car = all[car_index];
    if (p.kind != EntityKind::Person || !p.on_map()) return false;
    // 0x582290 L58 / L121 name the detail's +0xB4 (a tag-12 van, 0x4F6ED0).
    if ((!is_car(car) && !(is_city_van(car) && TrafficSystem::fbi_car_slot(car))) || !car.alive)
        return false;
    if (riding(person_index)) return false;
    if (dest_col == 0xFFFF) return false;
    // Lane gaptraffic r25 (0x744B60): the squad's car goal tests no driver (L47: +8 :=
    // this[46], the squad's +0xB8, then the door and the walk). A car another man holds is boarded
    // as a second rider (Journey::co_rider): nothing reserved, set down at his own door.
    return start_squad_ride_walk(entities, person_index, car_index, dest_col, dest_row, movement,
                                 car.driver_index1 != 0);
}

bool DrivingSystem::start_squad_ride_walk(EntityStore& entities, std::size_t person_index,
                                          std::size_t car_index, std::uint16_t dest_col,
                                          std::uint16_t dest_row, MovementSystem& movement,
                                          bool co_rider) {
    if (fix_original_bugs_ && co_rider) return false;
    auto& all = entities.all_mutable();
    Entity& p = all[person_index];
    Entity& car = all[car_index];
    Journey j;
    j.person1 = static_cast<std::uint32_t>(person_index) + 1;
    j.car1 = static_cast<std::uint32_t>(car_index) + 1;
    j.dest_col = dest_col;
    j.dest_row = dest_row;
    // 0x582290 / 0x744B60: goal 10 is already installed
    // before the door walk is attempted. If no leg can be built the
    // police head starts its door wait from where he is.
    const bool police = is_police_person(p);
    bool can_walk = true;
    int pc = p.fine_col, pr = p.fine_row;
    if (!movement.walkable(pc, pr)) {
        bool out = false;
        for (int rad = 1; rad <= 2 && !out; ++rad)
            for (int dy = -rad; dy <= rad && !out; ++dy)
                for (int dx = -rad; dx <= rad && !out; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(p.fine_col + dx, p.fine_row + dy)) {
                        pc = p.fine_col + dx;
                        pr = p.fine_row + dy;
                        out = true;
                    }
                }
        if (!out && !police) return false;
        can_walk = out;
        if (out) {
            p.fine_col = static_cast<std::uint16_t>(pc);
            p.fine_row = static_cast<std::uint16_t>(pr);
            p.sub_x = 48;
            p.sub_y = 48;
        }
    }
    int wc = car.fine_col, wr = car.fine_row;
    if (!movement.walkable(wc, wr)) {
        bool found = false;
        for (int rad = 1; rad <= 2 && !found; ++rad)
            for (int dy = -rad; dy <= rad && !found; ++dy)
                for (int dx = -rad; dx <= rad && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(car.fine_col + dx,
                                          car.fine_row + dy)) {
                        wc = car.fine_col + dx;
                        wr = car.fine_row + dy;
                        found = true;
                    }
                }
        if (!found && !police) return false;
        can_walk = can_walk && found;
    }
    // r23 (0x744B60, the police squad's car goal; the same shape as
    // 0x4C5940, the Export head's): the door is picked on his own Pos (0x403C65 on
    // this+1, the cursor moving on) and he walks to its point (0x402F54 -> 0x407068 =
    // 0x615140), not to the board spot. Without a part table, or with the door point off the
    // pavement or out of reach, he walks to the board spot (REDUCTION, named: the recode's
    // walkers do not stand on the road cells a door point falls on). Lane squads r12: the
    // squad's goal ends at its door point (sub-state 3).
    if (tick_aux_ && tick_aux_->ready() && aux_vehicle(car)) {
        j.door = aux_pick_door(car, p, *tick_aux_);
        const DoorPoint d = door_point_615140(car, j.door, *tick_aux_);
        if (d.col >= 0 && d.row >= 0 && movement.walkable(d.col, d.row) &&
            movement.reachable(pc, pr, d.col, d.row)) {
            wc = d.col;
            wr = d.row;
            j.door_walk = true;
        }
    }
    movement.ensure_agent(person_index);
    if (police && (!can_walk || !movement.reachable(pc, pr, wc, wr))) {
        movement.cancel_goto(person_index);
        j.stage = Journey::Stage::Board;
        j.dwell = kDoorDwellTicks;
    } else if (!push_board_walk(j, p, car, wc, wr, movement)) return false;

    if (!co_rider) car.driver_index1 = j.person1;   // reserve the fleet car for this ride (r25: a second rider reserves nothing)
    j.co_rider = co_rider;
    p.vehicle_index1 = j.car1;
    j.squad_lead = true;
    journeys_.push_back(j);
    ++journeys_started;
    return true;
}

// Lane trucks (rest): 0x4C5940, the Export's drive of the ledger van (see the
// header). The walk leg and the stages are start_squad_ride's; the van is a tag-12 vehicle of no
// gang (0x41DB30's van off +0x23C or a new 0x605EB0), stepped by 0x41DFA0, not by a list walk.
bool DrivingSystem::start_export_ride(EntityStore& entities, std::size_t person_index,
                                      std::size_t van_index, std::uint16_t dest_col,
                                      std::uint16_t dest_row, MovementSystem& movement) {
    if (!grid_) return false;
    auto& all = entities.all_mutable();
    if (person_index >= all.size() || van_index >= all.size()) return false;
    Entity& p = all[person_index];
    const Entity& van = all[van_index];
    if (p.kind != EntityKind::Person || !p.on_map()) return false;
    if (van.kind != EntityKind::Vehicle || !van.alive) return false;
    if (riding(person_index) || dest_col == 0xFFFF) return false;
    // Lane gaptraffic r25 (0x4C5940, read in r24: the type-10 goal on this[85] whatever the
    // van does): a van another man holds is boarded as a second rider.
    if (!start_squad_ride_walk(entities, person_index, van_index, dest_col, dest_row, movement,
                               van.driver_index1 != 0 && (!fix_original_bugs_ ||
                               van.driver_index1 != person_index + 1)))
        return false;
    start_crew_riders(entities, person_index, movement);   // 0x4C5940: his +0x114 men
    return true;
}

// Lane squads r11: goal 10 per man. 0x744B60 (vt+0xE8) gives the squad its car goal (+8 the car,
// +16 the dest, +22 the door 0x615410) and then, for each +0x98 man, a goal 10 of his own on a
// fresh record: his door and his walk (0x75ED20's shape). The head's journey is the squad's goal;
// this is each man's. 0x4C5940, 0x744B60, 0x582290 push
// the car goal BEFORE asking for the walk. A failed route leaves the door wait on top.
bool DrivingSystem::start_squad_man_ride(EntityStore& entities, std::size_t man_index,
                                         std::size_t head_index, MovementSystem& movement) {
    if (!grid_) return false;
    auto& all = entities.all_mutable();
    if (man_index >= all.size() || head_index >= all.size() || man_index == head_index)
        return false;
    Entity& p = all[man_index];
    if (p.kind != EntityKind::Person || !p.alive || p.custody || !p.on_map() || p.aboard)
        return false;
    const std::uint32_t head1 = static_cast<std::uint32_t>(head_index) + 1;
    const Journey* hj = nullptr;
    for (const Journey& j : journeys_)
        if (j.person1 == head1 && j.squad_head1 == 0) hj = &j;
    if (!hj || (hj->stage != Journey::Stage::WalkToCar && hj->stage != Journey::Stage::Board))
        return false;
    if (hj->car1 == 0 || hj->car1 > all.size()) return false;
    const Entity& car = all[hj->car1 - 1];
    if (!car.alive) return false;
    const auto near_walkable = [&](int c0, int r0, int& oc, int& orow) {
        oc = c0;
        orow = r0;
        if (movement.walkable(oc, orow)) return true;
        for (int rad = 1; rad <= 2; ++rad)
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(c0 + dx, r0 + dy)) {
                        oc = c0 + dx;
                        orow = r0 + dy;
                        return true;
                    }
                }
        return false;
    };
    int pc = 0, pr = 0, wc = 0, wr = 0;
    const bool start = near_walkable(p.fine_col, p.fine_row, pc, pr);
    bool walk = start && near_walkable(car.fine_col, car.fine_row, wc, wr) &&
                movement.reachable(pc, pr, wc, wr);
    if (walk && !movement.walkable(p.fine_col, p.fine_row)) {
        p.fine_col = static_cast<std::uint16_t>(pc);
        p.fine_row = static_cast<std::uint16_t>(pr);
        p.sub_x = 48;
        p.sub_y = 48;
    }
    movement.ensure_agent(man_index);
    // Lane squads r12: 0x744B60 picks his door (0x403C65 on the SQUAD's Pos, the cursor
    // moving on) when his goal is made and walks him to its door point 0x615140 (0x407068), not
    // to the car's board spot. Without a part table, or with the door point off the pavement or
    // out of reach, he walks to the board spot as before (reduction, named).
    std::uint8_t door = 0xFF;
    bool door_walk = false;
    {
        Entity& carm = all[hj->car1 - 1];
        if (tick_aux_ && tick_aux_->ready() && aux_vehicle(carm)) {
            door = aux_pick_door(carm, all[head_index], *tick_aux_);
            const DoorPoint d = door_point_615140(carm, door, *tick_aux_);
            if (start && d.col >= 0 && d.row >= 0 && movement.walkable(d.col, d.row) &&
                movement.reachable(pc, pr, d.col, d.row)) {
                wc = d.col;
                wr = d.row;
                walk = true;
                door_walk = true;
            }
        }
    }
    Journey j;
    j.door = door;
    j.door_walk = door_walk;
    j.person1 = static_cast<std::uint32_t>(man_index) + 1;
    j.car1 = hj->car1;
    j.dest_col = hj->dest_col;
    j.dest_row = hj->dest_row;
    j.squad_head1 = head1;
    // 0x4C5940 0x744B60 discard the prior walk and
    // goal 10. Take all the head's fields before end_ride can move the vector.
    end_ride(entities, man_index, movement);
    if (!walk || !push_board_walk(j, p, car, wc, wr, movement)) {
        movement.cancel_goto(man_index);
        j.stage = Journey::Stage::Board;
        j.dwell = kDoorDwellTicks;
    }
    p.vehicle_index1 = j.car1;   // his car goal's car (+8); the car's driver slot stays the head's
    journeys_.push_back(j);
    ++journeys_started;
    return true;
}

bool DrivingSystem::push_board_walk(const Journey& j, const Entity& p, const Entity& car,
                                     int col, int row, MovementSystem& movement) const {
    int sx = 48, sy = 48;
    if (j.door_walk && tick_aux_) {
        const DoorPoint d = door_point_615140(car, j.door, *tick_aux_);
        sx = d.sub_x;
        sy = d.sub_y;
    }
    // . One latch per embark, not per man. The head and all its men are
    // installed together. The first actual prefix consumes the mark, even when
    // already flagged (0x4C5940 L42,74-79,139-144, shared [ebp-18h]).
    bool mark = true;
    if (j.squad_head1 && !fix_original_bugs_) {
        // A replacement head was appended after any old, still pending
        // walks. Stop at that head so those stale lists cannot consume
        // the new call's [ebp-18h] before their own replacement.
        for (auto it = journeys_.rbegin(); it != journeys_.rend(); ++it) {
            const bool head = it->person1 == j.squad_head1;
            if (!head && it->squad_head1 != j.squad_head1) continue;
            if (it->person1 && !movement.board_walk_goals(it->person1 - 1).empty())
                mark = false;
            if (head || !mark) break;
        }
    }
    if (!movement.order_board_walk(j.person1 - 1, p, col, row, sx, sy, mark)) return false;
    if (drive_debug_enabled())
        sim_log("board walk: #%u tag %d from %d,%d+%d,%d to %d,%d+%d,%d goals %zu mark %d",
                j.person1, p.raw_tag, p.fine_col, p.fine_row, p.sub_x, p.sub_y, col, row, sx, sy,
                movement.board_walk_goals(j.person1 - 1).size(), mark ? 1 : 0);
    return true;
}

void DrivingSystem::copy_member_ride(EntityStore& entities, std::size_t head, std::size_t man,
                                      MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    if (journeys_.empty() || head == man || head >= all.size() || man >= all.size()) return;
    const auto h1 = static_cast<std::uint32_t>(head) + 1;
    const auto m1 = static_cast<std::uint32_t>(man) + 1;
    Journey source;
    for (const auto& j : journeys_)
        if (j.person1 == h1 && (!j.squad_head1 || all[head].arrested)) source = j;
    // 0x4C5810 goes straight to 0x4C5940. The recode's simultaneous
    // order handoff at embark is only bookkeeping for the walk after alighting
    // (0x4C3DD0). Keep each newly installed door in that one case.
    if (source.person1 && source.ticks == 0)
        for (const auto& j : journeys_)
            if (j.person1 == m1 && j.squad_head1 == h1 && j.ticks == 0)
                return;
    if (drive_debug_enabled() && (source.person1 || riding(man)))
        sim_log("board copy: #%u -> #%u car %u", h1, m1, source.car1);
    end_ride(entities, man, movement);
    if (!source.person1 || !source.car1 || source.car1 > all.size()) return;

    // 0x5617B0,231-241 copies the walk flags, phase, car, destination
    // and door. 0x565E40 prefixes the route to the first remaining walk.
    Journey j;
    j.person1 = m1;
    j.squad_head1 = h1;
    j.car1 = source.car1;
    j.dest_col = source.dest_col;
    j.dest_row = source.dest_row;
    j.door = source.door;
    j.stage = source.stage;
    j.dwell = source.dwell;
    Entity& p = all[man];
    movement.ensure_agent(man);
    movement.cancel_goto(man);
    if (j.stage == Journey::Stage::WalkToCar) {
        const auto goals = movement.board_walk_goals(head);
        std::vector<MovementSystem::LaneGoal> lane;
        // lane_far -> lane_chain handles 0x562990 L47 and both 0x565F00
        // splices. Never roll the endpoint that carries the mark.
        if (!goals.empty() && movement.lane_far(man, p.fine_col, p.fine_row, p.sub_x, p.sub_y,
                                                goals, rng, lane) &&
            lane.size() <= 255 && movement.order_goto(man, goals.back().x / 96, goals.back().y / 96)) {
            movement.set_lane(man, lane);
            j.door_walk = true;
        } else {
            // REDUCTION: if the mover has no representable prefix (including a
            // building exit or a route over 255 cells), retain the car goal alone.
            j.stage = Journey::Stage::Board;
            j.dwell = kDoorDwellTicks;
        }
    }
    p.vehicle_index1 = j.car1;
    p.aboard = j.stage == Journey::Stage::Drive || j.stage == Journey::Stage::Alight;
    journeys_.push_back(j);
    ++journeys_started;
}

bool DrivingSystem::men_waiting_board(std::uint32_t head1, const std::vector<Entity>& all,
                                        const OrderSystem* orders) const {
    const Entity& head = all[head1 - 1];
    // 0x4C3DD0. A separate check of the actual +1C
    // target, even when there is no matching journey left.
    if (orders && (head.raw_tag == 28 || head.raw_tag == 31)) {
        const auto* q = orders->queue(head1 - 1);
        const auto* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::Kidnap && o->target_index1 &&
            o->target_index1 != head1 && o->target_index1 <= all.size()) {
            const auto i = o->target_index1 - 1;
            const auto* cq = orders->queue(i);
            if (all[i].arrested && all[i].escort_officer == head1 && cq && cq->has_current() &&
                car_goal_sub_state(i) <= 1) return true;
        }
    }
    if (head.raw_tag == 28) {
        // 0x4C3DD0 (@4C4270-4C42A6) reads the man's current list, looking
        // through one pursuit. Only a top 10 past phase 1 lets the head go. A missing
        // journey and a walk above 10 both read as zero here. Do not require the same car.
        // REDUCTION: use the active squad as at embark. Dead, detached or imprisoned
        // records are no longer live members (0x6F22D0 L1565ff removes a dying hood).
        for (const std::uint32_t m1 : head.squad) {
            if (!m1 || m1 > all.size()) continue;
            const Entity& m = all[m1 - 1];
            if (m.squad_leader1 == head1 && m.alive && !m.detached && !m.custody &&
                car_goal_sub_state(m1 - 1) <= 1)
                return true;
        }
        if (head.arrested) {
            for (const auto& j : journeys_)
                if (j.squad_head1 == head1 && (j.stage == Journey::Stage::WalkToCar ||
                                               j.stage == Journey::Stage::Board)) return true;
        }
        return false;
    }
    for (const Journey& j : journeys_)
        if (j.squad_head1 == head1 && j.squad_head1 != 0 &&
            (j.stage == Journey::Stage::WalkToCar || j.stage == Journey::Stage::Board))
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// Journey machine
// ---------------------------------------------------------------------------

void DrivingSystem::stamp_prev_pos(std::uint32_t entity_index,
                                   const Entity& car) {
    for (std::size_t k = 0; k < veh_indices_.size(); ++k) {
        if (veh_indices_[k] != entity_index) continue;
        if (k < veh_prev_pos_.size())
            veh_prev_pos_[k] =
                (static_cast<std::uint32_t>(car.fine_col * 96 + car.sub_x)
                 << 16) |
                static_cast<std::uint32_t>((car.fine_row * 96 + car.sub_y) &
                                           0xFFFF);
        return;
    }
}

void DrivingSystem::alight(Journey& j, EntityStore& entities,
                           MovementSystem& movement) {
    auto& all = entities.all_mutable();
    Entity& car = all[j.car1 - 1];
    Entity& p = all[j.person1 - 1];
    // A car in limbo (0x618CD0) never sets a person: nothing ticks it (0x6D7AD0's
    // list walk), so no code 6 / phase 3 reaches him. A legacy file's 0xFFFF tombstone is
    // guarded the same way (no walkable kerb lies within 2 cells of 65535): the man keeps
    // his own Pos and is only unbound.
    if (car_in_limbo(car) || car.fine_col == 0xFFFF || car.fine_row == 0xFFFF) {
        p.aboard = false;
        p.vehicle_index1 = 0;
        movement.cancel_goto(j.person1 - 1);
        movement.ensure_agent(j.person1 - 1);
        return;   // his passengers stay aboard until their own weekly reset
    }
    // Lane squads r11: a squad man's goal 10 phase 3 only; r24: a second rider's is the same (his
    // own door, nothing of the car's: the driver slot is the other man's).
    if (j.squad_head1 != 0 || j.co_rider) {
        alight_squad_man(j, p, car, movement);
        return;
    }
    park_car_half(j, entities);
    alight_person_half(j, p, car, movement);
}

void DrivingSystem::stand_at_kerb(Entity& p, const Entity& car, MovementSystem& movement,
                                  int& col, int& row) {
    int pc = car.fine_col, pr = car.fine_row;
    bool kerb = false;
    for (int rad = 1; rad <= 2 && !kerb; ++rad)
        for (int dy = -rad; dy <= rad && !kerb; ++dy)
            for (int dx = -rad; dx <= rad && !kerb; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int c = car.fine_col + dx, r = car.fine_row + dy;
                if (!movement.walkable(c, r)) continue;
                if (grid_ && TrafficSystem::drivable(
                                 grid_->at(static_cast<std::uint32_t>(c),
                                           static_cast<std::uint32_t>(r))))
                    continue;   // prefer the pavement over the road
                pc = c;
                pr = r;
                kerb = true;
            }
    p.fine_col = static_cast<std::uint16_t>(pc);
    p.fine_row = static_cast<std::uint16_t>(pr);
    p.sub_x = 48;
    p.sub_y = 48;
    // No pavement within two cells: he stands in the car's own cell, as retail sets him at the
    // vehicle, but 16 px off its anchor on both axes (see alight_person_half).
    if (!kerb) {
        p.sub_x = static_cast<std::int8_t>(car.sub_x + (car.sub_x <= 48 ? 16 : -16));
        p.sub_y = static_cast<std::int8_t>(car.sub_y + (car.sub_y <= 48 ? 16 : -16));
    }
    col = pc;
    row = pr;
}

// Lane squads r11: 0x516A70 case 10 sub-state 3 for a squad man: the door wait is
// over, setPos at the door point 0x615140 of his own door, the goal off. Nothing of the car's
// (the head's alight frees the driver slot and calls the car's half) is his. REDUCTION (named):
// a door point on an unwalkable cell (the recode's walkers do not stand there) falls back to the
// head's kerb stand.
void DrivingSystem::alight_squad_man(Journey& j, Entity& p, Entity& car,
                                     MovementSystem& movement) {
    bool put = false;
    if (tick_aux_ && tick_aux_->ready() && j.door != 0xFF && aux_vehicle(car)) {
        const DoorPoint d = door_point_615140(car, j.door, *tick_aux_);
        if (d.col >= 0 && d.row >= 0 && movement.walkable(d.col, d.row)) {
            p.fine_col = static_cast<std::uint16_t>(d.col);
            p.fine_row = static_cast<std::uint16_t>(d.row);
            p.sub_x = static_cast<std::int8_t>(d.sub_x);
            p.sub_y = static_cast<std::int8_t>(d.sub_y);
            put = true;
        }
    }
    if (!put) {
        int c = 0, r = 0;
        stand_at_kerb(p, car, movement, c, r);
    }
    p.aboard = false;
    p.action = 2;   // stand
    movement.stand_block(p, false, false);
    p.vehicle_index1 = 0;
    movement.cancel_goto(j.person1 - 1);
    movement.ensure_agent(j.person1 - 1);
}

void DrivingSystem::park_car_half(Journey& j, EntityStore& entities) {
    // Round 19: the car parked itself on the mover (0x6121F0's PARK scripts and its kind-2 node,
    // the cell's +0x2C bit 7); the recode's kerb settle and stand-snap are gone.
    stamp_prev_pos(j.car1 - 1, entities.all()[j.car1 - 1]);
}

void DrivingSystem::alight_person_half(Journey& j, Entity& p, Entity& car,
                                       MovementSystem& movement) {
    // Goal-10 phase 3: setPos(vehicle->pos) — restore at the parked car,
    // stepping to the kerb when the car stands on the roadway.
    int pc = 0, pr = 0;
    // (The stand and its no-pavement fallback, the old footprint-box clearance kept: moving him to
    // a neighbouring walkable cell instead left collectors standing where they could not route
    // from: Scene1 g2's week-4 collection fell from 398 to 311 rackets)
    stand_at_kerb(p, car, movement, pc, pr);
    if (tick_aux_ && tick_aux_->ready() && j.door != 0xFF && aux_vehicle(car)) {
        // Lane squads r12: the squad's goal 10 sub-state 3 (0x743CE0 @sub_402F54(door) + vt+4;
        // 0x5815C0 case 3): the head is set down at his own door point 0x615140, the kerb stand
        // when that cell is not one the recode's walkers stand on.
        // (teamsched r24): every class does the same once the door is open (0x615360):
        // 0x4C3DD0 case 3 (0x402F54(door) then vt+4), 0x4BF5D0, 0x75E0E0
        // 0x6F22D0, 0x425A90, 0x516A70; the door
        // is the goal's +0x16 byte picked at the embark. So a gang head, a collector or a lawyer
        // is set down at his door point, not at a kerb ring. REDUCTION kept (named): a door
        // point on a cell the recode's walkers cannot stand on (the road the car is on) falls
        // back to the kerb stand; retail sets him there regardless.
        const DoorPoint d = door_point_615140(car, j.door, *tick_aux_);
        if (d.col >= 0 && d.row >= 0 && movement.walkable(d.col, d.row)) {
            p.fine_col = static_cast<std::uint16_t>(d.col);
            p.fine_row = static_cast<std::uint16_t>(d.row);
            p.sub_x = static_cast<std::int8_t>(d.sub_x);
            p.sub_y = static_cast<std::int8_t>(d.sub_y);
        }
    }
    p.aboard = false;
    p.action = 2;   // stand
    movement.stand_block(p, false, false);   // R3: never action 2 without the stand row
    p.vehicle_index1 = 0;
    car.driver_index1 = 0;   // the car stays parked where the trip ended
    movement.cancel_goto(j.person1 - 1);
    movement.ensure_agent(j.person1 - 1);
}

void DrivingSystem::abort_journey(Journey& j, EntityStore& entities,
                                  MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (j.person1 == 0 || j.person1 > all.size()) return;
    Entity& p = all[j.person1 - 1];
    if (p.aboard && j.car1 > 0 && j.car1 <= all.size()) {
        alight(j, entities, movement);   // emerge wherever the car stands
        return;
    }
    // Not yet aboard: release the reservation and the walk leg.
    p.vehicle_index1 = 0;
    if (j.car1 > 0 && j.car1 <= all.size() &&
        all[j.car1 - 1].driver_index1 == j.person1)
        all[j.car1 - 1].driver_index1 = 0;
    movement.cancel_goto(j.person1 - 1);
}

// Goal-10 phases 1 (boarding) and 3 (alighting). With the
// Furniture.dat part table: wait for the door (vehicle_aux.h). 0x4BF5D0 /
// 0x75E0E0 (tags 26 / 27) open every tick and close on the fully-open tick;
// 0x4C3DD0 / 0x6F22D0 (tags 28 / 29) open until fully open and leave it.
// Phase 3 is the same open-until-open test in every class. Without a table
// (headless fixtures) the fixed dwell stands.
bool DrivingSystem::door_wait(Journey& j, const Entity& p, Entity& car,
                              const VehicleAuxTable* aux, int tick_scale,
                              bool boarding) {
    if (!aux || !aux->ready() || !aux_vehicle(car)) {
        j.dwell -= tick_scale;
        return j.dwell <= 0;
    }
    if (j.door == 0xFF) j.door = aux_pick_door(car, p, *aux);
    const bool open = aux_fully_open(car, j.door, *aux);
    if (!open) {
        aux_open(car, j.door);
        return false;
    }
    if (boarding && (p.raw_tag == 26 || p.raw_tag == 27))
        aux_close(car, j.door);
    return true;
}

void DrivingSystem::tick(EntityStore& entities, MovementSystem& movement,
                         int tick_scale, const VehicleAuxTable* aux, IRng* rng,
                         const OrderSystem* orders) {
    // A rig without a World passes no stream: a zero-draw stand-in.
    struct ZeroRng final : IRng {
        std::uint32_t next_u32() override { return 0; }
        void seed(std::uint32_t) override {}
    } zero_rng;
    IRng& plan_rng = rng ? *rng : static_cast<IRng&>(zero_rng);
    if (route_dirty_) rebuild_river();
    const bool tp = TrafficSystem::perf_enabled();
    const auto tick_t0 = std::chrono::steady_clock::now();
    auto& all = entities.all_mutable();
    tick_aux_ = aux;

    for (std::size_t ji = 0; ji < journeys_.size();) {
        Journey& j = journeys_[ji];
        // person1 == 0 with a valid car is a RIDERLESS trip (the weekly reset
        // deleted the driver's order; the car, untouched by it, keeps its target and route).
        const bool riderless = j.person1 == 0 && j.car1 != 0 && j.car1 <= all.size();
        const bool bad_ids = (j.person1 == 0 && !riderless) || j.person1 > all.size() ||
                             j.car1 == 0 || j.car1 > all.size();
        bool done = false;
        if (bad_ids) {
            done = true;
            count_abort(kAbortStaleIds, j, entities);
        } else if (riderless) {
            Entity& car = all[j.car1 - 1];
            j.ticks += tick_scale;
            if (car_in_limbo(car)) {
                done = true;   // a removed car is never ticked: nothing left to finish
                ++journeys_reset;
                ++journeys_recalled;   // r17b: dropped, counted
            } else if (j.stage != Journey::Stage::Drive || car_called(j.car1)) {
                // 0x6121F0 case 2: the car parked at its target on the mover. No person half
                // (nobody rides); its code 6 reaches no rider (part B is not ported).
                park_car_half(j, entities);
                ++journeys_completed;
                done = true;
            }
        } else {
            Entity& p = all[j.person1 - 1];
            Entity& car = all[j.car1 - 1];
            const bool frozen = car_in_limbo(car);
            j.ticks += tick_scale;
            // Watchdogs in SCALED units (px-per-unit is speed-
            // invariant). The walk leg is judged on MOTION, not a flat
            // budget: round-3's flat 6000 killed ~11% of journeys, and a
            // distance-to-car cutoff misreads legitimate around-the-river
            // detours (cheb stalls for thousands of units while the walker
            // traverses the bridge leg). A walk now aborts only when the
            // walker sits PINNED in a ±1-cell neighbourhood for
            // kWalkStallUnits (plan starvation, oscillation, blocked
            // gates); the hard caps stay as backstops. Round 19: a car on
            // the mover waits in its queues as retail's does, so the Drive
            // stage has no watchdog (the weekly reset ends it).
            if (j.stage == Journey::Stage::WalkToCar) {
                if (std::abs(static_cast<int>(p.fine_col) - j.pin_col) > 1 ||
                    std::abs(static_cast<int>(p.fine_row) - j.pin_row) > 1 ||
                    // A crossing-held walker is WAITING at a kerb for
                    // traffic, not plan-starved/oscillating —
                    // holds re-stamp the pin so a busy junction never eats
                    // the stall budget (kWalkHardUnits stays the bound).
                    movement.crossing_held(j.person1 - 1)) {
                    j.pin_col = p.fine_col;
                    j.pin_row = p.fine_row;
                    j.pin_since = j.ticks;
                }
            }
            // A captive with his own escort's goal-10 copy is meant
            // to ride while held, 0x747EC0 / 0x584EF0.
            // 0x4D5607: a captive head also copies to his +114 men.
            const bool held_man = p.arrested && j.squad_head1 && j.squad_head1 <= all.size() &&
                                  p.head_index1 == j.squad_head1 &&
                                  all[j.squad_head1 - 1].arrested;
            const bool escorted = held_man || (p.arrested && j.squad_head1 != 0 &&
                                               p.escort_officer == j.squad_head1);
            const bool rider_lost =
                !p.alive || p.custody || (p.arrested && !p.held_standing && !escorted);
            const bool walk_stalled =
                j.stage == Journey::Stage::WalkToCar &&
                (j.ticks - j.pin_since > kWalkStallUnits ||
                 j.ticks > kWalkHardUnits);
            // A frozen trip (the car was removed from the world) is exempt from the
            // recode-only watchdogs; retail has none and the weekly reset ends it.
            const bool overdue =
                !frozen && j.stage != Journey::Stage::Drive &&
                (j.ticks > kJourneyHardUnits || walk_stalled);
            // Lane squads r11: a squad man still on foot or at his door whose head's car goal is
            // gone (the head's trip ended, was reset or aborted) has no car to board: his goal
            // goes too (0x743CE0 pops the men's goals with the squad's own).
            bool orphan = false;
            if (j.squad_head1 != 0 && (j.stage == Journey::Stage::WalkToCar ||
                                       j.stage == Journey::Stage::Board)) {
                orphan = true;
                for (const Journey& h : journeys_)
                    if ((!h.squad_head1 || held_man) && h.car1 == j.car1 &&
                        (h.person1 == j.squad_head1 || h.person1 == 0)) {
                        orphan = false;
                        break;
                    }
            }
            if (orphan && !rider_lost && car.alive) {
                abort_journey(j, entities, movement);
                ++journeys_recalled;
                done = true;
            } else if (rider_lost || overdue || (!car.alive && !frozen)) {
                // A rider lost on the road: 0x611300 drops him from the car's rider list
                // and the car drives on to its target alone (a riderless trip).
                const bool drive_on = j.stage == Journey::Stage::Drive && car.alive && !frozen &&
                                      j.squad_head1 == 0 && !j.co_rider;
                abort_journey(j, entities, movement);
                count_abort(rider_lost ? kAbortRiderLost
                            : !car.alive
                                ? kAbortCarLost
                                : (walk_stalled ? kAbortWalkOverdue
                                                : kAbortTripOverdue),
                            j, entities);
                if (drive_on) j.person1 = 0;
                else done = true;
            } else if (frozen && j.stage != Journey::Stage::WalkToCar) {
                // 0x618CD0 took the car off every list: its door frames never advance
                // (0x611300), 0x6121F0 never runs. The rider stays hidden at his
                // boarding Pos, a boarder waits at the door (0x615360 never reports it open).
            } else {
                switch (j.stage) {
                    case Journey::Stage::WalkToCar: {
                        const int d = cheb(p.fine_col, p.fine_row,
                                           car.fine_col, car.fine_row);
                        // Board adjacent — or from a completed walk to a
                        // ring-2 kerb spot (a car whose whole ring-1 is
                        // unwalkable boards over the bonnet).
                        // Lane squads r12: a man walking to his door point boards when that
                        // walk goal is spent (0x516A70 case 10 sub-state 1 follows it).
                        const bool at_door =
                            j.door_walk ? (movement.goto_done(j.person1 - 1) &&
                                           movement.goto_arrived(j.person1 - 1))
                                        : (d <= 1 ||
                                           (d <= 2 && movement.goto_arrived(j.person1 - 1)));
                        if (at_door) {
                            movement.cancel_goto(j.person1 - 1);
                            // The car goal's boarding phase (goal
                            // 10, +12 == 1: 0x4C3DD0 case 10, 0x4BF5D0's arm) runs once the walk
                            // goals that brought him are popped; it opens the door (0x4050FB),
                            // tests it (0x4077DE) and waits for the squad with no position
                            // write, and the step is the walk goal's own (0x5D2740).
                            // He stands where he is through the door wait, not at his leg's end.
                            movement.halt_walk(p, j.person1 - 1, plan_rng);
                            j.stage = Journey::Stage::Board;
                            j.dwell = kDoorDwellTicks;
                        } else if (!movement.goto_active(j.person1 - 1)) {
                            // Walk leg not live: gave up (blocked/drift) OR
                            // an interloper cancelled it — reactive-combat
                            // chase legs and escort holds cancel_goto the
                            // agent, which left the old goto_done poll in
                            // limbo (neither done nor directed) until the
                            // watchdog killed the journey; this idle-state
                            // poll was the round-2..4 ~11% abort rate.
                            // Re-issue at the car or its kerb ring; the
                            // progress watchdog bounds real ping-pongs.
                            int wc = car.fine_col, wr = car.fine_row;
                            if (!movement.walkable(wc, wr)) {
                                bool found = false;
                                for (int rad = 1; rad <= 2 && !found; ++rad)
                                    for (int dy = -rad; dy <= rad && !found;
                                         ++dy)
                                        for (int dx = -rad;
                                             dx <= rad && !found; ++dx) {
                                            if (std::max(std::abs(dx),
                                                         std::abs(dy)) != rad)
                                                continue;
                                            if (movement.walkable(
                                                    car.fine_col + dx,
                                                    car.fine_row + dy)) {
                                                wc = car.fine_col + dx;
                                                wr = car.fine_row + dy;
                                                found = true;
                                            }
                                        }
                                if (!found) {
                                    abort_journey(j, entities, movement);
                                    count_abort(kAbortWalkUnroutable, j,
                                                entities);
                                    done = true;
                                    break;
                                }
                            }
                            if (!movement.order_goto(j.person1 - 1, wc, wr)) {
                                abort_journey(j, entities, movement);
                                count_abort(kAbortWalkUnroutable, j,
                                            entities);
                                done = true;
                            }
                        }
                        break;
                    }
                    case Journey::Stage::Board:
                        if (j.squad_head1 != 0) {
                            // Lane squads r11: a squad man's own goal 10 phase 1 (0x516A70 case
                            // 10): his door wait, then hidden and in sub-state 2.
                            // The car's close and trip are the head's (0x743CE0). His
                            // door is picked from the SQUAD's Pos (0x744B60: 0x403C65 on this+1
                            // in the per-man loop), so a squad takes doors on its own side.
                            const Entity& side = j.squad_head1 <= all.size()
                                                     ? all[j.squad_head1 - 1]
                                                     : p;
                            // A held head waits for his own copied list.
                            if (door_wait(j, side, car, aux, tick_scale, true) &&
                                (!escorted || held_man || is_police_person(side) ||
                                 !men_waiting_board(j.person1, all, orders))) {
                                p.aboard = true;
                                j.stage = Journey::Stage::Drive;
                            }
                            break;
                        }
                        // Lane squads r11: the head waits for every man (0x743CE0):
                        // the door is open (0x4050FB / 0x4077DE) but the squad has not shut it
                        // and gone while a man's top goal is still in sub-state 1 (or none yet).
                        if (door_wait(j, p, car, aux, tick_scale, true) &&
                            !men_waiting_board(j.person1, all, orders)) {
                            p.aboard = true;   // goal-10 ph 1: hidden rider
                            // r24 (bookkeeping, no retail field): a second rider whose car's
                            // driver slot is free takes it (the recode's one slot per car).
                            if (j.co_rider && car.driver_index1 == 0) {
                                car.driver_index1 = j.person1;
                                j.co_rider = false;
                            }
                            // Round 19: the boarding driver of a class other than 26 / 27
                            // (0x4C3DD0, the raid detail 0x5815C0, the
                            // squad 0x743CE0) hides (0x405FD3) and closes every
                            // door of the car (0x404192 = 0x6152B0); 26 / 27 closed theirs
                            // in door_wait. 0x611300 L245 holds the car until each part is
                            // shut (0xFF).
                            if (p.raw_tag != 26 && p.raw_tag != 27) aux_close_all(car);
                            // Round 19: 0x4C3DD0 @0x4C457D -> 0x617010 with the
                            // goal's +0x10 (the destination, its cell centre):
                            // the car's mover takes the trip (0x617090 sets
                            // +0x12C, 0x6121F0 plans and drives to it). An
                            // errand of kind 4 hands +0x12C back into +0x10.
                            MoverPos6 dest{j.dest_col, j.dest_row, 48, 48};
                            if (traffic_ && traffic_->journey_617010(entities, j.car1 - 1, dest, plan_rng)) {
                                j.dest_col = dest.col;
                                j.dest_row = dest.row;
                                j.stage = Journey::Stage::Drive;
                            } else {
                                // GUARD: a car on no list (none in the recode's
                                // fleets) is never stepped; the ride ends where
                                // it stands.
                                j.stage = Journey::Stage::Alight;
                                j.dwell = kDoorDwellTicks;
                            }
                        }
                        break;
                    case Journey::Stage::Drive: {
                        // r24: the other driver's trip ended or was dropped under a second rider
                        // who drives on: the slot is his now (no retail field).
                        if (j.co_rider && car.driver_index1 == 0) {
                            car.driver_index1 = j.person1;
                            j.co_rider = false;
                        }
                        // r23 (0x4C3DD0 case 2, @0x4C4591-@0x4C45CA): the head's
                        // update re-closes every door of his car each tick (0x6152B0) unless he
                        // is a captive (+0x84 & 0x80, the copied journey has squad_head1).
                        // The 0x4C3DD0 classes only: 26 / 27 are 0x4BF5D0's, the police squads
                        // 0x743CE0's.
                        if (j.squad_head1 == 0 && !is_police_person(p) && p.raw_tag != 26 &&
                            p.raw_tag != 27)
                            aux_close_all(car);
                        // (teamsched r24 / r24b; REVERSES): in
                        // phase 2 the rider's own update copies the car's Pos onto his (Pos := car
                        // Pos, subs included, no cell re-registration). Read, per class:
                        //   0x4C3DD0 case 2 (@0x4C45B7)   tag 28 head
                        //   0x4BF5D0 0x75E0E0 tag 26 / 27 (accountant, lawyer)
                        //   0x743CE0 case 2 0x5815C0 case 2: the police
                        //     squad's and the raid detail's own goal (j.squad_lead, police heads)
                        //   0x6F22D0 case 0xA phase 2: class 29, a crew man (the car
                        //     of the man his this[47] points to, +340)
                        // 0x496DF0 sends a self-headed lieutenant (raw 28, type
                        // 31) through 0x4C3DD0 too. Export uses this same +154 slot.
                        // 0x516A70: a tag 17 follows +88 -> +B8. The FBI path
                        // 0x425A90 tests 17 too (so its tag 19 never copies).
                        // 0x5D2740 takes the car from the civilian goal itself.
                        // The base 0x460AE0 only advances its counter.
                        const bool follows_head = j.squad_head1 != 0 &&
                                                  (p.raw_tag == 17 || p.raw_tag == 29);
                        const bool copies_own = p.raw_tag == 16 ||
                            (j.squad_head1 == 0 && ((j.squad_lead && is_police_person(p)) ||
                             p.raw_tag == 26 || p.raw_tag == 27 || p.raw_tag == 28)) ||
                            // ext G: an escorted 26 / 27 / 28 / 31 copies the car he rides in.
                            (escorted && (p.raw_tag == 26 || p.raw_tag == 27 ||
                                          p.raw_tag == 28 || p.raw_tag == 31));
                        const std::uint32_t source = follows_head && j.squad_head1 <= all.size()
                            ? all[j.squad_head1 - 1].vehicle_index1
                            : (copies_own ? j.car1 : 0u);
                        if (source && source <= all.size()) {
                            const Entity& vehicle = all[source - 1];
                            p.fine_col = vehicle.fine_col;
                            p.fine_row = vehicle.fine_row;
                            p.sub_x = vehicle.sub_x;
                            p.sub_y = vehicle.sub_y;
                        }
                        // Goal 10 phase 2: the car's arrival sends code 6 to its
                        // riders (0x6121F0 L310 / L421 / L513 / L782).
                        // 0x4C3DD0: the held passenger hides and
                        // copies the car position, but is absent from +28.
                        // Follow the captor's set-down, not the rider call.
                        const bool captive = escorted && j.squad_head1 <= all.size() &&
                            !is_police_person(all[j.squad_head1 - 1]);
                        const int lead = captive ? car_goal_sub_state(j.squad_head1 - 1) : 0;
                        if (captive ? (lead == 3 || lead == 0) : car_called(j.car1)) {
                            j.stage = Journey::Stage::Alight;
                            j.dwell = kDoorDwellTicks;
                        }
                        break;
                    }
                    case Journey::Stage::Alight:
                        // (0x4C3DD0): the head steps out last: his set-down waits
                        // while a man's goal 10 is still open (each rider steps out at his own
                        // door, 0x4C9A60 case 6 -> phase 3). The police squads' World-side men
                        // are not on journeys of his.
                        if (door_wait(j, p, car, aux, tick_scale, false) &&
                            (j.squad_head1 != 0 || !men_waiting_alight(j.person1))) {
                            alight(j, entities, movement);
                            ++journeys_completed;
                            // A squad man's end is his goal off (the squad's walk is the squad's,
                            // 0x743CE0): no ended ride for the order system.
                            if (j.squad_head1 == 0)
                                ended_rides_.push_back({j.person1, j.dest_col, j.dest_row});
                            done = true;
                        }
                        break;
                }
            }
        }
        if (done)
            journeys_.erase(journeys_.begin() +
                            static_cast<std::ptrdiff_t>(ji));
        else
            ++ji;
    }

    sample_driverless_moves(entities);
    if (tp)
        dperf_.t_tick += std::chrono::duration<double>(
                             std::chrono::steady_clock::now() - tick_t0)
                             .count();
}

void DrivingSystem::sample_driverless_moves(EntityStore& entities) {
    const auto& all = entities.all();
    if (veh_prev_pos_.size() != veh_indices_.size())
        veh_prev_pos_.assign(veh_indices_.size(), 0xFFFFFFFFu);
    for (std::size_t k = 0; k < veh_indices_.size(); ++k) {
        const std::uint32_t vi = veh_indices_[k];
        if (vi >= all.size()) continue;
        const Entity& e = all[vi];
        const std::uint32_t cur = (static_cast<std::uint32_t>(
                                       e.fine_col * 96 + e.sub_x)
                                   << 16) |
                                  static_cast<std::uint32_t>(
                                      (e.fine_row * 96 + e.sub_y) & 0xFFFF);
        if (veh_prev_pos_[k] != 0xFFFFFFFFu && veh_prev_pos_[k] != cur &&
            e.driver_index1 == 0) {
            // The invariant is recode-only (retail cars move with no driver); a
            // riderless trip's car is the one driverless mover that is intended.
            bool riderless = false;
            for (const Journey& j : journeys_)
                if (j.person1 == 0 && j.car1 == vi + 1) {
                    riderless = true;
                    break;
                }
            if (!riderless) ++driverless_moves;
        }
        veh_prev_pos_[k] = cur;
    }
}

}  // namespace goc::core
