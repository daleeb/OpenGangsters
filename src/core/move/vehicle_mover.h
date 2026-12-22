// S3a: the vehicle mover's manoeuvre-script player and node-axis mover, transcribed from
// retail (the small-family vans / cars, tag 12 / 13). These are the leaf routines of the per-tick
// mover 0x611300 -> step executor 0x6121F0; they act on a VehicleMoverState and the
// car's widened position, and touch no map state except the one lookahead cell 0x613350 reads.
//
//   0x609A90  widen Pos6 -> {i16 col, row, sx, sy}        0x606390  narrow it back
//   0x6099E0  the unset position {-1, -1, 48, 48}         0x609A00  the +200-bias 96-px normalise
//   0x613680  heading -> step vector (+0x64 .. +0x78, +0x50)
//   0x613B60  fixed-point segment step (major +-budget, minor HIWORD(ratio * budget), carry +0x74)
//   0x613DC0  the script sub-steps due at the remaining length (ops 0 / 1 / 2 / 3 / 5 / 7)
//   0x6137D0  script start (the skid substitution 0 / 1 -> 6 / 7)
//   0x6138A0  script player (the end-of-script cross-sub snap)
//   0x613350  node-axis mover (snap + pop at the node, the park-request refresh of the next node)
//   0x617490  run to the cell edge (sub 0 / 95)        0x616F50  cell-edge brake
//   0x617540  cell-edge stop short by the car's gap (+0x54 bits 3-6)
//   0x618C50 / 0x5F25B0  pop the head node
//   0x6144D0 / 0x614400  bump / drop the four claim counters (+0x2C bits 8-23) over the lookahead
//   0x614340 / 0x614040  set / clear the car's directional nibble (+0x2C bits 0-3)
//
// 0x611300 / 0x6121F0, the lookahead build 0x6145C0 and the junction queues landed
// (TrafficMoverWorld, traffic_mover.h, drives every ambient car).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/entity/vehicle_mover_state.h"
#include "data/xtx/vehicle_script.h"

