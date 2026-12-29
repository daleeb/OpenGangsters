// Big-family person movement — port of the movement core recovered in
// Stride-byte locked walking (§5.2: the anim
// bank's per-frame rate bytes ARE px distances), frame advance/wrap (§5.3),
// instant 8-facing quantization via the ctor tables (§5.4), 96-px cell
// crossing with re-registration (§5.5), and the Actions.xtx
// (animSet, action) -> animId remap (§8).
//
// This increment drives AMBIENT behavior (outdoor persons wander between
// adjacent walkable cells and idle); the order/goal executors (tactical AI)
// will drive the same primitives with real destinations.
#pragma once

#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/river_course.h"
#include "core/rng/rng.h"
#include "data/xtx/actions_table.h"

namespace goc::core {

class TrafficSystem;
class CivilianDirector;

// Shape of one anim row facing (from PeopleSprites.dat): frame count + the
// per-frame stride bytes ("rates"). Injected by the app so the core stays
// asset-free; when absent the mover falls back to 12-frame/2px walking.
struct AnimFacingShape {
    std::uint8_t n_frames = 0;
    std::vector<std::int8_t> strides;
};
using AnimBankShape = std::vector<std::vector<AnimFacingShape>>;  // [animId][facing]

class MovementSystem {
    bool fix_original_bugs_ = false;
public:
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    bool fix_original_bugs() const { return fix_original_bugs_; }
    MovementSystem();   // seeds quad_rows_ with the stock section-11 plane

    // t8 facing table (city+0x94C, spec §5.4): index (sx+1)*3 + (sy+1).
    static std::uint8_t facing_from_delta(int dx, int dy);
    static std::uint8_t flip_from_delta(int dx, int dy);   // t8f (city+0x955)
    // The face-a-position quantizer 0x5D7FA0 (thunk 0x407356;).
    // (dx, dy) = target - me in WORLD px (96 per fine
    // cell + the sub bytes); `facings` = the current anim row's facing count
    // (anim table +4: 8, or 16 for the 16-facing rows). 8: the 2:1 octant
    // rule (|dy|/2 > |dx| zeroes dx, then |dx|/2 > |dy| zeroes dy) into
    // t8 / t8f; otherwise the quarter-band quantizer into t16 (city+0x969),
    // flip = (facing + 8) & 15.
    static void face_toward(int dx, int dy, int facings, std::uint8_t& facing,
                            std::uint8_t& flip);

    void set_grid(const CityGrid* grid) {
        if (grid != grid_) cache_valid_ = false;   // scene reload / re-anchor
        grid_ = grid;
    }
    // S39 (C18.2): the door scan 0x6071E0 a walk inside a building starts from (0x564060).
    void set_door_finder(const CivilianDirector* d) { door_finder_ = d; }
    // Part 2 (lane gaps1to1 r3): whether a person's vt+0x80 draws at a goal
    // end with no route node left: 0x5D7110 (every class but 28 / 29 / 31) and 0x519470 (17 / 18)
    // test only the order record +0x54, so a man who holds an order draws (World: his class is
    // not 28 / 29 / 31 and his order queue has a current order). Unset: no such draw.
    void set_vt80_order_gate(std::function<bool(std::size_t)> f) { vt80_order_gate_ = std::move(f); }
    // S39: a walk from (fc, fr), inside a building, starts at a door the scan finds (the
    // plan sets the walker down there; see pick_directed_step).
    bool door_start(int fc, int fr) const;
    void set_actions(const data::ActionsTable* actions) { actions_ = actions; }
    const data::ActionsTable* actions() const { return actions_; }
    // Retail never stores action 2 without the remap (+0x59 = 0x48A750(+0x58, 2), R3):
    // action Stand + the set's stand row; the weekly resets (0x460300, 0x5D1EC0,
    // 0x702E70) also zero the facing (+0x0E, and +0x10) and, 0x5D1EC0 / 0x702E70 only,
    // the frame (0x460300 stores no +0x0F).
    void stand_block(Entity& e, bool zero_facing, bool zero_frame) const;
    // The current anim row's frame count at the entity's facing (8 with no shapes loaded).
    int anim_frames(const Entity& e) const {
        const AnimFacingShape* sh = shape(e);
        return sh && sh->n_frames > 0 ? sh->n_frames : 8;
    }
    // Round 10 (goal 12): one update of the type-12 Stop past its count test,
    // 0x5D2740 case 0xC, shared by the order slots (OrderSystem::stop12_update)
    // and the civilians' joins (CivilianDirector): with frame +15 == 0, face the target (0x407356
    // on target +4; none for a null target, which retail never passes) and draw
    // 0x408D96(0x3E8) % 100 for the action (>= 10: 2; 1..9: 5; 0: 4 when id +0x40 & 3 == 0, else
    // 5; +89 := 0x4084C2(+88, action)); LABEL_656: frame += speed, wrapped by % the row's frame
    // count when >= it. Returns the new count (count - speed, no floor).
    int stop12_loop(Entity& e, int count, const Entity* target, IRng& rng, int speed) const;
    // The press walkers' own generator, so their rolls and their walk's jitter
    // leave the main stream alone. Saved in GOCS v59.
    IRng& press_rng() { return press_rng_; }
    const Msvc1998Rng& press_rng_state() const { return press_rng_; }
    void reset_press_rng() { press_rng_ = Msvc1998Rng{kPressSeed}; }
    void set_private_stream(std::size_t entity_index, bool on);
    void set_seed_store(const EntityStore* store) { seed_store_ = store; }
    const EntityStore* seed_store() const { return seed_store_; }   // test read
    void set_anim_shapes(AnimBankShape shapes) { shapes_ = std::move(shapes); }
    // The entity's current anim row at its facing (the PeopleSprites.dat bank's frame count and
    // per-frame stride bytes); null when no bank is loaded.
    const AnimFacingShape* anim_shape(const Entity& e) const { return shape(e); }
    // Road-crossing interaction: pedestrians hold at the kerb
    // while a vehicle occupies/approaches the lane cells they would cross —
    // the retail model (0x5D2740 goal-2 quadrant-boundary checks calling the
    // 0x5DC8C0 approach scan; cars never brake for big-family persons).
    // World wires the traffic system in; null = checks off (unit tests
    // without traffic keep their exact behaviour).
    void set_traffic(const TrafficSystem* t) { traffic_ = t; }
    // Test/diagnostic switch: disable the kerb-wait + footprint backstop
    // (the pre-fix behaviour, for before/after overlap counts).
    void set_crossing_checks(bool on) { crossing_checks_ = on; }
    const TrafficSystem* traffic_debug() const { return traffic_; }
    // Test seam (lane gaptraffic r11): the crossing scan 0x5DC8C0 from (col, row, sx, sy) along
    // (ddx, ddy) for an undirected walker.
    bool debug_crossing_scan(int col, int row, int sub_x, int sub_y, int ddx, int ddy) const;
    // The person's zone byte +0x6C at a cell (0x5D2740, 0x5D1E50): the cell's shape when it is a street
    // tile (GetType 0), else 41 (no cell, or a built cell).
    int zone_at(int col, int row) const;
    // Carry r16 (0x405083 = 0x5DC8C0 as the bout walk's kerb park calls it, 0x5D2740): the
    // approach scan from the walker's own Pos6 (col, row, sx, sy) along `dir` (0 north / 1 east / 2 south /
    // 3 west, the switch of 0x5DC8C0), ending at the goal's cell (dest_col, dest_row; `*a3 == v38`).
    bool kerb_scan_5dc8c0(int dir, int col, int row, int sub_x, int sub_y, int dest_col, int dest_row) const;
    bool goal_kerb_blocked(const Entity& e, int wx, int wy, int gx, int gy,
                           int dest_col, int dest_row) const;
    // Section-11 walk-quadrant plane (city+0x1220, u8[94][2][2] — 1 = walkable
    // pavement quadrant; walk_IsQuadrantWalkable
    // 0x606450). The table is byte-identical across every shipped scenario
    // (probe_quad_model.py: one sha1 over all 30 .dats), so the stock plane is
    // compiled in as the default; pass the scenario capture
    // (ScenarioExtras::quadrants) to honor custom maps. n must be 376.
    void set_walk_quadrants(const std::uint8_t* table, std::size_t n);
    // The reduced per-shape quadrant masks (bit 2*qx+qy, qx = subX>=48,
    // qy = subY>=48) — the render's kerb-drop test reads them (retail
    // 0x5C8F80 @0x5C9342 draws actor kinds 0x10..0x24 three px
    // lower unless walk_IsQuadrantWalkable 0x606450 passes).
    const std::array<std::uint8_t, 94>& walk_quad_rows() const {
        return quad_rows_;
    }
    // Regression/diagnostic switch: revert to the pre-v0.13.24 cell rule
    // (type==0 && shape<68, no fence edges) so tests can measure the
    // fence-violation counts the old model produced. Default off.
    void set_legacy_walkability(bool on) {
        if (legacy_walk_ != on) cache_valid_ = false;
        legacy_walk_ = on;
    }

