// Driver-based vehicle model — no car moves without a person at the wheel.
//
// RE basis (Phase-A verdict):
// * Boarding is the person-side Vehicle goal (type 10): the person WALKS to
//   the car (ai_Person_CreateVehicleBoardGoal 0x4BFEE0 builds walk legs to
//   the door), then rides HIDDEN — Person_Update 0x460AE0 phase 1 detaches
//   the rider from the cell chain ("invisible while riding", sub_712810),
//   riders live in the vehicle's occupant bank (vehicle+0x28), and phase 3
//   setPos(vehicle->pos) restores the person at the parked car
//   (01_sim_entities §4.5/§6). Door dwell = the seat-slot door timers
//   (step 7).
// * Travel decision (ai_Person_BeginTravel 0x4BFE00 — the five BeginTravel
//   variants 0x4BFE00/0x4C5810/0x5821A0/0x744A70/0x75EC00 share the gate;)
//   : with a car, the person DRIVES when (a) the
//   destination is not a built cell (0x6064C0: type 1..11) or lies > 1800
//   fine units from him on an axis, AND the car is > 1800 fine units from
//   the destination on an axis; or (b) he and the destination stand on
//   opposite river banks (0x606670 over the 0x606540 river course);
//   otherwise he walks. The walk resumes from the parked car.
// * Week start: gang crews take garage cars — gang list +0x19C; scheduling
//   errors −3/−2 pop a car and attach while team vehicles < 4; an empty
//   garage sets need-vehicles gang+0x58C and task 46 buys a car and parks
//   it at the HQ, flags84|=4 (03_gang_ai §6.1/§9-46, strategic_ai §3.2).
//   The recode stages the garage as gang-owned tag-13 cars parked at the
//   HQ (seed count = the sections 6-9 stock vehicle list, min 2 = the
//   staged task-46 top-up).
// * Civilians own NO cars (schedule-less walk-only
//   wander; nobody hails a tram in retail: 0x5DCDF0's branch is dead, the walk
//   goal's +17 flag is never set by any code or file - a). So a tram's rider list
//   +0x164 is never filled (its one writer 0x6220E0, thunk 0x4050C9, is called only from that
//   branch): the alight lookup 0x622410 (thunk 0x401F5A, the civilian vehicle goal's phase 1,
//   0x5D2740) always finds no rider and returns 0, and the tram weekly 0x622790 frees an empty
//   list. Neither has anything to port (lane GAPMISC). Ambient traffic is the section-14 baked stock; in the
//   ORIGINAL those small-family cars are self-driving sprites with no sim
//   driver (seeder 0x53B0A0 creates no person). (GOCS v96): so are the recode's; the "no driverless moving
//   car" rule
//   covers the cars that need a person (the gang fleets, the police fleet).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/car_planner.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/traffic.h"
#include "core/move/vehicle_aux.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"

namespace goc::core {

class OrderSystem;

class DrivingSystem {
    bool fix_original_bugs_ = false;
public:
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    bool fix_original_bugs() const { return fix_original_bugs_; }
    // 0x4BFE00 per-axis distance gate (`cmp eax, 708h`): 1800 fine units
    // (96 per cell + the sub offsets, sub_60AC90/sub_60ACC0) = 18.75 cells.
    static constexpr int kDriveDistUnits = 1800;
    // The staged "person's car" (retail person+0xAC / +0x154 — the team car
    // the weekly schedule attaches; the recode keeps no per-person car):
    // the nearest free gang car whose kerb ring the person can reach on
    // foot, within this radius. The original attaches garage cars to teams
    // at the weekly schedule with no distance test — the crew stands AT the
    // HQ then (weekly reset teleports gang members to the HQ tile,
    // 0x460300), and a driver parks where his trip ended, so his car is
    // normally close by; the radius bounds the stand-in.
    static constexpr int kFetchDistCells = 45;
    // source_section for seeded drivers/garage cars: same deterministic
    // load-time cohort as the ambient traffic top-up (0xFD < the save
    // loader's runtime floor 0xFE, so positional round-trip holds).
    static constexpr std::uint8_t kSeedSource = 0xFD;
    // Door dwell ticks (board/alight pause — the +332 seat door timers).
    static constexpr int kDoorDwellTicks = 16;
    // ---- journey watchdogs (scaled units; px-per-unit is speed-
    // invariant). QA rounds 2-4 measured a flat ~11% abort rate on stock
    // Scene1, 100% of it the old flat walk watchdog (6000) killing fetch
    // walks — mostly interloper-cancelled legs deadlocked in the idle
    // goto state (see the goto_active poll), plus long around-the-river
    // detours a distance-based cutoff misreads (cheb-to-car stalls for
    // thousands of units on a legitimate detour). The watchdog is now a
    // POSITION-stall detector: the walk aborts only after kWalkStallUnits
    // pinned inside a ±1-cell neighbourhood (plan starvation, pocket
    // oscillation, blocked gates) — a detouring walker keeps traversing
    // cells and never trips it — plus generous hard caps as backstops.
    static constexpr int kWalkStallUnits = 2400;    // stuck-in-place abort
    static constexpr int kWalkHardUnits = 12000;    // walk-stage backstop
    static constexpr int kJourneyHardUnits = 24000; // one scaled week

