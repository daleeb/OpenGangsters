// Vehicle traffic over the directed road lanes (System B lane model + road placement):
//   cell shape byte (type-0 cells): 0/8 south, 1/9 north, 2/10 west, 3/11 east
//   (spec axes; ours are the transpose), corners 4..19, boulevard through
//   lane 54. drivable() is that roadway set: kerb bulbs 20, medians 37/38,
//   alleys 41, >= 0x38 are not in it.
// The mover (gaptraffic round 13: the recode's agent mover is gone): every ambient car runs retail's
// 0x611300 -> 0x6121F0 over TrafficMoverWorld (traffic_mover.h): the node lists of 0x618360 /
// 0x5F2F60, the VehicleScript.vs turns 0x6138A0, the +0x2C claim counters 0x6144D0 / 0x614400 and the
// junction queues city+0x86FC. This class keeps the cars' membership (the vans and cars of section 14
// and the spawned ones, in entity order; the gang cars, round 18; the police cars, round 19), the
// destination / door routines the mover calls (0x606AF0, 0x60C0D0, 0x6064C0) and the weekly walk.
// Round 19: a journey's car drives on the mover (0x617010, journey_617010), so no car is moved
// anywhere else and the recode's approach sweeps / footprint boxes for journey cars are gone.
// Facing indices are pinned EMPIRICALLY from the furniture bank (16 facings rotate clockwise from
// f0 = screen-NW; see heading_of).
// Population: stock scenarios ship ~one tag-13 car;
// the original's street traffic was seeded by the SANDBOX generator only
// (§7.1: CityGen_SpawnCivilians, ~up to 75 cars). spawn_ambient() is the
// scenario-path equivalent: it tops the map up to a road-length-scaled target
// with source_section-0xFD cars. Trains (tags 8/9) are runtime-spawned by the
// original (no stock entities); they land with the station spawners.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/car_planner.h"
#include "core/move/river_course.h"
#include "core/rng/rng.h"

namespace goc::data {
struct VehicleScriptTable;
}

namespace goc::core {

struct VehicleAuxTable;

class MovementSystem;
class RailSystem;
class TrafficMoverWorld;

// TrafficSystem's handle on its retail world (traffic_mover.h): owning, and a copy of a TrafficSystem
// deep-copies the world, so no two systems alias one set of claims and queues.
class RetailMoverHandle {
public:
    RetailMoverHandle();
    ~RetailMoverHandle();
    RetailMoverHandle(const RetailMoverHandle& o);
    RetailMoverHandle& operator=(const RetailMoverHandle& o);
    RetailMoverHandle(RetailMoverHandle&& o) noexcept;
    RetailMoverHandle& operator=(RetailMoverHandle&& o) noexcept;
    TrafficMoverWorld& emplace(const data::VehicleScriptTable* scripts);
    void reset();
    TrafficMoverWorld* get() const { return p_.get(); }
    TrafficMoverWorld* operator->() const { return p_.get(); }
    explicit operator bool() const { return p_ != nullptr; }
    bool operator==(std::nullptr_t) const { return p_ == nullptr; }

private:
    std::unique_ptr<TrafficMoverWorld> p_;
};

class TrafficSystem {
    bool fix_original_bugs_ = false;
    std::size_t max_cars_ = 150;   // kMaxCars, or more in a custom game's bigger city
public:
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    bool fix_original_bugs() const { return fix_original_bugs_; }
    // (sec. 8): a generated city's ambient vehicles, 0x53B0A0:
    // min(blocks of the built contents / 5, 150), a coin flip tag 12 / tag 13.
    // A stock scene ships its own in section 14 and spawns none.
    static constexpr std::size_t kMaxCars = 150;
    // source_section tag for spawned ambient cars: below the save loader's
    // runtime-cohort floor (0xFE), so they round-trip as ordinary positional
    // entities. The spawn COUNT is a pure function of the grid, so a fresh
    // World::load always recreates the same store size a save expects.
    static constexpr std::uint8_t kAmbientSource = 0xFD;
    // source_section tag for the raid-squad police-car fleet (ride,
    // ledger2 row 5). Below the save loader's runtime floor (0xFE) like the
    // ambient/garage cohorts, so it round-trips as an ordinary POSITIONAL
    // entity recreated by World::load (a pure function of the precinct set).
    // Distinct from kAmbientSource so the ambient traffic + driver systems
    // never adopt these cars: they are DRIVEN by the raid-squad ride
    // (DrivingSystem::start_squad_ride), and sit as precinct scenery when
    // idle.
    static constexpr std::uint8_t kPoliceSource = 0xFC;
    // 0x4F6ED0 0x4F73D0 create cars at runtime. Keep the
    // v109 runtime source and a distinct id range, also on a retired slot.
    static constexpr std::uint32_t kFbiCarBase = 0xF8000000u;
    static bool fbi_car_slot(const Entity& e) {
        return e.source_section == 0xFE && (e.id & 0xFF000000u) == kFbiCarBase &&
               (e.raw_tag == 12 || e.raw_tag == 13);
    }
    static bool police_vehicle(const Entity& e) {
        return e.source_section == kPoliceSource || fbi_car_slot(e) ||
               (e.source_section == 0xFE && e.raw_tag == 13 && (e.id >> 24) == 0xFAu);
    }