    // Persons on walkable (type-0 land) cells are outdoors and may wander;
    // persons registered inside built cells stand until a controller (orders /
    // civilian director) walks them out. Rebuilds the per-entity ambient state.
    void bind(EntityStore& entities);
    // Create (or fetch) an agent for an entity that starts indoors — used by
    // the civilian director when a person steps out of a building.
    void ensure_agent(std::size_t entity_index);
    // A man set down somewhere else by a register (the AI hire's
    // 0x6D8D10 puts him at the HQ and deletes his order; the site supply moves a
    // reserve man onto its site) loses his walk: an agent he holds becomes the
    // fresh one ensure_agent makes (Stand, no walk, no hold), in the same slot.
    // Nobody else's state moves. No agent: nothing to do.
    void reset_agent(std::size_t entity_index);
    // The spot ring a squad's setPos 0x74A5B0 deals its
    // men from. 0x60BE90 seeds it at a position (col, row, sub bytes) with a
    // side length (rand & 1) + 2 * a3 and a random start on the square;
    // 0x60BAB0 steps it 16 sub units at a time, one axis then the other, and
    // returns the first spot whose cell is a street (GetType 0) with that
    // quadrant walkable (game+0x1220), shape <= 54 and attr bit 0, jittered
    // by -4..3 per axis when the jittered cell passes too. The ring keeps its
    // position between calls; the step counter is a local of 0x60BAB0 (ebp,
    // bumped twice a step), so every call starts its run along the axis anew.
    // The sub bytes are signed chars: the seed's `sub + 16 * k` wraps as one.
    struct SpotRing {
        int col = 0, row = 0;
        std::int8_t sx = 0, sy = 0;
        int count = 0;   // +8 (written by the seed, never read by the step)
        int side = 0;    // +0xC
        int axis = 0;    // +0x10: 1 steps sub x, 0 sub y
        int dir = 1;     // +0x14 (written by the seed, never read by the step)
    };
    static void spot_ring_seed(SpotRing& ring, int col, int row, int sub_x, int sub_y, int a3,
                               IRng& rng);
    // (lane police2, round 2): the Employ Police search's spiral (0x75E0E0
    // its local var_44). 0x60BE40 (T:0x404AAC) seeds it at a Pos with +8 / +0xC /
    // +0x10 := 0 and +0x14 := (rand(0x27C) & 1) == 0 ? 1 : -1, so spot_ring_next walks a square
    // spiral of growing legs round it. 0x608B00 (T:0x40681B) then moves the ring's Pos to the
    // first cell passing 0x609060 (type 0, attr bit 0, shape != 54, a walkable quadrant row) in
    // the ring order centre, 4 axis, side pairs, 4 corners of growing radius, with sub (48, 48)
    // (0x3030 @0x608B03) snapped by 0x607E80 (a quadrant that is not walkable re-picks the first
    // walkable one, `rand(0x15) % 12 + 18 + 48 q` per axis, x first; none: `% 12 + 42`); a ring
    // wholly off the 200 x 160 map leaves it as it was.
    static void spiral_seed(SpotRing& ring, int col, int row, int sub_x, int sub_y, IRng& rng);
    void spot_ring_snap(SpotRing& ring, IRng& rng) const;
    // 0x609060 then 0x607E80 on the centre. Unlike the ring search
    // a patrol retries a different random cell when this test fails.
    bool pavement_point(int col, int row, IRng& rng, SpotRing& result) const;
    // `ring_point`, when given, receives the un-jittered ring point the spot was
    // taken from (the cell and sub bytes 0x60BAB0's tail tests the quadrant at).
    struct RingPoint {
        int col = -1, row = -1, sub_x = 0, sub_y = 0;
    };
    void spot_ring_next(SpotRing& ring, IRng& rng, int& col, int& row, int& sub_x,
                        int& sub_y, RingPoint* ring_point = nullptr) const;
    // 0x6064C0: the cell at (col, row) is a building (GetType 1..11).
    bool building_cell(int col, int row) const;
    // 0x609AC0, the cell at (col, row) is a street (GetType 0) whose
    // quadrant under the sub bytes is walkable (game+0x1220[shape][sx/48][sy/48]).
    bool street_quadrant(int col, int row, int sub_x, int sub_y) const;
    // 0x606450's quadrant test under a Pos6 (the retail name of the line above) and
    // 0x606700(a6)'s cell test (type 0, shape <= 0x36, pavement bit 1, or the road-net bit 2
    // when a6 == 0).
    bool quad_walkable(int col, int row, int sub_x, int sub_y) const {
        return street_quadrant(col, row, sub_x, sub_y);
    }
    bool crossable(int col, int row, int a6) const;
    // Controlled agents skip the ambient wander; they move only when a
    // controller (orders / civilian director) issues gotos.
    // set_controlled(false) is what every release path calls. It
    // ends a hold() and gives the man back the state he had under it; with no
    // hold on record he goes uncontrolled, as before.
    void set_controlled(std::size_t entity_index, bool controlled);
    // A holder takes the man over (the arrest's cuffs, the
    // kidnap's grab, the intimidation hold): controlled, and the state he
    // had before the first hold is remembered for the release.
    void hold(std::size_t entity_index);
    // Goal 13 owns his position and animation. A pinned agent's walk,
    // if any, waits; not saved (the order system re-pins from its records).
    void set_pinned(std::size_t entity_index, bool pinned);
    bool pinned(std::size_t entity_index) const;
    // CIVACT (lane civilians): the walk-step gate var_58 of 0x5D2740 case 2 for this heavy tick,
    // and the act goal's hold over the walk under it (see State).
    bool act_gate(std::size_t entity_index) const;
    // Class 16 only, the case-2 legs over an errand (0x5DDDC0).
    bool civilian_detour_step(std::size_t index, Entity& e, int wx, int wy, int gx, int gy,
                              bool& act_gate, bool& run, IRng& rng,
                              int dest_col = -1, int dest_row = -1);
    void clear_act_gates() {   // after the tail pass: the gate lives one update (not saved)
        for (State& s : states_) s.act_gate = false;
    }
    void set_act_hold(std::size_t entity_index, bool hold);
    // CIVROW1: true (once) when a vt+0x80 the mover ran this update cleared +0x64 bit 7.
    bool take_vt80_clear(std::size_t entity_index);
    // 0x5DD9D0(pos, r)'s visit order over the (2r+1)^2 square around (col,
    // row): rand(0x2A9) & 1 (x runs -r..+r, else +r..-r), rand(0x2AA) & 1 (y the same),
    // rand(0x2AB) & 1 (x inner / y outer, else y inner / x outer). Three draws, always. The
    // search returns the head of the body list +0x24 (0x61F250) of the first visited cell that
    // exists and is a street tile (vt+0x20 == 0).
    static std::vector<std::pair<int, int>> body_scan_order_5DD9D0(int col, int row, int r,
                                                                   IRng& rng);
    // Stage 1 (lane fightgroup; was B's body marker): the 0x68
    // record, retail's 0x5212C0 objects (0x68 bytes, vtable 0x77F6B0) on the city list +0x2A8.
    // +0x04 the spot ring (0x60BE10 / 0x60BE90 / 0x60BAB0), +0x1C done, +0x20 serial (0x5214F0,
    // dword_79D000), +0x24 mode, +0x28 list A (the people, List_add_unique order), +0x48 list B
    // (the meeting's; vt+0x14 0x521F30 tests both). Slots (vtable 0x77F6B0, read from .rdata):
    // vt+4 0x5219D0 (remove), vt+8 0x521BE0 (add unique; a class 0x12 / 0x14 / 0x1C / 0x1F
    // joiner adds its group list +0x98 / +0x94 / +0x114 too: no recode joiner is one), vt+0xC
    // nullsub, vt+0x10 0x521E10 (the tick), vt+0x14 0x521F30 (contains). The makers: a 0x5D2740
    // death (mode 3, the body) and the class-16 target arms of Bribe 0x4D0060 /
    // Intimidate 0x4D1200 / Kidnap 0x4D45B0 (mode 0, the ctor's). The same base is the meeting
    // (0x521F90, vtable 0x77F6D0: vt+4 0x522570, vt+8 0x522510, vt+0xC 0x5226D0, vt+0x10
    // 0x522EA0; 0x94 bytes, mode 1) on the same list (0x6DA6D0 @0x6DB077) and the same person
    // slot +0x68, and the class 0x77F6F0 (0x5231B0, mode 2), made only by the loaders 0x450F80 /
    // 0x657D90. REDUCTION (named): the recode's MeetingSystem keeps its meetings on its own list
    // with its own id; the person slot is shared (a muster's men hold +0x68 = 0 here, and a
    // record's maker takes him off his meeting with 0x522570 first: MeetingSystem::leave_522570).
    // Deleted all at once by World_cleanup_week 0x663A00.
    enum : std::uint8_t {
        kRecordOrder = 0,     // the street-order record (Bribe / Intimidate / Kidnap)
        kRecordMeeting = 1,   // 0x521F90 (MeetingSystem's)
        kRecordLoaded = 2,    // 0x5231B0 (the loaders')
        kRecordBody = 3,      // the body marker (a 0x5D2740 death)
    };
    struct Record68 {
        SpotRing ring;
        bool done = false;
        std::uint32_t serial = 0;
        std::uint8_t mode = kRecordBody;
        std::vector<std::uint32_t> people;   // entity index + 1
    };
    // The join 0x5DD910's draws, made in the hook (cell entry); the director applies the rest
    // (goals cleared, code 0, the walk to the spot over the Stop) in its tail pass.
    struct BodyJoin {
        int col = 0, row = 0, sub_x = 0, sub_y = 0;   // 0x404656 -> 0x60BAB0 on marker +4
        int count = 0;                                 // Stop: 127 + rand(0x2A7) & 0x7F
        bool run = false;                              // rand(0x2A8) & 7 == 0
        // Round 10: the Stop's +12, the man he faces (entity index + 1): 0x5DD910's
        // a3 = the body (0x5D2740 L812 `sub_407FF4(v37, Block)`), 0x5DD870's a3 = the order's
        // man (0x4D0060 L204 / 0x4D1200 `sub_403823(v34, this)`).
        std::uint32_t target1 = 0;
    };
    void clear_bodies() {
        records_.clear();
        body_cells_.clear();
        body_seq_ = 0;
        marker_serial_ = 0;
        marker_frame_ = 0;
    }
    const std::vector<Record68>& records() const { return records_; }
    // 0x5212C0 (ctor: the ring 0x60BE10, mode 0) then 0x5214F0(pos) (thunk 0x4029CD): the ring's
    // Pos := pos (0x606360), 0x608B00 moves it to the nearest street cell (its draws), +0x20 :=
    // the serial; listed on city +0x2A8 (a new object is never listed yet). Returns index + 1.
    std::uint32_t record_new(std::uint8_t mode, int col, int row, int sub_x, int sub_y, IRng& rng);
    // (teamsched round 7): 0x5214F0's `+0x20 := dword_79D000++` for a meeting
    // (MeetingSystem::open), on the records' own counter.
    std::uint32_t take_marker_serial() { return marker_serial_++; }
    // vt+4 0x5219D0: the person off list A (a person not on it: nothing).
    void record_remove(std::uint32_t record1, std::uint32_t person1);
    // vt+8 0x521BE0 (List_add_unique; no recode joiner carries a group list).
    void record_add(std::uint32_t record1, std::uint32_t person1);
    // 0x404656 -> 0x60BAB0 on the record +4: the next spot off its ring (its jitter draws).
    void record_spot(std::uint32_t record1, IRng& rng, int& col, int& row, int& sub_x,
                     int& sub_y);
    // 0x521E00 (the thunk named ContinueRouting): +0x1C := 1.
    void record_set_done(std::uint32_t record1);
    // +0x1C (a record that is not there reads done).
    bool record_done(std::uint32_t record1) const;
    // 0x5DD870 (05D/005DD870.txt; thunk 0x403823), this = a class-16 person, the record, the
    // order's man: his old +0x68's vt+4 and 0x521E00 (done), +0x68 := the record, its vt+8 (add
    // him), a spot off its ring (0x404656 -> 0x60BAB0 on record +4), the goals cleared (0x407FD1),
    // order +0xC &= ~0x7C00 (code 0), Stop(0, 12000, the man) (0x402DB0 -> 0x565790), the route
    // to the spot over it at a run (0x407068(.., 1, 0)), vt+0x80 (0x5D7110: rand(0x296)). The
    // draws run here; the goals, the code and the walk are the director's (take_body_join), as
    // the body join's. Round 10: the Stop's +12 is `face1`, the man (a3).
    // `hold` = the 12000, a whole week, which a custom game may make longer.
    void record_join_5DD870(std::vector<Entity>& all, std::size_t index, std::uint32_t record1,
                            std::uint32_t face1, IRng& rng, int hold = 12000);
    // The fall end of a death (0x5D2740 / 0x6F22D0 / 0x516A70 / 0x425A90 case 4): the cell's
    // vt+0x38 puts the body at the head of its body list +0x24 (0x61F1B0); a 0x5D2740 death
    // (`make_marker`) then makes his body marker.
    void body_fall_end(std::vector<Entity>& all, std::size_t index, bool make_marker, IRng& rng);
    // Same city+0x504 byte at frame entry and at the later record pass.
    std::uint8_t city_frame() const { return marker_frame_; }
    // 0x663EF0 L322/535-550/826-839: sample the pre-increment frame
    // on heavy ticks only. The byte advances once even on light ticks.
    void tick_records(const std::vector<Entity>& all, IRng& rng, bool heavy);
    // World_cleanup_week 0x663A00: the dead list's ageing and the marker delete.
    //`held[i]` = entity i is a crime record's +0x44 (its +0x50 count is non-zero).
    // The walk is over the limbo bank `limbo` (entity index + 1, list order = 0x663A00's
    // list +0x24); the men it deletes are appended to `deleted` (the caller takes them off the bank).
    void week_cleanup_bodies(std::vector<Entity>& all, const std::vector<bool>& held,
                             const std::vector<std::uint32_t>& limbo,
                             std::vector<std::uint32_t>& deleted);
    // The same over every lying dead person in index order (a direct caller without the bank).
    void week_cleanup_bodies(std::vector<Entity>& all, const std::vector<bool>& held);
    // The cell body lists from the saved bodies (load): every listed, unswept body by its order.
    void rebuild_body_cells(const std::vector<Entity>& all);
    // 0x61F290 detaches the whole +0x24 chain, head first.
    std::vector<std::uint32_t> take_body_cell(int col, int row);
    // The head of the body list +0x24 of a cell (0x61F250), entity index + 1 (0 = empty).
    std::uint32_t body_head(int col, int row) const;
    // A join made this update (once), for the director.
    bool take_body_join(std::size_t entity_index, BodyJoin& out);
    bool act_hold(std::size_t entity_index) const;
    const AnimBankShape& anim_shapes() const { return shapes_; }
    // The current anim row's facing count (anim table +4), the test 0x5D7FA0 /
    // 0x5D7BE0 / 0x5D7E30 make at @0x5D7FE2 to pick the 8 or the 16 arm; 8 when the bank does
    // not hold the row (the shoot_row_shape fallback).
    int row_facings(const Entity& e) const {
        return (e.anim_id < shapes_.size() && !shapes_[e.anim_id].empty())
                   ? static_cast<int>(shapes_[e.anim_id].size())
                   : 8;
    }
    // (I7): the order's run bit (order+12 bit 4 → the Walk goals'
    // speed byte +0x10 = 1 Run, 0x568870) for the CURRENT directed
    // walk; order_goto clears it. The civilian errand roll sets it for the
    // 1-in-64 runners (0x5D25A0: rand(0x281) & 0x3F == 0).
    void set_run(std::size_t entity_index, bool run);
    bool running(std::size_t entity_index) const;
    // The agent's +0x6C zone byte (0xFF before its first cell
    // entry) and whether the zone forced its walk to a run.
    std::uint8_t zone_of_agent(std::size_t entity_index) const;
    bool zone_running(std::size_t entity_index) const;