    // ---- load-time seeding (deterministic, RNG-free; run AFTER
    // TrafficSystem::spawn_ambient and BEFORE the sim systems bind) --------
    // (GOCS v96; V3.4 / M2): retail's traffic
    // spawn 0x53B0A0 makes each car with no person (the 0x164 / 0x168 constructors
    // allocate nothing; no tag 11 / 12 / 8 / 9 person in any stock scene) and the car
    // moves itself (vt+4 0x615E80 -> 0x7125C0). The recode's synthetic tag-12 driver per
    // ambient car is gone. A pre-v96 save's store still holds them: these two helpers
    // rebuild that block so the loader can line the positional records up and then drop
    // the drivers (save_state.cpp, the v96 arm).
    // The cars that had a driver: each neutral tag-13 car on the lane net with no driver
    // link, in store order (the old seeding's walk).
    static std::vector<std::uint32_t> legacy_driver_cars(const EntityStore& entities,
                                                         const CityGrid& grid);
    // The old driver of the car at store index `car_idx` (tag 12, source 0xFD, id
    // 0xFDC00000 + car_idx, at the car).
    static Entity legacy_driver(std::uint32_t car_idx, const Entity& car);
    // An ambient traffic vehicle that runs on its own (the cars and vans TrafficSystem
    // drives: neutral, not the police fleet, on the lane net). Retail reads such a car's
    // own state (0x6A89D0's class 0xC / 0xD rows: +79, +88), never a person.
    static bool ambient_traffic(const Entity& e, const CityGrid& grid);
    // The staged gang garage (+0x19C): park tag-13 gang cars around each
    // active gang's HQ. stock_counts[g] = the sections 6-9 vehicle-list
    // size (pass empty when unknown); a minimum of 2 per gang stands in
    // for the task-46 buy-vehicles top-up. Returns spawn count.
    // G2B: min_garage 0 and model_zero (a v88 generated city's starting cars, Constants[6]
    // model-0 0x168 cars: 0x6CC190's first loop) seed exactly stock_counts[g].
    // KIT1: `authored` (when given) carries each gang's sections 6-9 vehicle list in file
    // order (GangDetail::vehicles: tag 12 van / tag 13 car with its +0x164 model, and the
    // record's sprite word); the k-th car seeded for a gang takes the k-th record's class,
    // as the gang loader 0x4474A0 builds each list entry (@0x448D9F). Cars past the list
    // (the staged minimum) keep the old model rule.
    struct AuthoredCar {
        std::uint8_t tag = 13;
        std::uint8_t model = 0;
        std::uint16_t sprite_row = 9;
        std::uint8_t gap54 = 0;   // packed +0x54 bits 3..6, 0x610430
    };
    static std::size_t seed_gang_garages(
        EntityStore& entities, const CityGrid& grid, const std::vector<GangDef>& gangs,
        const std::vector<int>& stock_counts, int min_garage = 2, bool model_zero = false,
        bool hq_spiral = false,
        const std::vector<std::vector<AuthoredCar>>* authored = nullptr,
        IRng* rng = nullptr, int max_garage = 10);
    // KIT1: a car built at run time (0x684660 / 0x4B79B0) parked by vt+0x3C(command +0x2D0):
    // hq_parking_cell from the HQ, then the lane pose. (0x614E10 ignores
    // 0x6161E0's return): on a 10,000-step miss the car stands at the spiral's LAST position
    // (the start + (50, 50) for the north first step), posed by that cell's code (the four
    // lane codes: lane_park_pose; any other: the start's subs 48 / 48 and the facing kept).
    // One rand(0x2F3) is drawn per placement (L170, the +0x60 bit 7 the recode does not hold)
    // when `rng` is given. False only when that last position is off the map: retail reads a
    // null cell there (an access violation), so the caller keeps its HQ-cell stand-in.
    static bool park_new_car_at_hq(const EntityStore& entities, const CityGrid& grid,
                                   int hq_col, int hq_row, Entity& car, IRng* rng = nullptr,
                                   const TrafficMoverWorld* claims = nullptr);
    // A car set down by the commit's weekly re-park (0x48FF60 L1264, vt+0x3C) has no
    // driver; its new place re-stamps the driverless-move sampler (the recode-only invariant).
    void note_placed(std::uint32_t entity_index, const Entity& car) {
        stamp_prev_pos(entity_index, car);
    }
    // Y4 ((3)): 0x6161E0's parking spiral from (col, row) for a car built
    // with no route and +0x4A 0 (0x614E10 via vt+0x3C, from 0x6CC190): first step north,
    // then east, south, west, runs 1, 1, 2, 2, ..., at most 10,000 steps; the first cell
    // inside the 5-cell margin, not the start, of type 0 with no vehicle, of lane code
    // 0/8, 1/9, 2/A or 3/B, with no vertex gate, whose partner lane (x + 1, x - 1, y + 1,
    // y - 1) is a type-0 cell with no vehicle. False when none (retail then parks off it).
    // last_col / last_row (optional) = the spiral's last position (retail's a3 on a miss).
    static bool hq_parking_cell(const EntityStore& entities, const CityGrid& grid, int col,
                                int row, int& out_col, int& out_row, int* last_col = nullptr,
                                int* last_row = nullptr, const TrafficMoverWorld* claims = nullptr);