    // 0x53B0A0's cars, each PARKED at a kerb seat. Per car, in retail's draw
    // order: rand(0x124) % 2 (van / car); on a Pos6 (0x606340: -1, -1, 48, 48) 0x606AF0(0)
    // (pick_destination, no source), 0x6071E0 (`door_step`: the World's
    // CivilianDirector::pos_door_exit, in place), 0x607B10; the constructor's draw; then 0x610F50:
    // the 0x6161E0 spiral (first step north) to a free seat against the cells already held (every
    // vehicle's, and each placed car's seat), posed by its code, and rand(0x2EC) % 7. Needs the grid
    // and the movement system set (the door scans' quadrant table). Returns the cars made. Runs
    // BEFORE the sim systems bind (World::finalize_load).
    using DoorStep6071E0 =
        std::function<void(int& col, int& row, int& sub_x, int& sub_y, IRng& rng)>;
    std::size_t spawn_ambient(EntityStore& entities, IRng& rng,
                              const DoorStep6071E0& door_step) const;
    // min(built blocks / 5, 150): 0x53B0A0's spawn count and 0x450F80's trim target. A custom game's
    // bigger city raises the 150 in proportion to its blocks.
    static std::size_t stock_traffic_target(const CityGrid& grid, std::size_t max_cars = kMaxCars);
    void set_max_cars(std::size_t n) { max_cars_ = n; }

    void bind(EntityStore& entities, const CityGrid& grid);

