// Wiring (lane gaptraffic round 6): the sim side of the retail vehicle mover. One
// TrafficMoverWorld implements MoverStepWorld over TrafficSystem's ambient cars and the CityGrid,
// and runs 0x611300 (-> 0x6121F0) per car when TrafficSystem::set_retail_mover(true) is on.
//
// It owns what retail keeps on the cells and the city while cars drive: the +0x2C claim word of
// every cell (seeded from CityGrid::Cell::claims, the section-2 stream / the generator), the
// junction vertex queues city+0x86FC (from CityGrid::road_vertices(), head / tail -1), the per-car
// queue links +0x134 / +0x138 and the leader +0x148.
//
// The route pieces are retail's (lane gaptraffic round 8): build_route_618360 is 0x618360 whole
// (the start heading, the building-target fix, the leading kind-1 keep, 0x614040, 0x5F2F60 with its
// post-passes 0x5F3560 / 0x5F31E0 on the car's own list, the park split, the +0x12C claims move and
// 0x6145C0), and resolve_6161E0 is 0x6161E0 whole (the route walk, then the LABEL_109 spiral).
// Still not retail (the switch stays OFF by default; Round 8):
//   - a car with no PCORE mover image is seeded from 0x610F50 at its spawn position (the spawn's own
//     placement is kept; no 0x6161E0 re-placement; Round 14);
//   - the door-timer frame counts (+0x14C / +0x150, records 34-36) answer 1. Unreachable, as in
//     retail: no routine arms a unit (0x617840 is dead code; gaptraffic r20, MoverSeatTimer).
// Round 19: the Drive stage of a journey is the mover's. Boarding calls 0x617010 (journey_617010
// below), which sets +0x15C and runs 0x617090 (journey_617090); the car's arrival (0x6121F0's
// vt+0x5C(0, 6) to its riders, notify_riders) is handed to TrafficSystem::rider_calls().
// The part frames (+0x1C / +0x20, 0x611300) are the entity's aux phases / directions with
// the city+0x940 counts from the VehicleAuxTable (round 14).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/entity/entity.h"
#include "core/move/vehicle_mover.h"
#include "core/move/vertex_queue.h"
#include "core/rng/rng.h"

namespace goc::data {
struct VehicleScriptTable;
}

namespace goc::core {

class RailSystem;
class TrafficSystem;
class CityGrid;
struct Cell;
struct VehicleAuxTable;

// 0x5F3560 (thunk 0x401B68), 0x5F2F60's first post-pass: from the list's first kind-0 node to its
// tail, each node's subs by the turn it makes into the next node and its cell's +41 code (an avenue
// cell, code 0x36, by the node's place in the avenue band: rand(0x2FF..0x306) & 1 inside it); the
// tail's subs by its own step. The previous node's subs carry in (the first takes `from`'s). False
// (the pass stops there) on a missing or non-type-0 cell or a code the turn does not accept.
bool route_lane_subs_5F3560(std::vector<MoverNode>& list, const MoverPos6& from, const CityGrid& g, IRng& rng);
// 0x5F31E0 (thunk 0x407F77), the second post-pass: a kind-1 corner script node (+8 = 0 or 1 by the
// turn's hand, Pos6 {-1, -1, 48, 48}) between each pair of kind-0-onward nodes whose steps turn from
// one axis to the other, and the first node of the pair pulled back 48 px against its step (0x609A00
// normalised). False when the list has fewer than two nodes or no kind-0 node.
bool route_corner_nodes_5F31E0(std::vector<MoverNode>& list, const MoverPos6& from);

class TrafficMoverWorld final : public MoverStepWorld {
public:
    explicit TrafficMoverWorld(const data::VehicleScriptTable* scripts) : scripts_(scripts) {}
    // A copy is a deep copy of the world (claims, queues, links); its queue links point at itself.
    TrafficMoverWorld(const TrafficMoverWorld& o) : MoverStepWorld(o) { copy_from(o); }
    TrafficMoverWorld& operator=(const TrafficMoverWorld& o) {
        if (this != &o) copy_from(o);
        return *this;
    }