    // Re-pair ambient drivers with their cars and rebuild the local indices
    // (bindings are transient across save/load, like meeting mode bits).
    void bind(EntityStore& entities, const CityGrid& grid);
    // KIT1: a gang car appended to the store at run time (World::mint_gang_car) joins the
    // fleet list bind() builds.
    void adopt_car(const EntityStore& entities, std::size_t i);
    void set_grid(const CityGrid* g) {
        if (g != grid_) route_dirty_ = true;
        grid_ = g;
    }
    // Round 19: the mover the journeys' cars drive on (0x617010 at boarding, the riders' code 6
    // at the arrival). Null: a boarded car stays where it stands and the ride ends at once.
    void set_traffic(TrafficSystem* t) { traffic_ = t; }
    // The river course (0x606540's table) the 0x4BFE00 gate reads.
    const RiverCourse& river_course() {
        if (route_dirty_) rebuild_river();
        return river_;
    }

    // ---- the order-travel hook (ai_Person_BeginTravel 0x4BFE00) ----------
    // Called by the order executor BEFORE it issues a walk leg. True = a
    // journey was staged (walk to the car -> board -> drive -> park ->
    // alight); the executor waits while riding() and re-issues the walk leg
    // from the parked position afterwards.
    bool maybe_start_journey(EntityStore& entities, std::size_t person_index,
                             std::uint16_t dest_col, std::uint16_t dest_row,
                             MovementSystem& movement);
    // Lane trucks (rest): the Export order's vt+0xE8 = 0x4C5940 (04C/004C5940.txt)
    // on the goods ledger's truck its phase 1 put in the man's car slot +0x154 (0x4CB340 @0x4CB54B).
    // He is not in a car (vt+0xA4), so: a walk plan to the car (0x407068 on the door point
    // 0x402F54 of the door 0x403C65 picks) ending in a type-10 car goal (+8 = this[85], +16 = the
    // destination, +22 the door); his followers (this[69]) get the same goal (start_crew_riders).
    // The car goal is the journey's: the door wait, the 0x6152B0 close for a class other than
    // 26 / 27 (0x4C3DD0 L611, ecx = +0x154 @0x4C436B: the van), the rider list, 0x617010 (errand 4:
    // the wait node popped, the destination := +0x12C), the arrival's code 6, the set-down. No gang
    // or distance gate (0x4C5940 has none; the van is on no gang list). False (the caller goes on to
    // phase 2 with no ride, as retail's exec does when 0x406F14 plans nothing) when the man is off
    // the map, already rides, or neither the van nor its kerb ring is reachable on foot. Lane
    // gaptraffic r25: a van another man holds is boarded as a second rider (0x4C5940 tests no driver).
    bool start_export_ride(EntityStore& entities, std::size_t person_index, std::size_t van_index,
                           std::uint16_t dest_col, std::uint16_t dest_row, MovementSystem& movement);
    // (lane police2): the lawyer's travel 0x75EC00 / 0x75ED20. His car is his own
    // one-car slot (+0xEC, this[59]: 0x531CF0 stores the given car there, replacing the old), not
    // a pick among the team's: the recode's lawyer holds his cars by car_holder1, the slot is
    // the last one given (the highest car_seq). No fetch radius (0x75ED20 walks to the car where
    // it stands); the gate is 0x75EC00's (vehicle_wanted's test on that car).
    bool maybe_start_own_car_journey(EntityStore& entities, std::size_t person_index,
                                     std::uint16_t dest_col, std::uint16_t dest_row,
                                     MovementSystem& movement);
    // The vehicle-or-walk gate of 0x4BFE00 and of the police squad's move
    // 0x744A70: true when `p` should take `car` to (dest_col, dest_row).
    bool vehicle_wanted(const Entity& p, const Entity& car, int dest_col,
                        int dest_row, int sub_x = 48, int sub_y = 48) const;
    // The caller applies the 0x5821A0 / 0x744A70 distance and river
    // gate. The head takes the explicit car (+0xB4 / +0xB8), as do
    // members via start_squad_man_ride. 0x582290.
    // Returns false (caller walks) when the car is unusable / no route. Lane gaptraffic r25: a car
    // another man holds is boarded as a second rider (0x744B60 tests no driver).
    bool start_squad_ride(EntityStore& entities, std::size_t person_index,
                          std::size_t car_index, std::uint16_t dest_col,
                          std::uint16_t dest_row, MovementSystem& movement);
    // Lane squads r11 (goal 10 per man; 0x744B60's per-man goal, 0x743CE0, 0x516A70
    // case 10): a squad man's own car goal on the head's car. The head's journey (a
    // start_squad_ride in its walk leg or door wait) names the car and the trip; the man gets a
    // journey of his own (squad_head1 = the head): his walk to the car, his own door (0x615410's
    // cursor), hidden at the end of his door wait (aboard), the arrival's code 6, then his own
    // door wait and a set-down at his own door point 0x615140. The head's Board waits for every
    // man (men_waiting_board). The man reserves nothing on the car and calls no 0x617010. False
    // when the head has no boarding journey or the man cannot take a new goal. No route
    // to the car still leaves a goal 10, in its door wait.
    bool start_squad_man_ride(EntityStore& entities, std::size_t man_index, std::size_t head_index,
                              MovementSystem& movement);
    bool riding(std::size_t person_index) const;
    // True while the man's journey is in its walk leg to the car (0x75ED20 / 0x4BFEE0 pushed a
    // type-2 walk goal over the type-10 car goal: the walk is the goal on top).
    bool fetching(std::size_t person_index) const;
    // Lane squads r9: the man's car goal 10 by sub-state: 1 (Board, the door wait), 2 (Drive), 3
    // (Alight); 0 with no journey or in its walk leg (a type-2 walk on top). `car1` (when not
    // null) := the journey's car, entity index + 1.
    int car_goal_sub_state(std::size_t person_index, std::uint32_t* car1 = nullptr) const;
    // Whole-list assignment (0x568CF0). The member loses his old ride and
    // receives the source's car goal, if any, after the unspent walk.
    void copy_member_ride(EntityStore& entities, std::size_t head, std::size_t man,
                          MovementSystem& movement, IRng& rng);
    // The rollover ends a backup squad's ride wherever it is.
    void end_ride(EntityStore& entities, std::size_t person_index, MovementSystem& movement);
    // 0x75EF50 / 0x4C0150: delete the matching occupant without an alight.
    void unlink_staff_rider(EntityStore& entities, std::size_t person_index, std::size_t car_index);
    // (0x460300, the weekly person reset): the man's order, and with it
    // the car goal in any phase, is deleted; the CAR is untouched (none of the reset's
    // callees is a vehicle function). Walking to the car / boarding: the journey is erased
    // and the car stays parked and free. Riding: the journey turns RIDERLESS (person1 0): the
    // car keeps its target and route and drives on alone to park (0x6121F0 case 2). Alight:
    // the car half runs, no person half. A car in limbo has its frozen trip erased
    // in every stage. The man's own state (aboard, vehicle_index1) is cleared; the caller
    // then sets him at the HQ. Returns true when a journey was ended.
    bool reset_trip(EntityStore& entities, std::size_t person_index, MovementSystem& movement);
    // The car is in limbo (0x618CD0 ran): kind Unknown on no list, Pos kept.
    static bool car_in_limbo(const Entity& car) {
        return car.kind == EntityKind::Unknown && car.car_holder1 == Entity::kCarNoList;
    }
    // (retail 0x4C5940 0x4C3DD0 case 10 / 0x4C9A60 case 6): a crew rides on
    // rider journeys of its own (start_squad_man_ride per man of the head's +0x114 list, started
    // by the head's journey; stage_journey / start_export_ride). board_passengers (the men within
    // two cells boarded at once, hidden, with no door) and alight_passengers (every rider set
    // down together on a kerb ring) are gone: each man walks to his door, boards, rides and
    // steps out at his own door; the head waits for them at both ends (men_waiting_board /
    // men_waiting_alight). The police squads' World-side riders keep World's own set-down.
    // Order recall: a person re-tasked while his journey was still
    // in the WALK-TO-CAR stage abandons the fetch — the journey serves an
    // order that no longer exists (the weekly recall/muster re-targeted
    // him), and a live fetch pins riding() (every new order breaks on it)
    // until the stall watchdog fires HALF A WEEK later. True = a stale
    // fetch was dropped (caller proceeds with its own travel decision);
    // false = no journey, a fetch for this same destination, or a
    // committed (boarded) ride the caller must keep waiting on.
    bool cancel_stale_fetch(std::size_t person_index, std::uint16_t dest_col,
                            std::uint16_t dest_row, EntityStore& entities,
                            MovementSystem& movement);