    // ---- gang and police cars on the mover (gaptraffic rounds 18 / 19; -GAPTRAFFIC) ----
    // Round 19: the police cars too (0x663EF0 L148 Police_PreTick 0x56CD30 -> 0x743CD0, each backup
    // squad's +0xB8 car; L149 0x4F3C80 -> 0x5815B0, each raid detail's +0xB4 car): built mounted
    // (+0x54 |= 4) and set down by vt+0x3C, stepped after the gang walks and before the city lists.
    // The recode's precinct fleet (kPoliceSource) stands in: its backup cars (World::
    // is_police_backup_car) step first, then the raid cars, each in store order.
    // Retail steps every gang car with 0x611300, every tick, parked or driven: 0x663EF0
    // calls 0x6D7AD0 per gang (ecx = city+0x1FC .. +0x208, slot order) BEFORE the city lists
    // (+0x21C trains, +0x23C vans, +0x25C cars). 0x6D7AD0: the accountant's (+0x488) +0xAC car
    // (0x4C0EB0), the lawyer's (+0x48C) +0xEC car (0x7615E0), the garage +0x19C, then each +0xFC
    // man's +0x220 list (0x495B60), then each +0x11C man's. Every gang car's creator sets +0x54
    // bit 2 (mounted) after its vt+0x3C (0x6CC190 L242, 0x684660 L95 / L117, 0x4B79B0 L222 /
    // L242); vt+0x3C is 0x614E10 (seed_gang_car below). A gang car (Entity::gang >= 0, tag 12 /
    // 13, kind Vehicle, on a list: car_holder1 != kCarNoList) is on cars_ after the ambient ones
    // (storage order; the step order is step_order_).
    // `gang_order`: the gang cars' entity indices in 0x6D7AD0's walk order, gang by gang (World
    // computes it each tick, World::gang_car_step_order). A gang car not in it is on a list no
    // walk reaches and is not stepped (as retail).
    void set_gang_step_order(const std::vector<std::uint32_t>& gang_order);
    // 0x56CD30 and 0x4F3C80. Entity indices, in owning list order.
    void set_police_step_order(const std::vector<std::uint32_t>& order);
    // KIT1 mint / a car back from limbo: the car at store index `i` joins the mover's list,
    // seeded by 0x614E10's tail at its place with +0x54 |= 4 (the minting callers'). No-op when it
    // is not a gang or police car or is already listed.
    void adopt_gang_car(EntityStore& entities, std::size_t i);
    // vt+0x3C = 0x614E10 on a listed gang car already set down at its new place (the weekly re-park
    // 0x48FF60 L1264, World::repark_team_cars): the old target's +0x2C bits 7 / 6 / 5 cleared
    //The new cell held, the tail's fields re-set; +0x54 and the errand kept.
    void reseat_gang_car(EntityStore& entities, std::size_t i);
    // vt+0x34 = 0x615B90 on a listed gang car (the gang weekly, World::weekly_gang_cars): its route
    // freed, the car set down at its target, state 0, +0x54 bit 1 (a running turn) cleared.
    void week_reset_gang_car(EntityStore& entities, std::size_t i, IRng& rng, const VehicleAuxTable* aux);
    // 0x618CD0 (vt+8, World::remove_car_from_world) on a listed car: its directional nibble
    // (0x614040) and its claim counters (0x614400) released, its target's +0x2C bits 6 / 7 / 5
    // cleared, off the mover's list (the vertex queue left first).
    void drop_car(EntityStore& entities, std::size_t i);
    // Keeps the list current: a listed gang car that left (no longer a Vehicle, not alive, no gang,
    // on no list) is dropped as 0x618CD0 drops it; a gang car appended to the store since the last
    // sync is adopted. Runs at the start of tick().
    void sync_gang_cars(EntityStore& entities);
    bool car_is_gang(std::size_t k) const { return cars_[k].gang; }
    bool car_is_police(std::size_t k) const { return cars_[k].police; }
    std::size_t gang_car_count() const;
    std::size_t police_car_count() const;
    // The step order of the last tick (car indices): the gang cars, the police cars, then the vans,
    // then the cars.
    const std::vector<std::uint32_t>& step_order() const { return step_order_; }
    // ---- round 19: the Drive stage on the mover (GAPTRAFFIC round 19) ----
    // 0x617010 (thunk 0x4036BB) on the listed car at store index `i`: the driver's boarding
    // (0x4C3DD0 L756) hands the goal's destination +0x10. False (nothing done) when the car is not
    // on the mover. `dest` comes back as +0x12C when the car's errand is of kind 4. Lane trucks: a
    // ledger truck (Car::truck, on no list) takes it too: @0x4C457D's ecx is the man's +0x154, the
    // Export's van (0x4CB340 ph1), whatever list it is on.
    bool journey_617010(EntityStore& entities, std::size_t i, MoverPos6& dest, IRng& rng);
    // Lane squads r9: the car's vt+0x40 = 0x615730 (every vehicle class) on the listed
    // car at store index `i`, as the squad's in-car switch calls it (0x745E70). False
    // (nothing done) when the car is not on the mover.
    bool arrive_615730(EntityStore& entities, std::size_t i, IRng& rng);
    // The cars (store indices) whose riders 0x6121F0 sent code 6 (vt+0x5C(0, 6) down +0x28: the
    // arrival, L310 / L421 / L513 / L782) during the last tick(); cleared when the next tick starts.
    // Round 21: 0x618BF0 (thunk 0x403C79, a released truck's riders) adds to it (push_rider_call).
    const std::vector<std::uint32_t>& rider_calls() const { return rider_calls_; }
    void push_rider_call(std::size_t i) { rider_calls_.push_back(static_cast<std::uint32_t>(i)); }