namespace goc::core {

// 0x609A90's widened Pos6: words {col, row, sub_x, sub_y} (the subs may leave 0..95 between
// normalises).
struct MoverXPos {
    std::int16_t col = 0, row = 0, sx = 0, sy = 0;
    bool operator==(const MoverXPos&) const = default;
};

MoverXPos mover_widen(const MoverPos6& p);     // 0x609A90
MoverPos6 mover_narrow(const MoverXPos& p);    // 0x606390
MoverXPos mover_unset_xpos();                  // 0x6099E0
void mover_normalise(MoverXPos& p);            // 0x609A00

// typeRec[0]: the heading count N (16 for every stock record; 0x613DC0 / 0x6137D0 / 0x613350 take
// headings mod N and N / 4, N / 2, 3N / 4 as the axis headings).
inline int mover_heading_count(const data::TrafficTypeRecord& t) { return t.b[0]; }

// What a mover routine needs besides the car: the type record (+0x120), the script manager
// (city+0x2590), and for 0x613350 the lookahead slot-1 cell (+0x98): present, its vt+0x20 type
// byte, its +0x2C claim word.
struct MoverCtx {
    const data::TrafficTypeRecord* type = nullptr;
    const data::VehicleScriptTable* scripts = nullptr;
    bool next_cell = false;
    std::uint8_t next_cell_type = 0;
    std::uint32_t next_cell_claims = 0;
};

void mover_build_vector(VehicleMoverState& m, const data::TrafficTypeRecord& t);       // 0x613680
void mover_run_substeps(VehicleMoverState& m, const MoverCtx& c, int remaining);         // 0x613DC0
int mover_segment_step(VehicleMoverState& m, const MoverCtx& c, int budget, MoverXPos& p);  // 0x613B60
void mover_start_script(VehicleMoverState& m, const MoverCtx& c, std::uint16_t id);      // 0x6137D0
// 0x6138A0. `scale` is city+0x16D8 (the wait countdown step).
int mover_play_script(VehicleMoverState& m, const MoverCtx& c, int budget, MoverXPos& p, std::uint8_t scale);
int mover_axis_step(VehicleMoverState& m, const MoverCtx& c, int budget, MoverXPos& p);  // 0x613350
bool mover_pop_node(VehicleMoverState& m);                                              // 0x618C50

// The cell-edge tests on the car's own Pos6 subs (+8 / +9 of the object), by the major axis of the
// current vector. 0x617490: 1 and the subs at the edge with `budget` reduced, else 0.
int mover_reach_edge(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int& budget);
// 0x616F50 (`dist` = this tick's travel, `margin` = the room wanted): 1 free, -1 brake, 0 clamped
// at sub 0 / 95 (stop).
int mover_edge_brake(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int dist, int margin);
// 0x617540: as 0x616F50 with the edge held short by the gap (+0x54 & 0x78) >> 3.
int mover_edge_stop_short(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int dist, int margin);

// The cells the claim routines touch, resolved by the caller (retail holds cell pointers): the
// lookahead slot i's cell (+0x84 + 12 i + 8) and the cell lookup 0x402851(col, row). Each returns
// the cell's +0x2C claim word, or nullptr for no cell; `type` gets the cell's vt+0x20 type byte.
class MoverCells {
public:
    virtual ~MoverCells() = default;
    virtual std::uint32_t* slot_claims(std::size_t slot) = 0;
    virtual std::uint32_t* claims_at(int col, int row, std::uint8_t& type) = 0;
};

// 0x6144D0 / 0x614400 on one claim word for one slot's flags (bit 2 -> bits 8-11, bit 0 -> 12-15,
// bit 3 -> 20-23, bit 1 -> 16-19; +1 saturating at 15 / -1 stopping at 0).
std::uint32_t mover_claim_bump_word(std::uint32_t w, std::uint32_t slot_flags);
std::uint32_t mover_claim_drop_word(std::uint32_t w, std::uint32_t slot_flags);
// The whole routines: every slot until x == 0xFF or the depth +0x144 (the loop body runs at least
// once).
void mover_claims_bump(const VehicleMoverState& m, MoverCells& cells);   // 0x6144D0 (thunk 0x404B6A)
void mover_claims_drop(const VehicleMoverState& m, MoverCells& cells);   // 0x614400 (thunk 0x407CF7)
// 0x614340 (thunk 0x407234) / 0x614040 (thunk 0x408783). `col` / `row` are the car's Pos6 cell.
void mover_claim_set(const VehicleMoverState& m, MoverCells& cells, int col, int row);
void mover_claim_clear(const VehicleMoverState& m, MoverCells& cells, int col, int row);

// 0x614100 (thunk 0x404EF8): the lookahead slot's approach code (the nibble mask 0x6145C0 stores in
// the slot's +4 bits 0-3) for a step of (dx, dy) from a position with subs (sx, sy) toward `node`
// (nullptr: no node). All values signed bytes, as retail reads them.
int mover_lookahead_mask(std::int8_t sx, std::int8_t sy, std::int8_t dx, std::int8_t dy, const MoverNode* node);

// What 0x6145C0 reads besides the claim cells: the cell lookup 0x402851 (its +0x2C claims, vt+0x20
// type and +0x30 word), the junction type of a vertex (city+0x86FC[index] +0, -1 for an empty
// slot), the objects on a cell (0x4053F8 / 0x407B5D: class byte +10, byte +79, an id), the
// shared RNG (0x408D96) and the vertex leave 0x47C910 (thunk 0x402117).
struct MoverCellObject {
    int id = -1;
    std::uint8_t cls = 0;   // +10
    std::uint8_t b79 = 0;   // +79
};
class MoverWorld : public MoverCells {
public:
    // nullptr when there is no cell; `type` / `word30` filled when there is one.
    virtual std::uint32_t* cell_claims(int col, int row, std::uint8_t& type, std::uint32_t& word30) = 0;
    virtual int vertex_type(std::uint32_t index) = 0;
    virtual void cell_objects(int col, int row, std::vector<MoverCellObject>& out) = 0;
    virtual int rand(int id) = 0;
    virtual void leave_vertex(std::int32_t vertex) = 0;
};

// 0x6145C0 (thunk 0x403012): rebuild the 12-slot lookahead from the node list, re-claim it, and
// find the leader +0x148 (its id, -1 for none; not mover state). `col` / `row` / `sx` / `sy` are
// the car's Pos6. The slot cell pointers retail keeps are re-resolved by the MoverCells from the
// slot's x / y (null unless that cell's vt+0x20 is 0).
int mover_build_lookahead(VehicleMoverState& m, MoverWorld& w, int col, int row, std::int8_t sx, std::int8_t sy);

// ---- stage 4: the per-tick mover 0x611300 ----
// The vehicle object's fields 0x611300 reads besides the mover state (retail keeps both on one
// object; here the TrafficSystem supplies them when it wires the mover). Not saved state.
struct MoverBody {
    std::uint8_t cls = 12;          // +10 (8 = the class with no seats; 9 / 10 never move)
    std::int16_t sprite = 0;        // +12 (the city+0x940 animation record)
    std::uint8_t facing = 0;        // +14
    MoverPos6 pos;                  // +4
    std::vector<std::int8_t> seat_frame, seat_rate;   // +0x1C / +0x20, +0x18 entries
    int leader = -1;                // +0x148 (0x6145C0 sets it)
};

class VertexCars;
struct VertexQueue;

// The world side of 0x611300 ( "Stage 4 design").
class MoverTickWorld : public virtual MoverWorld {
public:
    virtual std::uint8_t scale() = 0;                      // city+0x16D8
    virtual void prune_followers() = 0;                    // the +40 rider list
    virtual void set_pos(const MoverPos6& p) = 0;          // vt+4 (0x615E80)
    // city+0x940 animation records: the seat frame count (record `sprite` +12 -> +8 seat + 4 ->
    // +8 facing + 2) and the door-timer frame count (record `anim` +4 -> +8 sub + 4 -> +12 facing).
    virtual int seat_frame_count(std::int16_t sprite, int seat, std::uint8_t facing) = 0;
    virtual int door_frame_count(int anim, int sub, std::uint8_t facing) = 0;
    virtual int leader_target_speed(int leader) = 0;       // the leader's +0x48
    virtual VertexQueue* vertex(std::int32_t index) = 0;   // city+0x86FC[index]
    virtual VertexCars& vertex_cars() = 0;
    virtual int self_car() = 0;                            // this car's id in vertex_cars()
    virtual void step(int budget) = 0;                     // 0x6121F0 (thunk 0x401D2A)
};

// 0x611300 (vt+0x38 via 0x606050 / 0x5FA320 -> 0x4030DA).
void mover_tick_611300(VehicleMoverState& m, MoverBody& b, MoverTickWorld& w, const data::TrafficTypeRecord& t);

// ---- stage 5a: the S5 node-list builders and the arrival routines ----
// 0x5F62E0 (thunk 0x407B99): append a kind-1 PULL_OUT (script 3) node at `at`.
void mover_push_pull_out(VehicleMoverState& m, const MoverPos6& at);
// 0x5F7E30 (thunk 0x403F12): append copies of `src` (0x5F7DC0: the +8 / +9 bytes for kinds 0 / 2,
// the +8 word for kind 1, nothing at +8 for other kinds).
void mover_append_nodes(VehicleMoverState& m, const std::vector<MoverNode>& src);
// 0x5F6410 (thunk 0x4076E4): the park nodes for `target` approached from `from`: a U_TURN (script
// 4) when exactly one of col / row differs, then PARK (script 2), then the kind-2 arrival node
// with +8 = a3, +9 = a4.
void mover_park_nodes(VehicleMoverState& m, const MoverPos6& target, std::uint8_t a3, std::uint8_t a4,
                      const MoverPos6& from);

// What the arrival routines read besides MoverWorld: the cell's +41 code, the parking resolve
// 0x6161E0 (thunk 0x408D2D: from, the found Pos6, its flag, the a5 mode) and the route build
// 0x618360 (thunk 0x40940D) into this car's node list.
class MoverRouteWorld : public virtual MoverWorld {
public:
    virtual int cell_code(int col, int row) = 0;   // -1 for no cell
    virtual bool resolve_6161E0(const MoverPos6& from, MoverPos6& out, bool& flag, int a5) = 0;
    // `to` is retail's a3: 0x618360 rewrites it in place (0x60C0D0 / 0x607B10 on a building target,
    // then 0x5F2F60's tail Pos6) before storing it in +0x12C; callers that reuse it see the new value.
    virtual void build_route_618360(VehicleMoverState& m, const MoverPos6& from, MoverPos6& to) = 0;
};

// 0x615730 (vt+0x40, the mounted arm of 0x6121F0 L163) and 0x615970 (thunk 0x403062, the
// unmounted arm). `b` gives the car's Pos6 (+4) and class (+10).
void mover_arrive_mounted_615730(VehicleMoverState& m, const MoverBody& b, MoverRouteWorld& w);
void mover_arrive_615970(VehicleMoverState& m, const MoverBody& b, MoverRouteWorld& w);

// ---- stage 5b: the step executor 0x6121F0 ----
// What 0x6121F0 reads besides the tick and route worlds. The car's own cell (+0x124) is the cell at
// MoverBody::pos (0x615E80, vt+4, re-resolves it on every set-pos); its +0x2C word is cell_claims()
// and its +41 code cell_code().
class MoverStepWorld : public MoverTickWorld, public MoverRouteWorld {
public:
    virtual const data::VehicleScriptTable* scripts() = 0;   // city+0x2590 (0x6137D0 / 0x6138A0)
    virtual void journey_617090(VehicleMoverState& m) = 0;   // 0x617090 (thunk 0x4035B2), +0x60 bit 6
    // 0x5F5BE0 (thunk 0x4065E6): `probe` (the car's Pos6) := `to` on its cell, or the opposite-lane test.
    virtual bool arrival_5F5BE0(MoverPos6& probe, const MoverPos6& to) = 0;
    // One round of the empty-list resolve: 0x606AF0 (thunk 0x402D42) from `from`, then
    // 0x60C0D0 (0x407509) and 0x607B10 (0x4021DA) on the result. 0x6161E0 is MoverRouteWorld's.
    virtual MoverPos6 pick_lane_point(const MoverPos6& from) = 0;
    // 0x5F2F60 (thunk 0x4013F2) on this car's list (+0x114): from, to (written back), a4, the
    // start heading dx / dy.
    virtual void plan_5F2F60(VehicleMoverState& m, const MoverPos6& from, MoverPos6& to, int a4, int dx, int dy) = 0;
    // The rider list +0x28: vt+0x5C(0, 6) on each rider of class 0x12 / 0x14 / 0x1A-0x1C / 0x1E / 0x1F.
    virtual void notify_riders() = 0;
    // L421 / L513 / L782: +0x44 := 1 and the rider cursor +0x30 := the +0x28 head.
    virtual void set_arrived() = 0;
    // The +0x13C errand record's +0x10 flags (nullptr with no record), the line test 0x609200 (thunk
    // 0x407C1B) from the car to the record's object, and 0x6177A0 (thunk 0x401636) on that object.
    virtual std::uint32_t* errand_flags() = 0;
    virtual bool errand_line_609200() = 0;
    virtual void errand_6177A0(VehicleMoverState& m) = 0;
    // Errand 3: the record's vehicle: its Pos6 (+4), its own cell's +41 code (+0x124) and its list
    // (+0x114). False when there is none.
    virtual bool errand_vehicle(MoverPos6& pos, int& cell_code, std::vector<MoverNode>& nodes) = 0;
};

// 0x6121F0 (thunk 0x401D2A): spend `budget` pixels on the node list (kinds 0 / 4 the axis mover,
// 1 the scripts, 2 park, 3 hold), and with an empty list run the errand's state machine. Returns
// what is left of the budget (0x611300 ignores it).
int mover_step_6121F0(VehicleMoverState& m, MoverBody& b, MoverStepWorld& w, const data::TrafficTypeRecord& t,
                      int budget);

// Not retail (gaptraffic round 10): a pass cap on the mover's open loops (0x6121F0's budget loop,
// 0x6138A0's script loop, 0x6121F0 the target draw). Retail spends its budget in a few
// passes; a loop that passes kMoverPassCap times is a port bug. It prints the car to stderr and
// then aborts when mover_spin_fatal() is set (goc_tests sets it, so a spin fails the run instead of
// hanging it), else it ends the loop (the car waits this tick).
inline constexpr int kMoverPassCap = 1 << 16;
bool& mover_spin_fatal();

}  // namespace goc::core