    // `aux`: the Furniture.dat part table for the door wait;
    // null keeps the fixed door dwell. `rng`: the sim stream the boarding
    // target draws from (0x617090 -> 0x6161E0 / 0x607B10); null = a
    // zero-draw stand-in (headless rigs without a World).
    void tick(EntityStore& entities, MovementSystem& movement,
              int tick_scale = 1, const VehicleAuxTable* aux = nullptr,
              IRng* rng = nullptr, const OrderSystem* orders = nullptr);

    // (0x4C3DD0): a driver whose ride just ended gets a plain walk to the
    // trip's destination, not a new drive decision. take_ended_rides() hands World each ended
    // driver journey (person, destination) once; OrderSystem::adopt_post_ride_walk issues the walk.
    struct EndedRide {
        std::uint32_t person1 = 0;
        std::uint16_t dest_col = 0, dest_row = 0;
    };
    std::vector<EndedRide> take_ended_rides() {
        std::vector<EndedRide> out;
        out.swap(ended_rides_);
        return out;
    }

    // ---- telemetry / invariants (tests + the live assert-count log) ------
    int journeys_started = 0;
    int journeys_completed = 0;   // parked, driver stepped out
    int journeys_aborted = 0;     // watchdog / no route / rider lost
    int journeys_reset = 0;       // Trip ended by the weekly person reset
    int journeys_recalled = 0;    // fetch dropped with its recalled order
                                  // (not an abort: the order is gone too)
    // (QA round 4): abort-cause breakdown, counted at the abort site.
    // The weekly sim digest prints the row (world.cpp); GOC_DRIVE_DEBUG=1
    // additionally logs one "[sim] journey abort:" line per event.
    enum AbortCause : int {
        kAbortRiderLost = 0,     // rider died / custody / arrested mid-trip
        kAbortCarLost = 1,       // car destroyed under the journey
        kAbortWalkOverdue = 2,   // walk-to-car leg watchdog (stalled fetch)
        kAbortTripOverdue = 3,   // whole-journey watchdog (route too slow)
        kAbortWalkUnroutable = 4,   // walk re-issue failed (car unreachable)
        kAbortStaleIds = 5,      // entity indices out of range (defensive)
        kAbortCauseCount = 6,
    };
    static const char* abort_cause_name(int cause);
    // True when GOC_DRIVE_DEBUG is set — gates the per-abort lines AND the
    // weekly digest journeys row. The counters are CUMULATIVE and not
    // serialized (bind() resets them), so an ungated digest row would
    // print lower counts on the loaded leg of an A/B replay compare and
    // re-open the zero-divergence contract (save-lane cross note,
    // v0.13.37): abort-rate soaks opt in; fidelity runs never see it.
    static bool debug_enabled();
    int abort_causes[kAbortCauseCount] = {};
    // Ticks where a tag-13 car that needs a driver moved with nobody at the
    // wheel (sampled every tick over the gang fleets and the parked neutral
    // cars; the ambient traffic moves itself, 0x7125C0; 0 = the driver
    // invariant holds).
    long long driverless_moves = 0;
    std::size_t active_journeys() const { return journeys_.size(); }
    // r24: the journeys that ride a car another man holds (Journey::co_rider).
    std::size_t co_rider_count() const {
        std::size_t n = 0;
        for (const Journey& j : journeys_) n += j.co_rider ? 1u : 0u;
        return n;
    }
    // (GOCS v96): there are no ambient drivers; always 0.
    // Kept for the driving pins' reads until main retires them.
    std::size_t ambient_driver_count() const { return 0; }