    // ---- round 21, the goods ledger's trucks (GAPTRAFFIC r21) ----
    // city+0x23C, the van list (0x663EF0 walks it after the gang / police walks; 0x53B0A0 and a
    // scenario's section 14 append; 0x422100 appends once; 0x41DB30 takes from the head). Store
    // indices in list order. A van taken off it for a ledger item is a truck (Car::truck): stepped
    // by 0x41DFA0 on its gang's ledger (World::ledger_step_41DFA0), not by the list walk.
    const std::vector<std::uint32_t>& van_list() const { return van_list_; }
    // 0x41DB30: the van at the head of +0x23C comes off it and becomes a truck. npos: the
    // list is empty (no mover: none).
    std::size_t take_van_41DB30();
    // 0x41DB30 LABEL_45: operator new(0x164) + 0x407964 = 0x605EB0, a van that is not on the map
    // (+4 = -1, -1) and on no list: the base ctor 0x60FCA0's rand(0x2EB) (into +0x54 bits 3-6 of the van's mover,
    // Entity::ctor_gap54), then rand(0x21F) % 4 the sprite word {8, 16, 17, 18}.
    // A truck on the mover (runtime cohort 0xFE). Returns its store index; npos with no mover.
    std::size_t new_van_605EB0(EntityStore& entities, IRng& rng);
    // 0x40300D = 0x422100 on +0x23C: the van joins the tail (once) and is no longer a truck.
    void release_van_422100(std::size_t i);
    // B79 (recode-only migration, up to v307): a van that came back to the city still counting as mounted.
    void unmount_released_vans();
    // The truck at store index `i`: its mover state, or null (not a car on the mover).
    VehicleMoverState* truck_mover(std::size_t i);
    // vt+0x38 = 0x611300 on the truck at store index `i` (0x41DFA0's else arm).
    void step_truck(EntityStore& entities, IRng& rng, std::size_t i, int tick_scale);
    // 0x408D2D = 0x6161E0(at, out, &flag, 1) with ecx = the truck at store index `i` (its route list
    // and heading lead the walk). False: no stop found.
    bool resolve_stop_6161E0(EntityStore& entities, IRng& rng, std::size_t i, const MoverPos6& at,
                             MoverPos6& out);
    // 0x4082DD = 0x618A20(truck, from, to, a6) from 0x41FA80 (the ledger flush, phase 8).
    void send_618A20(EntityStore& entities, IRng& rng, std::size_t i, std::uint8_t fc, std::uint8_t fr,
                     std::uint8_t tc, std::uint8_t tr, bool a6);
    // Lane trucks (rest): the Export order 0x4CB340 on the truck at store index `i`.
    // `on`: phase 1's +0x54 |= 4 (@0x4CB547-@0x4CB551, mounted: 0x6121F0 then tells its riders and 0x617010
    // takes the man's boarding); off: phase 2's +0x54 &= ~4 (@0x4CB620). False: no such car.
    bool set_truck_mounted(std::size_t i, bool on);
    // 0x618C50 (thunk 0x404FED, ecx = the truck, @0x4CB631; 061/00618C50.txt): 0x402BC1 on +0x114
    // pops the route's head node and frees it (mover_pop_node); nothing when the route is empty.
    void pop_route_head_618C50(std::size_t i);
    std::size_t truck_count() const;