    // One HEAVY sim step (tickScale = city+0x16D8; 1 at speed x1). Big-family
    // persons update on the master update's heavy phase only — every OTHER
    // 30 ms base tick via the city+0x86F8 alternator (sub_663EF0
    // §3.3/§5) — so World::advance calls this at ~16.7 Hz: a 2 px walk stride
    // covers one 96-px cell in ~96 base ticks = ~2.88 s at 1X. Frame advance
    // rides the same call (spec §5.3), keeping walk cycles distance-locked.
    // Fast-forward multiplies px per step (tick_scale), never the call rate.
    void tick(EntityStore& entities, IRng& rng, int tick_scale = 1);
    // S2: tick() as three calls (frame work / one man's step / end); the World's heavy
    // tick runs each man's step inside his own update. step_person returns false for a man with no walker.
    bool walk_pass_begin(EntityStore& entities, bool same_layout = false);
    void walk_pass_end();
    bool step_person(std::size_t entity_index, EntityStore& entities, IRng& rng, int tick_scale = 1);

    // Pedestrian walkability ("Pedestrian walkability"):
    // type-0 land cells whose body says a pedestrian may stand there — attr
    // bit0 (pavement) / bit1 (road net, crossable) or a nonzero section-11
    // walk-quadrant row. Built cells (types 1..13), park/yard greens
    // (shapes 56..63, attr 0, quadrant row zero) and river water block.
    // See cell_walkable() in movement.cpp for the model + spec cites.
    bool walkable(int fine_col, int fine_row) const;
    // ((a)): the river course and band bytes (derived
    // with the walk cache), shared with the car planners' dispatch.
    const RiverCourse& river_course() const {
        if (!cache_valid_) rebuild_walk_cache();
        return river_;
    }
    // Walkable AND clear of the vehicle roadway (not a drivable lane/
    // corner/boulevard cell) — a spot where a person can STAND for a long
    // stretch without meeting traffic. Crew musters anchor here.
    // Retail crews cluster "on a sidewalk spot" (0x60BAB0
    // re-rolls the rendezvous perturbation until walkable), and retail
    // could not deadlock either way because its cars never brake for
    // big-family persons; with the recode's car-side hold, an 80-man
    // muster standing ON the carriageway walls off the lane instead of
    // being driven through, so the recode must place the crowd where
    // retail's LOOKED like it stood: off the asphalt.
    bool stand_clear_of_traffic(int fine_col, int fine_row) const;
    // A pedestrian-safe position: any cell vehicles cannot drive, or a
    // walk-quadrant of a road cell the section-11 plane marks pavement
    // (lane kerb halves, the corner pavement quadrant, bulbs, alleys).
    // Public the go-idle re-berth places idle
    // gang standers on pavement-quadrant corners (street cells have no
    // stand-clear CELL to step to — pavement is a quadrant).
    bool ped_safe_at(int col, int row, int sub_x, int sub_y) const;