    // ---- [tperf] instrumentation (GOC_TPERF=1; print-only) --------
    // The journey half of the traffic pass: World dumps + resets these with
    // the TrafficSystem counters at each week rollover.
    struct PerfCounters {
        double t_tick = 0;           // whole DrivingSystem::tick seconds
        void reset() { *this = PerfCounters{}; }
    };
    const PerfCounters& perf_counters() const { return dperf_; }
    void reset_perf_counters() const { dperf_.reset(); }

private:
    // The common tail of the two travel hooks: the gate on `car_index`, the step out, the walk
    // leg to its boarding spot `wc` / `wr`, the reservation (lane police2 split it out).
    // start_squad_ride's tail (lane trucks shares it with start_export_ride): the walk leg to the
    // car or its kerb ring, the reservation, the journey. The callers did the checks.
    bool start_squad_ride_walk(EntityStore& entities, std::size_t person_index,
                               std::size_t car_index, std::uint16_t dest_col,
                               std::uint16_t dest_row, MovementSystem& movement,
                               bool co_rider = false);
    bool stage_journey(EntityStore& entities, std::size_t person_index, std::size_t car_index,
                       int pc, int pr, int wc, int wr, std::uint16_t dest_col,
                       std::uint16_t dest_row, MovementSystem& movement,
                       bool co_rider = false);
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): live
    // journeys (stage/route/dwell) + the entity aboard/vehicle/driver triple
    // round-trip so a mid-drive order resumes instead of re-deriving a
    // different fetch (bind()'s ambient re-pair still runs first; the loader
    // overlays the saved bindings on top).
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    struct Journey {
        std::uint32_t person1 = 0;    // rider (entity index + 1)
        std::uint32_t car1 = 0;       // vehicle (entity index + 1)
        std::uint16_t dest_col = 0, dest_row = 0;   // the order destination (goal +0x10)
        enum class Stage : std::uint8_t {
            WalkToCar,   // 0x4BFEE0 walk legs to the boarding point
            Board,       // door dwell, then hide the rider (goal-10 ph 1)
            Drive,       // the car drives on the mover until it calls its riders (ph 2)
            Alight,      // door dwell, then setPos(vehicle->pos) (ph 3)
        } stage = Stage::WalkToCar;
        int dwell = 0;
        // Goal +0x16: the door this rider uses (0x615410, 0xFF = not picked).
        std::uint8_t door = 0xFF;
        int ticks = 0;                      // watchdog age
        // Walk-stage stall watchdog: the pinned cell and the age when
        // the walker last left its ±1-cell neighbourhood. Serialized in the
        // GOCS v17 tail: the old "transient — a loaded journey
        // just re-measures" contract silently re-armed every in-flight
        // stall on load, handing the loaded world up to kWalkStallUnits of
        // extra walk budget — stalled fetches survived where the continuous
        // timeline aborted them, and the replay re-paced its collect/
        // movement work (the round-5 expansion-window divergence class).
        // Pre-v17 files keep the re-arm as the documented legacy default.
        int pin_col = -1, pin_row = -1;
        int pin_since = 0;
        // Lane squads r11 (GOCS v264 tail): a squad man's own car goal names his head (person1
        // of the head's journey); 0 = the head's / any other journey. The man's journey shares
        // the head's car, reserves nothing on it and starts no trip.
        std::uint32_t squad_head1 = 0;
        // Lane squads r12 (GOCS v267 tail): the squad head's own car goal (start_squad_ride: the
        // squad's goal 10, 0x744B60 / 0x582290): his door is picked when the goal is made (0x403C65
        // on his Pos, before his walk) and he is set down at its door point 0x615140 (0x743CE0 L578
        // sub-state 3). A man's journey that walks to his door point (not the car's board spot)
        // has door_walk: he boards when that walk goal is spent.
        bool squad_lead = false;
        bool door_walk = false;
        // Lane gaptraffic r24 (GOCS v291 tail; (i)): a man whose car slot names a car
        // that ANOTHER man holds (reserved or driving). Retail 0x4C5810 0x4C5940 test no
        // driver: he gets the type-10 goal on his slot car, boards (0x4C3DD0 case 10 sub-state 1: he
        // joins the car's rider list +0x28) and calls 0x617010 with his own destination, which
        // replaces the car's trip. He reserves nothing on the car, is set down at his own door like
        // a squad man and then walks to his own destination (his own ended ride). When the car's
        // driver slot is free at his boarding (or later in the ride) he takes it (the recode keeps
        // one driver slot per car, no retail field).
        bool co_rider = false;
    };