    // The per-car VehicleMoverState (retail's PCORE mover fields). Seeded at bind from the
    // record's PCORE image (Entity::pcore_mover) or the 0x60FCA0 ctor defaults; 0x6121F0 writes it.
    // `car_mover_image` is what the save writes (the state as it stands). `rebuild_movers` re-seeds
    // every car from its PCORE image (a pre-v198 save carries no mover state).
    const VehicleMoverState& car_mover(std::size_t k) const { return cars_[k].mv; }
    VehicleMoverState& car_mover_mutable(std::size_t k) { return cars_[k].mv; }
    VehicleMoverState car_mover_image(std::size_t k, const EntityStore& entities) const;
    void rebuild_movers(const EntityStore& entities);
    void set_grid(const CityGrid* grid) {   // re-anchor after World moves
        if (grid != grid_) index_dirty_ = true;
        grid_ = grid;
    }
    void tick(EntityStore& entities, IRng& rng, int tick_scale = 1, RailSystem* trams = nullptr);
    // Retail's mover drives the ambient cars (0x611300 -> 0x6121F0 per car, TrafficMoverWorld
    // in traffic_mover.h). Call after bind(); `scripts` = VehicleScript.vs (null: scripts end at
    // once). Off = no mover at all: the cars stand (a test seam; there is no other mover).
    void set_retail_mover(bool on, EntityStore& entities, const data::VehicleScriptTable* scripts = nullptr);
    // The switch a fresh TrafficSystem starts with: on (the flip, gaptraffic round 12); bind() then
    // builds the retail world itself. Tests may turn it off for a standing-traffic fixture.
    static bool& retail_mover_default();
    // VehicleScript.vs (retail city+0x2590, loaded once at start by 0x6A5150): the table bind()'s
    // retail world plays when set_retail_mover passed none. The app sets it from its game root,
    // goc_tests from GOC_GAME_ROOT; null (no install): scripts end at once.
    static const data::VehicleScriptTable*& default_vehicle_scripts();
    bool retail_mover() const { return rmw_ != nullptr; }
    const TrafficMoverWorld* retail_mover_world() const { return rmw_.get(); }
    TrafficMoverWorld* retail_mover_world_mutable() { return rmw_.get(); }
    // The weekly rollover's vt+0x34 walks (0x65FA00 @0x660408-0x66047B the
    // vans city+0x23C, then @0x660487-0x6604FA the cars city+0x25C; 0x606100 / 0x5FA3D0 ->
    // 0x615B90). Pass 1 is every raw_tag-12 car in cars_ order, pass 2 every raw_tag-13 car, on the
    // retail mover's state (TrafficMoverWorld::weekly_reseat, after 0x47F150 empties the queues).
    // `aux` (optional) gives the type's facing count n and lets the re-seat close the parts.
    void weekly_reseat_walk(EntityStore& entities, IRng& rng,
                            const VehicleAuxTable* aux = nullptr);
    // 0x606AF0, the ambient car's next destination: a land-value-weighted
    // random BUILDING cell (type 1..11 through its master, window & 0x4C0 clear, works state 0,
    // a door by 0x60C0D0 on a copy, the river bank of the SAMPLE against `from`), returned as
    // the sample itself (the building cell; the door step is the caller's, 0x6121F0).
    // `from` null = no source. No round cap: the loop is retail's (byte counter, no give-up).
    // GUARD: false only where retail would hang (no acceptable cell, a window covering the
    // map) - found by one draw-free scan after kHangProbe empty rounds.
    bool pick_destination(const int* from_col, const int* from_row, IRng& rng,
                          int& dest_col, int& dest_row) const;
    // 0x60C0D0 in full, on the building cell (x, y): the type 1..10 front gate (a part
    // answers its master's type), the block-centre redirect (type 2: the premises link cell,
    // else x - 1; no re-test, no master forward), the door row of that cell's own template, a
    // start side `rand(0x13) % 4`, and per side a door byte != 0xFF whose neighbour is a type-0
    // cell with `attr & 2` and a nonzero quadrant row (city+0x1220); on a hit one rand(0x13) % 12
    // on the travel axis and the door byte on the cross axis, `out` = the road cell. A null
    // `rng` is the draw-free existence probe (the start side only orders the scan).
    bool door_step_60c0d0(int x, int y, IRng* rng, CarPos& out) const;
    // 0x6064C0 (thunk 0x4080C6): the cell at (x, y) answers vt+0x20 GetType 1..11 (a part its
    // master's type).
    bool building_6064c0(int x, int y) const;
    // 0x60C0D0 on a Pos6 in place (thunk 0x407509; 0x618360 L83): door_step_60c0d0's road cell on a
    // hit; on a miss the block-centre move stays, as retail writes it into the Pos6 before
    // the side scan.
    void door_fix_60c0d0(CarPos& p, IRng& rng) const;
    // The movement system whose quadrant table (city+0x1220) the door step reads; null = the
    // stock plane. World re-seats it with the grid.
    void set_movement(const MovementSystem* m) { movement_ = m; }
    // Routes built (0x618360 calls), for the tests.
    int plans_made() const { return plans_made_; }
    std::size_t stopped_count() const;
    // The part phase counts (Furniture.dat, city+0x940) the mover's part stepper reads
    // (0x611300);
    // World sets it each tick. Null: the parts are not stepped here.
    void set_vehicle_aux(const VehicleAuxTable* t) { aux_ = t; }
    // flags[entity index] = 1 for each car whose parts the mover steps (World's own stepper skips it).
    void mark_part_stepped(std::vector<std::uint8_t>& flags) const {
        if (!rmw_ || !aux_) return;
        // Every car on the list: the mover steps the walked ones; a gang car on a list no walk
        // reaches is stepped by nobody (as retail).
        for (const Car& c : cars_)
            if (c.entity_index < flags.size()) flags[c.entity_index] = 1;
    }
    // flags[entity index] = 1 for each car with the stop bit (0x611300 returns
    // before the part stepper at L268 for a stopped vehicle).
    void mark_stopped(std::vector<std::uint8_t>& flags) const {
        // A mounted car (+0x54 bit 2: every gang car) is not stopped by bit 7 (0x611300 @0x61151E).
        for (const Car& c : cars_)
            if (c.stop_bit && (c.mv.flags54 & 4u) == 0 && c.entity_index < flags.size())
                flags[c.entity_index] = 1;
    }
    // (tests): the k-th car's entity index, persistent target (+0x12C mirror) and stop bit.
    std::uint32_t car_entity(std::size_t k) const { return cars_[k].entity_index; }
    bool car_stopped(std::size_t k) const { return cars_[k].stop_bit; }
    std::uint16_t car_target_col(std::size_t k) const { return cars_[k].dest_col; }
    std::uint16_t car_target_row(std::size_t k) const { return cars_[k].dest_row; }
    void set_car_target(std::size_t k, std::uint16_t col, std::uint16_t row) {
        cars_[k].dest_col = col;
        cars_[k].dest_row = row;
    }