    // Exact pedestrian reachability via the connected-component map (same
    // adjacency rule as find_path: 4-connected, fully-fenced edges pruned),
    // O(1) after the per-tick cache rebuild. The driving system's
    // fetch pre-check — a walk leg toward a car in another component can
    // only ping-pong give-up/re-issue until the journey watchdog, so the
    // journey must not start.
    bool reachable(int from_col, int from_row, int to_col, int to_row) const;

    // Fence-edge blocking (street-furniture walls/railings/fences — bank
    // types 5/28/37, hug cell edges; the
    // authored yard/park/compound fence lines). Returns the blocked-half
    // bits for stepping from (col,row) one cell along (dx,dy):
    // bit0 = cross-axis sub < 48 half fenced, bit1 = sub >= 48 half fenced.
    // 3 = edge fully fenced (BFS prunes it); a single open half is the GATE
    // the per-tick mover funnels through. 0 when unenforced (legacy mode).
    std::uint8_t edge_blocked_bits(int col, int row, int dx, int dy) const;

    // --- directed movement (order executors) ---
    // Walk the agent bound to entity `entity_index` toward the destination
    // cell, greedy step-by-step (the recovered route planners replace the
    // greedy picker with the traffic port). Returns false when the entity has
    // no agent (indoors). The ambient wander pauses while directed.
    bool order_goto(std::size_t entity_index, int dest_col, int dest_row);
    // The sub bytes of the destination Pos6 (a door point), for the
    // walk just issued (order_goto clears them). Without them the router's
    // goal ends on a roll onto the destination cell's walkable half.
    void set_dest_sub(std::size_t entity_index, int sub_x, int sub_y);
    // d.4: the walk to a person's POINT (retail's pursuit re-walks 0x407068 to the
    // target's Pos6, cell and sub bytes, until 0x5DF4C0 pops in range). With the walk's
    // dest sub bytes set, a non-police walker too ends on them (the in-cell goals of
    // lane_route_cell) instead of on the cell. Cleared by order_goto; not saved (a load
    // mid-leg ends the leg on the cell and the chase orders it again).
    void set_point_walk(std::size_t entity_index, bool on);
    // One Walk goal inside a cell, its end sub bytes
    // (+14 / +15) and its sign bytes (+8 / +9: -1, 0, +1 each; both set = a diagonal goal).
    struct LaneGoal {
        std::int8_t sx = 48, sy = 48;
        std::int8_t gx = 0, gy = 0;
        bool cut = false;   // +4 bit 1 (0x563670's goals; the merge and the cut skip them)
        // (GOCS v87): a goal of a walk across cells (lane_far) ends in the cell
        // (dc, dr) from the one the goal before it ended in (-1..1 each), and a pass goal only
        // crosses that cell (its centre band ends it; no stop byte).
        std::int8_t dc = 0, dr = 0;
        bool pass = false;
        bool flag = false;  // +4 bit 0. Kept across a cut to cells so a door walk can be copied.
    };
    // A Walk goal in one frame of int coordinates (world px = cell * 96 + sub, or a cell's
    // sub bytes): its end and its sign bytes.
    struct WorldGoal {
        int x = 0, y = 0;
        int gx = 0, gy = 0;
        bool cut = false;
        // M4: +4 bit 0, 0x565120's a5. 0x564060's connector legs and 0x5642C0's
        // same-cell leg carry 1; 0x562990 does not roll such a goal and 0x565F00 re-makes it.
        bool flag = false;
    };
    // 0x565120 inside one cell (start and end on the same cell, not in a building): the
    // goals in run order. |dy| <= |dx| walks y then x, else x then y; an axis with no
    // distance gets no goal.
    // The DEFAULT axis rule only (0x565120, a plain street cell); the production
    // callers use lane_route_cell, which adds the building / quadrant / block-kind arms.
    static std::vector<LaneGoal> lane_route(int ax, int ay, int bx, int by);
    // 0x565120 inside the cell (col, row) with its full axis rule (@0x565182-@0x52523C:
    // `to` in a building -> |dy| > |dx|; one end off its walkable quadrant -> the start block's
    // kind '"' ')' / '#' '%'), via PedRouter::leg (PedPos in one cell, flag 0). Without a grid
    // it is the default rule.
    std::vector<LaneGoal> lane_route_cell(int col, int row, int ax, int ay, int bx, int by) const;
    // A post man's copy of the squad's goals, re-rooted at his sub position (mx, my): the
    // 0x565E40 prefix (0x564060 = 0x565120 to the first goal's end), then per goal 0x562990
    // (the end byte along its axis rolled +/- 8 * (rand % 4), sign draw first, until
    // quad(sx, sy) holds, at most 25 in-range rolls; the cross byte from the point before),
    // then 0x563670: 0x563B40 drops the goals with no sign, 0x5633F0 merges, the corner cut.
    template <class Quad>
    static std::vector<LaneGoal> lane_copy(int mx, int my, const std::vector<LaneGoal>& squad,
                                           IRng& rng, Quad&& quad);
    // The same with the prefix route supplied (route(ax, ay, bx, by) in walk order,
    // e.g. lane_route_cell on the post cell).
    template <class Quad, class Route>
    static std::vector<LaneGoal> lane_copy(int mx, int my, const std::vector<LaneGoal>& squad,
                                           IRng& rng, Quad&& quad, Route&& route);
    // 0x565F00's 0x562990 loop and 0x563670 over the goals `l` copied for a man at (mx, my), in
    // one frame; quad(x, y) is 0x609AC0 at that point of the frame. M4: leg(px, py, x, y) is
    // 0x565120(that point, that end, flag 1) in the frame, its goals in walk order (flagged),
    // which 0x565F00 splices in for a flagged goal that is first or follows an unflagged one.
    template <class Quad, class Leg>
    static std::vector<WorldGoal> lane_chain(int mx, int my, std::vector<WorldGoal> l, IRng& rng,
                                             Quad&& quad, Leg&& leg);
    template <class Quad>
    static std::vector<WorldGoal> lane_chain(int mx, int my, std::vector<WorldGoal> l, IRng& rng,
                                             Quad&& quad) {
        return lane_chain(mx, my, std::move(l), rng, quad,
                          [](int, int, int, int) { return std::vector<WorldGoal>{}; });
    }
    // 0x563670 alone (the head after the copies, or a civilian errand). No member rolls.
    static std::vector<WorldGoal> cut_corners(int mx, int my, const std::vector<WorldGoal>& goals);
    // A complete pushed list, in walk order. 'cut' is for 0x402BB2's direct callers only.
    void set_goals(std::size_t i, const Entity& e, const std::vector<WorldGoal>& goals, bool cut);
    bool has_router() const;
    // A post man's copy when he is not on the squad's first goal's cell. The
    // 0x565E40 prefix is 0x564060 from his Pos6 to that goal's (PedRouter: 0x5642C0's same-bank
    // arm 0x563DB0 -> 0x564850, the bridge arm 0x5643A0), the squad's goals follow (world px),
    // and lane_chain rolls and cuts them all; the result is cut into the mover's per-cell lane
    // goals. False when the router finds no route (the caller keeps its old walk).
    struct RouteArms;
    // Read the active walk at its push, before a group's 0x565F00 copies.
    bool pushed_goals(std::size_t i, const Entity& e, IRng& rng, const RouteArms* arms,
                      std::vector<WorldGoal>& out) const;
    bool copy_goals(std::size_t i, const Entity& e, IRng& rng, const RouteArms* arms,
                    const std::vector<WorldGoal>& goals, bool run);
    bool lane_far(std::size_t entity_index, int col, int row, int sx, int sy,
                  const std::vector<WorldGoal>& squad, IRng& rng,
                  std::vector<LaneGoal>& out, const RouteArms* arms = nullptr,
                  bool push = false) const;
    // The walk-order goals of 0x564060 between two Pos6 on street cells (PedRouter, a6 1)
    // in world px, with the path roll's salt of `entity_index` at re-plan count `repath`.
    // 0x564060's building arms (an end inside a GetType 1..11 cell, 0x4080C6 = 0x6064C0) need the
    // door scan 0x4065F0 = 0x6071E0 (+ the 0x408AEE = 0x5C4610 master retry), which lives in the civilian
    // director above this layer: the order layer passes it in. Null `arms` (or `rng`): street ends only.
    struct RouteArms {
        virtual ~RouteArms() = default;
        // The door scan on the cell with the master retry (CivilianDirector::door_exit_5c4610): true and the
        // point just outside the door in (oc, orow, osx, osy); draws on `rng` as the scan does.
        virtual bool door_exit(int col, int row, IRng& rng, int& oc, int& orow, int& osx,
                               int& osy) const = 0;
        // 0x408AEE = 0x5C4610 on the cell (a part to its master, a compound cell to its anchor).
        virtual void resolve_master(int& col, int& row) const = 0;
    };
    bool route_goals(std::size_t entity_index, int fc, int fr, int fsx, int fsy, int tc, int tr,
                     int tsx, int tsy, std::uint8_t repath,
                     std::vector<WorldGoal>& out, const RouteArms* arms = nullptr,
                     IRng* rng = nullptr, bool push = false) const;
    // 0x608140 (T:0x4083F0): a Pos6 snapped towards another one (PedRouter::snap, the salt of
    // `entity_index` as route_goals'). False with no grid.
    bool snap_toward(std::size_t entity_index, int& col, int& row, int& sx, int& sy, int ocol,
                     int orow, int osx, int osy) const;
    // The goals the walk just issued runs inside its destination cell (order_goto clears
    // them); the walk ends on the last goal's bytes.
    void set_lane(std::size_t entity_index, const std::vector<LaneGoal>& goals);
    // CIVACT: 0x565120 (a4 0, a5 0) from one Pos6 to another (PedRouter::leg, flag 0): the walk
    // goals in run order, in world px (cell * 96 + sub). Without a grid, the default axis rule.
    std::vector<WorldGoal> leg_goals(int fc, int fr, int fsx, int fsy, int tc, int tr, int tsx,
                                     int tsy) const;
    // 0x4C5940. The journey owns goal 10, the mover owns its walk prefix.
    bool order_board_walk(std::size_t index, const Entity& p, int col, int row,
                          int sx, int sy, bool mark);
    // 0x568CF0 copies only goals still held, not completed legs or pass cells.
    std::vector<WorldGoal> board_walk_goals(std::size_t index) const;
    // Test read: the agent's lane goals (empty when none / no agent).
    std::vector<LaneGoal> lane_of(std::size_t entity_index) const;
    // diagnostic: false = router chains without the lane
    // subs, the earlier walker.
    void set_ped_lanes(bool on) { ped_lanes_ = on; }
    // (lane gaps1to1 r4): 0x565120 (thunk 0x4041E7) from where he stands
    // onto the Pos6 (col, row, sx, sy), which may be a building cell: the walk an executor pushes
    // onto its dest (Audit 0x4C0780 ph1). The goals step across the building edge (the indoor
    // walk); goto_done holds once the last one ends. False when he has no agent.
    bool walk_onto(std::size_t entity_index, int col, int row, int sx, int sy);
    // Stage 2 (lane gaps1to1 r5): 0x564060's start arm with the door point
    // its caller's scan already chose (L74: 0x4041E7 = 0x565120(his Pos6 -> door, 1), the first
    // goal): call after order_goto. He walks out to the door point across the building edge and
    // the route to the walk's destination is planned from there (State::exiting). False (and no
    // leg) when he has no agent, stands on the door point already, or the leg is empty.
    bool walk_out_to(Entity& e, std::size_t entity_index, int col, int row, int sx, int sy);
    // True when the agent finished (arrived OR gave up); cleared by order_goto.
    bool goto_done(std::size_t entity_index) const;
    bool goto_arrived(std::size_t entity_index) const;
    // State::plan_src of the agent (0 when none).
    std::uint8_t plan_source(std::size_t entity_index) const;
    // A walker's indoor-leg fields (the v269 save section) as one line, for the restore check.
    std::string debug_indoor_leg(std::size_t entity_index) const;
    // The agent's walk state for the police-standing probe.
    struct WalkProbe {
        bool has_agent = false, walking = false, directed = false, done = false;
        bool arrived = false, controlled = false, held = false;
        std::uint8_t zone = 0xFF, plan_src = 0;
        std::uint16_t dest_col = 0, dest_row = 0;
        std::uint32_t path_len = 0;
        int idle_ticks = 0;
        // On a 0x565120 door-point leg (State::lane_indoor), the one walk
        // whose strides cross a building's edge (0x564060 L72 / L74, the Walk goal 0x5D2740
        // case 2 has no cell test).
        bool indoor = false;
        // Heavy ticks the agent has waited on the plan
        // budget in a row (0 = planned, or needed none). Derived, not saved.
        std::uint32_t plan_wait = 0;
        // Paths this agent has dropped at the walk step's off-plan drift
        // rule.
        // Derived, not saved.
        std::uint32_t drift_replans = 0;
    };
    WalkProbe walk_probe(std::size_t entity_index) const;
    // True while a directed walk is actually LIVE (issued, not yet done).
    // An interloper (reactive combat's chase legs, escort holds)
    // can cancel_goto() the agent mid-walk — the walk is then neither
    // done nor active, and a waiter polling goto_done alone deadlocks
    // until its watchdog. Waiters poll BOTH and re-issue when idle.
    bool goto_active(std::size_t entity_index) const;
    void cancel_goto(std::size_t entity_index);
    // The walk goals go and he stands where he is. Retail's order
    // install empties the goal stack (0x407FD1 = 0x5631B0) and the person's step is the
    // walk goal's own (0x5D2740), so nothing finishes the step he was on.
    // cancel_goto alone leaves an undirected walker finishing his leg to the next cell's
    // centre (the wander arm of tick). No-op unless he is walking with no directed walk.
    void halt_walk(Entity& e, std::size_t entity_index, IRng& rng);
    // Carry r12: goal 5's straight run ended (0x5D2740 L2339 / L2345: the
    // goal pops, vt+0x80 re-picks his row): he stands where it ended. No-op for a directed walker.
    void flee_ended(Entity& e, std::size_t entity_index, IRng& rng);
    // True while the agent's LAST heavy tick ended in a crossing hold
    // (kerb wait / footprint hold). The journey walk watchdog treats a
    // held walker as waiting, not stalled — a busy-junction kerb wait
    // otherwise ate the whole motion-stall budget and aborted the fetch
    // (the abort-rate regression the soak caught).
    bool crossing_held(std::size_t entity_index) const;
    // The agent is in its Walk mode (retail goal 2 — the street
    // look's look-ahead reads the walk direction goal+8/+9); dx/dy = the
    // unit step. False for Stand, or no agent.
    bool walk_dir(std::size_t entity_index, int& dx, int& dy) const;

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): the
    // per-agent ambient/directed state (modes, counters, paths) round-trips
    // in live vector ORDER — the per-tick RNG draw sequence follows states_
    // iteration, so a loaded game only replays the continuous timeline when
    // both the records and their order are exact.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    friend struct InterruptedWalk;
    friend class OrderSystem;
    enum class Mode : std::uint8_t { Stand, Walk };
    struct State {
        std::uint32_t entity_index = 0;
        Mode mode = Mode::Stand;
        int idle_ticks = 0;          // Stand: countdown to the next wander
        int dx = 0, dy = 0;          // unit step direction (goal.dx/dy)
        std::uint16_t target_col = 0, target_row = 0;
        int frame_accum = 0;         // fractional frame progress (tickScale sums)
        // Directed destination (order executors). done => arrived/gave-up.
        bool directed = false;
        bool done = false;
        bool arrived = false;
        bool controlled = false;   // no ambient wander (controller-driven)
        // A hold on record and what `controlled` was before it:
        // 0 none, 1 he was uncontrolled, 2 he was controlled. Saved in bits
        // 4-5 of the v13 state flags byte (GOCS v62; earlier files have 0).
        std::uint8_t hold_restore = 0;
        bool pinned = false;       // In close combat, the mover keeps off
        bool private_stream = false;   // Rolls on press_rng_
        // Crossing-held THIS tick (kerb wait / footprint hold). Derived
        // every heavy tick — and serialized in the GOCS v17 tail:
        // the driving watchdog's pin re-stamp reads it on the LIGHT ticks
        // between heavy movement passes, so the "consumers tolerate one
        // frame of staleness" contract was sim-visible across a load (a
        // held walker read false right after loading where the continuous
        // twin read true, and the stall pin aged differently).
        bool held_now = false;
        std::uint16_t dest_col = 0, dest_row = 0;
        std::vector<std::uint32_t> path;   // BFS cell chain (packed row<<16|col), reversed
        std::uint8_t repath = 0;
        std::uint16_t plan_wait = 0;   // WalkProbe::plan_wait (derived, not saved)
        std::uint32_t drift_replans = 0;   // WalkProbe::drift_replans (derived, not saved)
        bool run = false;   // Directed walk at Run (GOCS v46 tail)
        // The person zone byte +0x6C (0x5D1E50: 54 off the map,
        // 41 on a built cell, else the cell's +0x29 shape), re-derived on
        // every cell entry (0xFF = not yet), and +0x64 bit 1 — the walk
        // goal's speed byte forced to Run across a boulevard (54) or a
        // median (37/38), 0x5D2740 (GOCS v46 tail).
        std::uint8_t zone = 0xFF;
        bool zone_run = false;
        // Who planned the walk in hand: 0 none / unknown
        // (a wander leg, or a loaded game), 1 the System A router, 2 the BFS
        // fallback, 3 the ring hop + BFS. Diagnostic; not serialized.
        std::uint8_t plan_src = 0;
        // (GOCS v57 tail): the stop byte of the leg in hand + 1
        // (ped_node_sub; 0 = the cell centre 48), and the destination's sub
        // bytes (-1 = none, set_dest_sub).
        std::uint8_t leg_stop = 0;
        std::int8_t dest_sx = -1, dest_sy = -1;
        bool point_walk = false;   // d.4 (set_point_walk); not serialized
        // The last goal bytes on each axis (-1 = none yet): the lane the leg
        // in hand keeps on its cross axis, after a sidestep too (the Walk
        // goal holds the walker on its byte, 0x5D2740).
        std::int8_t lane_x = -1, lane_y = -1;
        // (GOCS v82 tail): the in-cell goals (set_lane), the next one to run, and
        // the one in hand's end bytes (-1 = no axis / no lane goal in hand).
        std::vector<LaneGoal> lane;
        std::uint32_t lane_at = 0;
        std::int8_t lane_stop_x = -1, lane_stop_y = -1;
        // GOCS v269 lane_indoor: process a signed list from the present
        // position, including a 0x565120 door connector. In v296 this
        // also covers a street route. `exiting` marks
        // 0x564060's start arm (inside to the door), after which the route is planned; in_*: the
        // building Pos6 of 0x564060's destination arm, walked from the door point once the route
        // reaches it (in_col 0xFFFF = none).
        bool lane_indoor = false;
        bool exiting = false;
        std::uint16_t in_col = 0xFFFF, in_row = 0xFFFF;
        std::int8_t in_sx = 48, in_sy = 48;
        // CIVACT (0x5D2740 case 2): var_58 of this heavy tick, a class-16 walker's step
        // that stayed inside its cell and both quadrant halves on a walkable quadrant of a zone
        // <= 0x14 or 41. Read by CivilianDirector::tail_acts the same tick (0x5DDDC0); not saved.
        bool act_gate = false;
        // CIVACT: the act goal (kind 14) sits over his walk: the mover keeps off (the director
        // runs the act and its detour). Re-derived from the director's saved act at load.
        bool act_hold = false;
        // CIVROW1 (lane civilians r2): a vt+0x80 (0x5D7110) the mover ran on this class-16 walker
        // this update drew rand(0x296) & 7 == 0, which clears his +0x64 bit 7 (L87). The director
        // applies it before the tail pass (take_vt80_clear); per update, not saved.
        bool vt80_clear = false;
        // B: a join 0x5DD910 made in this update's hook (per update, not saved).
        bool join_pending = false;
        BodyJoin join;
    };
    // S1: one walker's step, the body of tick()'s pass over states_ (the pass
    // is `for state: step_agent`, order unchanged; retail runs it inside the man's own vt+0x4C).
    void step_agent(State& s, std::vector<Entity>& all, IRng& rng, int tick_scale);
    // CIVROW1: vt+0x80 = 0x5D7110 run from the mover on a class-16 walker (a Walk goal's end,
    // 0x5D2740 LABEL_646 @0x5D6A1C, or the zone-run toggle L790 / L800): its head's rand(0x296),
    // & 7 == 0 clears +0x64 bit 7. Any other person's vt+0x80 (0x6F65C0 /
    // 0x519470 -> 0x5D7110) draws the same rand(0x296) when his goal list is not empty
    // (`goals_left`: another goal under the one that ended), and (part 2) a man of a 0x5D7110 /
    // 0x519470 class who holds an order (vt80_order_gate_) whatever his goals.
    void civ_vt80(const Entity& e, State& s, IRng& rng, bool goals_left = true) const;
    // (stage A): 0x5D2740 on a class-16 walker's entry into a street
    // tile (not a boulevard / median): the +0x64 bits 8-10 count down per entry, or with them
    // clear, 0x408143(pos, 1) = 0x5DD9D0 searches the radius-1 square.
    void street_entry_hook(Entity& e, State& s, IRng& rng);
    // 0x5DD910 (this = the walker): marker, body.
    void body_join_5DD910(Entity& e, State& s, std::uint32_t marker1, std::uint32_t body1,
                          IRng& rng);
    void marker_add(Record68& m, std::uint32_t index1) {   // vt+8 0x521BE0 (List_add_unique)
        for (const std::uint32_t p : m.people)
            if (p == index1) return;
        m.people.push_back(index1);
    }
    std::vector<Record68> records_;   // city +0x2A8, list order (+1 = Entity::marker1)
    // Cell key (row << 16 | col) -> its body list +0x24, head first.
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> body_cells_;
    std::uint32_t body_seq_ = 0;        // the order of the adds (Entity::body_seq)
    std::uint32_t marker_serial_ = 0;   // 0x5214F0's dword_79D000 (REDUCTION: its own count)
    std::uint8_t marker_frame_ = 0;   // city+0x504, constructor 0x650EE0 L874
    std::vector<Entity>* hook_all_ = nullptr;   // the store, during tick() (the hook reads it)