    // Seed the claim words, the vertex queues and every car's links; with `seed_cars`, seed a car
    // with no PCORE image from 0x610F50 (errand 0, parked on its cell). A save load binds without
    // it (the cars' mover state is the saved one) and lays the saved claims / queues / links over.
    void bind(TrafficSystem& ts, EntityStore& es, bool seed_cars = true);
    // The weekly rollover's vehicle walks (0x65FA00 @0x6603E2 / @0x660408 / @0x660487): every
    // vertex queue emptied (0x47F150), then 0x615B90 on the vans, then the cars.
    void weekly_reseat(TrafficSystem& ts, EntityStore& es, IRng& rng, const VehicleAuxTable* aux);
    // Point the world at car `k` (its mover state, body, type record) as tick() does before
    // 0x611300; tests use it to call the route pieces directly.
    void select_car(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k);
    MoverBody& body() { return body_store_; }
    // One city tick: 0x611300 on every car in TrafficSystem::step_order() (round 18: the gang cars
    // in 0x6D7AD0's walk; round 19: then the police cars, 0x663EF0; then the vans
    // +0x23C, then the cars +0x25C: 0x663EF0).
    void tick(TrafficSystem& ts, EntityStore& es, IRng& rng, int scale, RailSystem* trams = nullptr);
    // Round 21: 0x611300 on the one car `k` (a ledger truck: 0x41DFA0's vt+0x38, @0x41E126 path).
    void step_one(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, int scale);
    // Round 21: the van's vt+0x30 = 0x605FE0 (060/00605FE0.txt) -> 0x610F50 (061/00610F50.txt) on car
    // `k` at `at`: 0x6161E0(at, mode 1) the seat (its return not read), posed by the seat's code,
    // the seat held, the fresh mover fields, the stop roll rand(0x2EC) % 7; then +0x50 / +0x49 := 3.
    void place_610F50(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, const MoverPos6& at);
    // Round 21: vt+0x34 = 0x615B90 on the one car `k` (weekly_reseat's per-car body; no queue empty).
    void reseat_615B90(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, const VehicleAuxTable* aux);
    // Round 21: 0x618A20 (061/00618A20.txt) on car `k`: placed at `from` (off the map: vt+0x30) or
    // re-seated at the stop near it (vt+0x34); errand 4; +0x12C := the stop near `to` (its cell
    // |= 0x40, | 0x20 mounted); `a6`: a kind-2 node at `to` pushed in front (0x404E53 = 0x5F2540);
    // +0x60 bit 7 cleared.
    void send_618A20(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, const MoverPos6& from,
                     const MoverPos6& to, bool a6);
    // Round 21: 0x408D2D = 0x6161E0(at, out, &flag, 1) with car `k` selected (0x41DFA0's turn-back).
    bool resolve_stop(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, const MoverPos6& at,
                      MoverPos6& out);
    // Round 19: 0x617010 (thunk 0x4036BB; 061/00617010.txt) on car `k`, from the driver's boarding
    // (0x4C3DD0 L756 with the goal's +0x10). An errand of kind 4: the head node is popped
    // (0x402BC1) and `dest` := +0x12C. Otherwise +0x15C := `dest` and 0x617090 runs.
    void journey_617010(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, MoverPos6& dest);
    // Lane squads r9: vt+0x40 = 0x615730 (mover_arrive_mounted_615730) on car `k`, called from
    // outside the step (the squad's in-car switch, 0x745E70).
    void arrive_615730(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k);
    // Round 18: 0x614E10's tail (061/00614E10.txt) on car `k` standing at its new place
    // (the caller's spiral and pose: DrivingSystem::park_new_car_at_hq / hq_parking_cell). `fresh`
    // = a car just built (0x5FA0D0 / 0x605EB0 -> 0x60FCA0: no target, no errand, +0x54 bits 0-2
    // clear) whose creator then sets +0x54 bit 2 (0x6CC190 L242, 0x684660 L95 / L117, 0x4B79B0
    // L222 / L242); otherwise a re-park (0x48FF60 L1264) of a listed car.
    void seat_614E10(TrafficSystem& ts, EntityStore& es, std::size_t k, bool fresh);
    // Round 18: the links of a car appended to TrafficSystem::cars_ (none), and of one removed from
    // it (0x618CD0: its vertex queue left, the claims dropped; every link above it renumbered).
    void add_car();
    void remove_car(TrafficSystem& ts, EntityStore& es, std::size_t k);

    const std::vector<std::uint32_t>& claims() const { return claims_; }
    std::uint32_t claims_at_cell(int col, int row) const;
    // Saved state (GOCS v239): the claim words, the vertex queues, the per-car links.
    std::vector<std::uint32_t>& claims_mutable() { return claims_; }
    const std::vector<VertexQueue>& vertex_queues() const { return verts_; }
    std::vector<VertexQueue>& vertex_queues_mutable() { return verts_; }
    const std::vector<std::uint8_t>& vertex_present() const { return vert_present_; }
    const std::vector<int>& next_links() const { return next_; }
    const std::vector<int>& prev_links() const { return prev_; }
    const std::vector<int>& leaders() const { return leader_; }
    std::vector<int>& next_links_mutable() { return next_; }
    std::vector<int>& prev_links_mutable() { return prev_; }
    std::vector<int>& leaders_mutable() { return leader_; }