    std::size_t vehicle_count() const { return cars_.size(); }
    // Test hook: car k's last trip target (dest_col / dest_row).
    bool car_trip_target(std::size_t k, int& col, int& row) const {
        if (k >= cars_.size()) return false;
        col = cars_[k].dest_col;
        row = cars_[k].dest_row;
        return true;
    }
    // ((a)): the river course and band bytes the
    // ambient planner (0x618360 -> 0x5F2F60) reads.
    const RiverCourse& river_course() {
        if (index_dirty_) rebuild_index();
        return river_;
    }
    std::size_t driving_count() const;   // cars without the stop bit (0x611300)
    static bool drivable(const Cell* c);

    // ---- [tperf] instrumentation (GOC_TPERF=1) ---------------------
    // Env-gated sub-phase timers + volume counters over the traffic pass —
    // the / measure-before-code discipline applied to the sim
    // side. Print-only: nothing here feeds sim logic, RNG or saves; when the
    // env is unset the counters cost one cached-bool branch per site. World
    // dumps + resets them at each week rollover ([tperf] rows on stdout).
    struct PerfCounters {
        double t_cars = 0;    // car stepping seconds (the retail mover)
        long long ticks = 0;  // traffic ticks
        void reset() { *this = PerfCounters{}; }
    };
    static bool perf_enabled();   // GOC_TPERF=1 (cached) or force_perf(true)
    // Test hook: turn the counters on without the env (the GOC_SOAK
    // tutorial-map workload pin reads deterministic volumes; env statics
    // cannot be flipped after another test's first traffic tick).
    static void force_perf(bool on);
    const PerfCounters& perf_counters() const { return tperf_; }
    void reset_perf_counters() const { tperf_.reset(); }

private:
    // GOCS serialization entry points (core/sim/save_state.cpp): the cars round-trip in live vector
    // order (the per-tick draw sequence follows cars_); from v250 the v13 block's agent fields are
    // zero padding, the mover state rides the v202 / v239 tails.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    struct Car {
        std::uint32_t entity_index = 0;
        std::uint16_t col = 0, row = 0;  // the entity's cell after the last mover step
        // +0x60 bit 7 mirrored (0x611300 @0x61151E-0x61152A: bit 7 set and not
        // mounted -> return) until the next weekly re-roll (0x615B90 L96).
        bool stop_bit = false;
        // +0x12C, the persistent trip target, mirrored (0xFFFF = none).
        std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;
        // The retail mover state (0x6121F0 writes it).
        VehicleMoverState mv;
        // Round 18: a gang car (on a gang's list, stepped by 0x6D7AD0). Round 19: a police car (on a
        // squad's or a raid detail's slot, stepped at 0x663EF0).
        bool gang = false;
        bool police = false;
        bool listed() const { return gang || police; }
        // Round 21: a van off +0x23C on a gang ledger's item (0x41DB30), stepped by 0x41DFA0.
        bool truck = false;
    };
    void rebuild_step_order(const EntityStore& entities);
    void remove_car_at(std::size_t k);