    void start_stand(Entity& e, State& s, IRng& rng) const;
    // The walk row a directed leg plays. The flee goal 5 (0x5DBF30, the
    // recode's auto GoTo while Entity::flee_from1 is set) plays action 3 (Flee: 0x5D7110
    // case 5, +17 = 3); otherwise the Walk goal's speed byte, Run or Walk.
    static std::uint8_t walk_action(const Entity& e, const State& s);
    static bool fleeing(const Entity& e, const State& s) {
        return s.directed && e.flee_from1 != 0;
    }
    // 0x5D2740 case 5: the flee steps 4 px a person update on its heading
    // (0x60AC10 / 0x60AC50 with a2 = 4), the speed class, not the anim's stride bytes.
    static constexpr int kFleeStepPx = 4;
    void start_walk(Entity& e, State& s, int dx, int dy) const;
    // The retail crossing scan (0x5DC8C0 port): from the position being
    // entered, walk up to 7 more cells along the crossing axis; blocked
    // when any scanned cell's approach mask covers the pedestrian's
    // row/column half; the scan ends early at the destination cell, off
    // the road grid, or at a cell whose quadrant row marks that half
    // walkable (the far kerb).
    bool crossing_blocked(int col, int row, int sub_x, int sub_y, int ddx,
                          int ddy, const State& s) const;
    // Substep gate: the kerb-wait scan on pavement->roadway transitions.
    // Returns Clear or Hold (kerb wait: stand). Round 19: the footprint
    // backstop and its sidestep went with the journey cars' boxes (every car
    // is on the mover; retail's walk goal never steps aside for a car).
    enum class StepGate : std::uint8_t { Clear, Hold };
    StepGate substep_gate(int from_col, int from_row, int from_sx,
                          int from_sy, int to_col, int to_row, int to_sx,
                          int to_sy, int ddx, int ddy, const State& s) const;
    const AnimFacingShape* shape(const Entity& e) const;
    State* state_for(std::size_t entity_index);
    const State* state_for(std::size_t entity_index) const;
    // Start a directed route or take the next signed goal. The
    // earlier diagnostic still consumes its cell path here.
    void pick_directed_step(Entity& e, State& s, IRng& rng) const;
    // Start the next lane goal, or end the walk after the last.
    void run_lane_goal(Entity& e, State& s) const;
    // 0x565120 from his Pos6 to (tc, tr, tsx, tsy) as the lane in hand,
    // its goals free to cross a building edge (State::lane_indoor); the first goal starts.
    // False when there is no goal (he stands on the point).
    bool indoor_leg(Entity& e, State& s, int tc, int tr, int tsx, int tsy, bool flag) const;
    // 0x564060's destination arm at the door (@0x564159): the walk reached the door point of a
    // building destination (State::in_col set) and the door-to-destination leg starts.
    bool enter_after_door(Entity& e, State& s) const;
    // Goals in world px (from (col, row)) cut into the mover's per-cell lane goals.
    static std::vector<LaneGoal> cut_world_goals(int col, int row, const std::vector<WorldGoal>& k);
    // Uniform-FIFO BFS over walkable cells (planner-class match: System B).
    std::vector<std::uint32_t> find_path(int src_col, int src_row,
                                         int dest_col, int dest_row) const;
    // corrected: find_path's way as walk goals, for the ends 0x564850 gives up on.
    bool way_round(int fc, int fr, int fsx, int fsy, int tc, int tr, int tsx, int tsy,
                   std::vector<WorldGoal>& out) const;
    // The System A route (core/move/ped_router.h: 0x564060 →
    // 0x5642C0 → 0x563DB0 / 0x564850) as a cell chain in find_path's
    // format; empty when the router fails or the chain leaves the recode's
    // walk model. Used only in legacy/diagnostic modes.
    std::vector<std::uint32_t> ped_path(const Entity& e, const State& s,
                                        std::uint32_t salt, IRng* rng = nullptr) const;