    // ---- MoverCells / MoverWorld ----
    std::uint32_t* slot_claims(std::size_t slot) override;
    std::uint32_t* claims_at(int col, int row, std::uint8_t& type) override;
    std::uint32_t* cell_claims(int col, int row, std::uint8_t& type, std::uint32_t& word30) override;
    int vertex_type(std::uint32_t index) override;
    void cell_objects(int col, int row, std::vector<MoverCellObject>& out) override;
    int rand(int id) override;
    void leave_vertex(std::int32_t vertex) override;
    // ---- MoverTickWorld ----
    std::uint8_t scale() override { return static_cast<std::uint8_t>(scale_); }
    void prune_followers() override {}
    void set_pos(const MoverPos6& p) override;
    int seat_frame_count(std::int16_t sprite, int seat, std::uint8_t facing) override;
    // Never read: 0x611300 asks only for an armed unit, and nothing arms one (r20).
    int door_frame_count(int, int, std::uint8_t) override { return 1; }
    int leader_target_speed(int leader) override;
    VertexQueue* vertex(std::int32_t index) override;
    VertexCars& vertex_cars() override { return links_; }
    int self_car() override { return static_cast<int>(cur_); }
    void step(int budget) override;
    // ---- MoverRouteWorld ----
    int cell_code(int col, int row) override;
    bool resolve_6161E0(const MoverPos6& from, MoverPos6& out, bool& flag, int a5) override;
    void build_route_618360(VehicleMoverState& m, const MoverPos6& from, MoverPos6& to) override;
    // ---- MoverStepWorld ----
    const data::VehicleScriptTable* scripts() override { return scripts_; }
    // Round 19: 0x617090 (thunk 0x4035B2; 061/00617090.txt) on the selected car.
    void journey_617090(VehicleMoverState& m) override;
    bool arrival_5F5BE0(MoverPos6& probe, const MoverPos6& to) override;
    MoverPos6 pick_lane_point(const MoverPos6& from) override;
    void plan_5F2F60(VehicleMoverState& m, const MoverPos6& from, MoverPos6& to, int a4, int dx, int dy) override;
    // Round 19: vt+0x5C(0, 6) down the rider list +0x28: TrafficSystem::rider_calls() gets the car.
    void notify_riders() override;
    void set_arrived() override {}
    std::uint32_t* errand_flags() override { return nullptr; }
    bool errand_line_609200() override { return true; }
    void errand_6177A0(VehicleMoverState&) override {}
    bool errand_vehicle(MoverPos6&, int&, std::vector<MoverNode>&) override { return false; }

private:
    struct Links : VertexCars {
        TrafficMoverWorld* w = nullptr;
        std::uint32_t& f140(int car) override;
        int& next(int car) override;
        int& prev(int car) override;
    };

    std::size_t cell_index(int col, int row) const;   // npos off the map
    const Cell* cell_at(int col, int row) const;       // 0x402851 (0x664D50): null off the map
    // 0x5F2F60 (thunk 0x4013F2) on the car's own list: the arms, 0x5F3560, 0x5F31E0, the terminal
    // fix on the list's tail; `to` := the tail's Pos6.
    bool plan_on_list(std::vector<MoverNode>& list, const MoverPos6& from, MoverPos6& to, int a4, int dx, int dy);
    VehicleMoverState& mv();
    void copy_from(const TrafficMoverWorld& o);
    void step_car(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k);   // 0x611300 on car k

    const data::VehicleScriptTable* scripts_ = nullptr;
    TrafficSystem* ts_ = nullptr;
    EntityStore* es_ = nullptr;
    IRng* rng_ = nullptr;
    const data::TrafficTypeRecord* type_ = nullptr;
    MoverBody* body_ = nullptr;
    MoverBody body_store_;
    int scale_ = 1;
    std::size_t cur_ = 0;
    std::size_t fw_ = 0, fh_ = 0;
    std::vector<std::uint32_t> claims_;
    std::vector<VertexQueue> verts_;
    std::vector<std::uint8_t> vert_present_;
    std::vector<int> next_, prev_, leader_;
    Links links_;
};

}  // namespace goc::core