    const CityGrid* grid_ = nullptr;
    std::vector<Car> cars_;
    // Round 18: World's gang walk order (entity indices) and the step order built from it.
    std::vector<std::uint32_t> gang_order_;
    std::vector<std::uint32_t> police_order_;
    std::vector<std::uint32_t> step_order_;
    std::vector<std::uint32_t> van_list_;   // round 21: city+0x23C (store indices, list order)
    bool order_dirty_ = true;
    std::size_t car_index_of(std::size_t i) const;   // npos: store index `i` is no car of cars_
    void reset_van_list(const EntityStore& entities);   // +0x23C := the vans in cars_ order
    std::size_t synced_n_ = 0;   // the store size sync_gang_cars last scanned
    friend class TrafficMoverWorld;
    RetailMoverHandle rmw_;   // set_retail_mover(true) / the default (deep-copied with the system)
    bool retail_on_ = retail_mover_default();
    const data::VehicleScriptTable* rmw_scripts_ = nullptr;
    std::vector<std::uint32_t> rider_calls_;      // round 19: transient, see rider_calls()
    const VehicleAuxTable* aux_ = nullptr;        // the part counts (World's table)
    const MovementSystem* movement_ = nullptr;    // The quadrant table of 0x60C0D0
    static constexpr std::uint32_t kHangProbe = 65536;   // pick_destination's GUARD
    // [tperf] counters (mutable: hot paths are const; print-only state).
    mutable PerfCounters tperf_;
    RiverCourse river_;   // 0x606540's sides
    int plans_made_ = 0;
    bool index_dirty_ = true;
    void rebuild_index();
};

}  // namespace goc::core