    const CityGrid* grid_ = nullptr;
    const data::ActionsTable* actions_ = nullptr;
    AnimBankShape shapes_;
    static constexpr std::uint32_t kPressSeed = 0x2E3u;
    Msvc1998Rng press_rng_{kPressSeed};
    const EntityStore* seed_store_ = nullptr;   // the path roll's index
    const CivilianDirector* door_finder_ = nullptr;   // S39: 0x564060's 0x6071E0
    std::function<bool(std::size_t)> vt80_order_gate_;   // Part 2
    std::vector<State> states_;
    std::vector<std::int32_t> agent_of_;   // entity index -> states_ index (-1)
    // Per-tick path-plan budget: at fast-forward, agents cross cells
    // tick_scale x faster, so replans (full-map BFS floods) would fire
    // tick_scale x more often per tick and the sim tick cost would scale
    // with the speed level (QA: 10X went 36-75 ms/tick). Deferred agents
    // simply retry next tick (the original's planner was an incremental
    // waypoint stepper, i.e. plans also took multiple ticks under load).
    // 24 is ~3x the steady-state demand at 10X (~17 plans/tick), so the
    // backlog cannot grow unboundedly, while worst-case planning stays
    // ~7 ms/tick.
    static constexpr int kPlanBudgetPerTick = 24;
    mutable int plan_budget_ = kPlanBudgetPerTick;
    // Flat BFS workspace (epoch-stamped; avoids per-search allocation).
    bool ped_lanes_ = true;   // Diagnostic switch
    mutable std::vector<std::uint32_t> bfs_seen_;
    mutable std::vector<std::uint32_t> bfs_parent_;
    mutable std::vector<std::uint32_t> bfs_queue_;
    mutable std::uint32_t bfs_epoch_ = 0;
    // Walkability + connectivity cache, rebuilt once per tick (perf: BFS
    // floods through CityGrid::at() pointer-chasing dominated the tick at
    // ~15 ms; worse, UNREACHABLE destinations flooded the whole walkable map
    // per replan. comp_[] gives O(1) reachability so those fail instantly,
    // and walk_[] makes real searches ~5x cheaper. Rebuilt per tick so lot
    // churn / demolition stay reflected.)
    void rebuild_walk_cache() const;
    bool walk_fast(int c, int r) const {
        return c >= 0 && r >= 0 && c < walk_w_ && r < walk_h_ &&
               walk_[static_cast<std::size_t>(r) * walk_w_ + c] != 0;
    }
    // Cell-level reduction of the pedestrian model (movement.cpp for cites).
    bool cell_walkable(const Cell& c) const;
    // edge_blocked_bits without the cache-validity dance (rebuild internals).
    std::uint8_t edge_bits_raw(int col, int row, int dx, int dy) const;
    // Uncombined per-cell fence bits (2 half bits per edge, W/N/E/S nibbles);
    // combined per-crossing view is edge_blocked_bits().
    std::uint8_t fence_at(int c, int r) const {
        return c >= 0 && r >= 0 && c < walk_w_ && r < walk_h_
                   ? fence_[static_cast<std::size_t>(r) * walk_w_ + c]
                   : 0;
    }
    mutable std::vector<std::uint8_t> walk_;
    // The river-course table the router's side test reads, derived
    // with the walk cache (river_course.h).
    mutable RiverCourse river_;
    // Per-cell fence-edge half bits, from the cell's wall/fence props:
    // bits0-1 W edge (y<48 / y>=48), bits2-3 N edge (x<48 / x>=48),
    // bits4-5 E edge, bits6-7 S edge. Built with walk_ each rebuild.
    mutable std::vector<std::uint8_t> fence_;
    mutable std::vector<std::uint16_t> comp_;   // 0 = unwalkable
    mutable int walk_w_ = 0, walk_h_ = 0;
    mutable bool cache_valid_ = false;
    // Section-11 walk-quadrant rows as 4-bit masks (bit 2*qx+qy, qx = subX>=48,
    // qy = subY>=48); seeded with the stock plane (identical in all shipped
    // scenes), replaced by set_walk_quadrants().
    std::array<std::uint8_t, 94> quad_rows_;
    bool legacy_walk_ = false;
    // Crossing interaction (transient wiring; the hold PREDICATE re-derives
    // from vehicle positions every heavy tick — only the resulting
    // held_now flag is serialized, v17, because the driving watchdog reads
    // it between heavy passes).
    const TrafficSystem* traffic_ = nullptr;
    bool crossing_checks_ = true;
};