    bool push_board_walk(const Journey& j, const Entity& p, const Entity& car, int col, int row,
                         MovementSystem& movement) const;
    // True while a man of `head1`'s squad is still walking to the car or at his door (the head's
    // Board waits: 0x743CE0, every man's top goal 10 and not in sub-state 1).
    bool men_waiting_board(std::uint32_t head1, const std::vector<Entity>& all,
                           const OrderSystem* orders) const;
    // Any rider journey of this head's still open (his alight waits: 0x4C3DD0).
    bool men_waiting_alight(std::uint32_t head1) const;
    // A rider journey per man of the head's +0x114 list (0x4C5940).
    void start_crew_riders(EntityStore& entities, std::size_t head_index, MovementSystem& movement);
    // The man's set-down: setPos at his own door point 0x615140 (his j.door); where that cell is
    // not walkable, the kerb stand of alight_person_half. Frees nothing on the car.
    void alight_squad_man(Journey& j, Entity& p, Entity& car, MovementSystem& movement);
    // The kerb stand the head's set-down uses (the pavement within two cells, else the car's own
    // cell 16 px off); returns the cell chosen.
    void stand_at_kerb(Entity& p, const Entity& car, MovementSystem& movement, int& col,
                       int& row);
    bool door_wait(Journey& j, const Entity& p, Entity& car,
                   const VehicleAuxTable* aux, int tick_scale, bool boarding);