// MovementSystem::lane_copy, 0x565F00 for a man in the squad's cell.
template <class Quad>
std::vector<MovementSystem::LaneGoal> MovementSystem::lane_copy(
    int mx, int my, const std::vector<LaneGoal>& squad, IRng& rng, Quad&& quad) {
    return lane_copy(mx, my, squad, rng, quad, &MovementSystem::lane_route);
}

template <class Quad, class Route>
std::vector<MovementSystem::LaneGoal> MovementSystem::lane_copy(
    int mx, int my, const std::vector<LaneGoal>& squad, IRng& rng, Quad&& quad, Route&& route) {
    std::vector<LaneGoal> out;
    if (squad.empty()) return out;
    // 0x565E40: the route from the man to the first Walk goal's Pos, pushed at the head.
    std::vector<WorldGoal> l;
    for (const LaneGoal& g : route(mx, my, squad.front().sx, squad.front().sy))
        l.push_back({g.sx, g.sy, g.gx, g.gy, g.cut});
    for (const LaneGoal& g : squad) l.push_back({g.sx, g.sy, g.gx, g.gy, g.cut, g.flag});
    for (const WorldGoal& g : lane_chain(mx, my, std::move(l), rng, quad)) {
        LaneGoal k;
        k.sx = static_cast<std::int8_t>(g.x);
        k.sy = static_cast<std::int8_t>(g.y);
        k.gx = static_cast<std::int8_t>(g.gx);
        k.gy = static_cast<std::int8_t>(g.gy);
        k.cut = g.cut;
        k.flag = g.flag;
        out.push_back(k);
    }
    return out;
}

// 0x565F00's passes over a copied goal list in one coordinate frame (world
// px for a man off the post cell, the post cell's sub bytes for one on it): 0x562990 on every
// goal, then 0x563670.
template <class Quad, class Leg>
std::vector<MovementSystem::WorldGoal> MovementSystem::lane_chain(int mx, int my,
                                                                  std::vector<WorldGoal> l,
                                                                  IRng& rng, Quad&& quad,
                                                                  Leg&& leg) {
    // 0x562990 on every unflagged goal (0x564060 passes flag 0 inside a cell, and the crawler
    // 0x564850's goals carry +4 = 0), the point before it the previous goal's end. The roll
    // moves the end byte inside the goal's own cell (+14 / +15). M4 (0x565F00
    // 00565F00.txt): a flagged goal (0x564060's connector legs, 0x5642C0's same-cell leg) that
    // is first, or follows an unflagged goal, is replaced by 0x565120 from the point before it
    // to its end (flag 1; none pushed: the goal stays and the point does not move); a flagged
    // goal after a flagged one goes to 0x562990, which returns at once on +4 bit 0.
    const auto sgn = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    const auto cell_of = [](int v) { return v >= 0 ? v / 96 : -1 - (-1 - v) / 96; };
    int px = mx, py = my;
    std::vector<WorldGoal> spliced;
    spliced.reserve(l.size());
    bool first = true, prev_flag = false;
    for (WorldGoal& g : l) {
        if (g.flag) {
            const bool remake = first || !prev_flag;
            first = false;
            prev_flag = true;
            if (remake) {
                std::vector<WorldGoal> s = leg(px, py, g.x, g.y);
                if (s.empty()) {
                    spliced.push_back(g);
                    continue;
                }
                for (WorldGoal& q : s) {
                    q.flag = true;
                    spliced.push_back(q);
                }
                px = spliced.back().x;
                py = spliced.back().y;
                continue;
            }
            spliced.push_back(g);
            px = g.x;
            py = g.y;
            continue;
        }
        first = false;
        prev_flag = false;
        const bool x_goal = g.gy == 0;   // 0x562990 tests +9 first, then +8
        const int whole = x_goal ? g.x : g.y;
        const int base_cell = cell_of(whole) * 96;
        const int base = whole - base_cell;
        int v = base;
        for (int tries = 0; tries < 25;) {
            const bool up = (rng.next_u32() % 2u) != 0;
            const int k = 8 * static_cast<int>(rng.next_u32() % 4u);
            const int nv = up ? base + k : base - k;
            if (nv < 0 || nv > 0x5F) continue;   // <= 0x5F on the unsigned word
            ++tries;
            v = nv;
            if (x_goal ? quad(base_cell + nv, py) : quad(px, base_cell + nv)) break;
        }
        if (x_goal) {
            g.x = base_cell + v;
            g.y = py;
            g.gx = sgn(g.x - px);
        } else {
            g.x = px;
            g.y = base_cell + v;
            g.gy = sgn(g.y - py);
        }
        px = g.x;
        py = g.y;
        spliced.push_back(g);
    }
    return cut_corners(mx, my, spliced);
}

}  // namespace goc::core