    const CityGrid* grid_ = nullptr;
    TrafficSystem* traffic_ = nullptr;
    // The door table of the tick in progress (the squad men's door points); transient, not saved.
    const VehicleAuxTable* tick_aux_ = nullptr;
    std::vector<Journey> journeys_;
    // The river course (0x606540's city[1254+2x] table), re-derived whenever the grid changes
    // (river_course.h).
    RiverCourse river_;
    bool route_dirty_ = true;
    // Previous tick's packed positions per tag-13 vehicle entity index —
    // the driverless-move sampler's memory. A re-park (note_placed) re-stamps
    // the slot so the sampler never reads it as a driverless move.
    std::vector<std::uint32_t> veh_prev_pos_;
    std::vector<std::uint32_t> veh_indices_;
    void stamp_prev_pos(std::uint32_t entity_index, const Entity& car);
    // [tperf] counters (mutable: read-side accessors stay const).
    mutable PerfCounters dperf_;

    void rebuild_river();
    // True when the mover called the car's riders this tick (TrafficSystem::rider_calls).
    bool car_called(std::uint32_t car1) const;
    void alight(Journey& j, EntityStore& entities, MovementSystem& movement);
    // alight's car half (the previous-pos stamp): the whole of a riderless trip's
    // arrival.
    // The car itself stands where the mover parked it.
    void park_car_half(Journey& j, EntityStore& entities);
    void alight_person_half(Journey& j, Entity& p, Entity& car, MovementSystem& movement);
    void abort_journey(Journey& j, EntityStore& entities,
                       MovementSystem& movement);
    // Count + (GOC_DRIVE_DEBUG) log one abort with its cause.
    void count_abort(int cause, const Journey& j, const EntityStore& entities);
    void sample_driverless_moves(EntityStore& entities);
    std::vector<EndedRide> ended_rides_;   // Transient, drained by World the same tick
};

}  // namespace goc::core
