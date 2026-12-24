// Civilian population director — port of the recovered wander loop
// Tag-16 civilians run an endless 4-state
// machine with NO schedules — pick a random building-class cell anywhere,
// walk there (door dwell on arrival), rest rand%32+16 ticks inside, repeat.
// At t=0 all stock civilians sit inside buildings and every one departs
// immediately once the sim runs (steady state ~99% walking).
//
// Review 2026-11 (retail doors): a civilian leaves a building and
// heads for one through Pos6_wanderStepPavement 0x6071E0 — the template's
// rec20 DOOR table (locations.dat stage 3, core/move/template_exits.h):
// from a random side, the first side with a door whose neighbour is a
// pavement road cell (type 0, cell+0x28 bit0, a walkable section-11
// quadrant row) — the person lands just outside the door (the door byte on
// the cross axis, 4..15 / 80..91 off the shared edge on the travel axis).
// The destination is the 0x606840 roll: a threshold by rand%10, uniform
// fine-cell samples, building types 2..11 that are not booked for
// shut-down/sale and not closed, whose door test passes and that lie on
// the walker's river bank (0x606540; the 1-in-10 roll waives it), keeping
// the last accepted and stopping early with probability LV/256 on blocks
// whose land value beats the threshold; >= 100 samples once one was
// accepted. The walk runs to the destination's door point (0x5D25A0's
// second door snap on a copy).
//
// Stage 2 (lane gaps1to1 r5): exits and entries are walked: the errand's
// walk leaves through the door the scan found (0x564060's start arm, MovementSystem::walk_out_to)
// and the entry 0x568870 (0x5D2740 L484) walks from the door point onto the building cell (the
// destination arm's 0x565120 leg); both were set-downs.
// Reductions (documented): a building with no usable door falls back to the nearest walkable cell
// (the stand-in for the vt+0x30 place-into-world fallback 0x5DB940); a Lot
// (type 1) position takes retail's 200x160 0x60AD60 spiral to the nearest cell with an
// own door (predicate 0x60DB10 read from the exe bytes). The picker's cell tests
// are retail's, read through type_cell (a part answers with its master's): GetType 2..11, the flag
// window (vt+0x88) & 0x4C0 clear (0x40 not operational, 0x80 raze booked, 0x400) and the works state
// (vt+0xC8) zero; the closure count +0x34 is never read. The pickers have no round cap (the
// sample counter is a byte, retail's); a hang guard (kHangProbe, one draw-free scan) only turns a map
// retail would freeze on into a false return. A walk's end takes the 0x5D2740 phase-1 step
// (rand(0x285) & 7, the 0x609CF0 gate, a refused gate errands at once).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/entity/appearance.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/template_exits.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"

namespace goc::core {

class CivilianDirector {
    bool fix_original_bugs_ = false;
public:
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    bool fix_original_bugs() const { return fix_original_bugs_; }
    void bind(EntityStore& entities, const CityGrid& grid, MovementSystem& movement);
    // A loaded planning save already has its population in place. Remove
    // bind's synthetic stagger so the slot-zero errands start together.
    void start_imported_week() {
        for (auto& c : civs_) c.rest_ticks = -1;
    }
    // Re-anchor after a World move (the grid lives in a std::optional whose
    // address changes when the World is moved) — same treatment as the
    // movement/traffic systems.
    void set_grid(const CityGrid* grid) { grid_ = grid; }
    // The 0x666CC0 appearance tables (null / not ready = the
    // legacy rand%400 row; the app hands them in from Heads.dat +
    // PeopleSprites.dat).
    void set_appearance(const PersonLookTables* t) { appearance_ = t; }
    // The rec20 door table (4 bytes per template). Defaults to the compiled
    // stock table; the parsed install file can be handed in instead.
    void set_template_exits(std::vector<TemplateExits> exits) {
        exits_ = std::move(exits);
    }
    // `orders` may be null; civilians with an ACTIVE explicit order yield to
    // the order executor and resume wandering when the queue empties. The
    // yield drops the errand walk this director issued and no other: a walk
    // the order's executor has issued by then, the 0x5DBF30
    // flee's above all, is the order's.
    // Called on the master update's HEAVY phase only (every other base tick,
    // city+0x86F8): the wander brain lives in the person Update vt+0x4C in
    // the original, so its dwell/rest counters count heavy ticks.
    void tick(EntityStore& entities, MovementSystem& movement,
              const OrderSystem* orders, IRng& rng, int tick_scale = 1);

    std::size_t civilian_count() const { return civs_.size(); }
    // S2: tick() / tail_acts() as per-man calls inside the man's own update.
    bool person_pass_begin(std::size_t n_entities);
    void update_person(std::size_t entity_index, EntityStore& entities, MovementSystem& movement,
                       const OrderSystem* orders, IRng& rng, int tick_scale);
    void tail_person(std::size_t entity_index, EntityStore& entities, MovementSystem& movement,
                     IRng& rng, OrderSystem* orders = nullptr);
    // Carry r9: 0x5D2740 steps +0x44 and, on its 16th, runs vt+0x58
    // (the pending-message play 0x5A3C70) before the goal switch. The civilian steps here; the
    // index of each man whose step landed on a multiple of 16 is queued for World::run_street_looks
    // (the same tick) to play. Transient: empty at every tick boundary, never saved.
    std::vector<std::uint32_t>& base_play_requests() { return base_play_; }
    // The errand machine's state for one civilian (the pins and the save test read it).
    struct CivProbe {
        std::uint32_t entity = 0;   // the civilian's entity index
        std::uint8_t code = 0;   // order +0xC bits 10-14: 0 errand due, 1 walk, 2 stand due
        int stop = -1;           // the Stop goal's count, -1 = none
        bool walking = false;
        // CIVACT: +0x64 bit 7, the act goal's kind (+8, 0xFF none), its stage and counters.
        bool act_bit = false;
        std::uint8_t act_kind = 0xFF, act_stage = 0, act_t9 = 0, act_t10 = 0;
        std::size_t act_out = 0, act_back = 0;   // detour goals still to run
        int onlook = -1;   // B: the join's Stop under the walk, -1 = none
        bool stop12 = false;               // The Stop is goal type 12
        std::uint32_t stop12_target1 = 0;  // Round 10: its +12 (entity index + 1)
    };
    // The civilian's top goal is a Stop of type 12 (the join's, standing).
    bool stop12_on_top(std::size_t entity_index) const;
    CivProbe probe(std::size_t k) const {
        CivProbe p;
        if (k < civs_.size()) {
            const Civ& c = civs_[k];
            p.entity = c.entity_index;
            p.code = c.code;
            p.stop = c.rest_ticks;
            p.onlook = c.onlook_rest;
            p.stop12 = c.stop12;
            p.stop12_target1 = c.stop12 ? c.stop12_target1 : c.onlook_target1;
            p.walking = c.mode == Mode::Walking;
            p.act_bit = c.act_bit;
            p.act_kind = c.act_kind;
            p.act_stage = c.act_stage;
            p.act_t9 = c.act_t9;
            p.act_t10 = c.act_t10;
            p.act_out = c.act_out.size();
            p.act_back = c.act_back.size();
        }
        return p;
    }
    // Test seam (the CIVACT pins): set civ k's +0x64 bit 7.
    void set_act_bit(std::size_t k, bool on) {
        if (k < civs_.size()) civs_[k].act_bit = on;
    }

    // Advance the detour's type-1 Stop. True on the update that pops it.
    static bool detour_stop_step(Entity& e, const MovementSystem& movement,
                                 int& count, IRng& rng, int tick_scale);

    // CIVACT (lane civilians): 0x5DDDC0, the civilian's ambient act, the tail of 0x5D2740
    // (@0x5D6A3F, thunk 0x40518C) when this update's walk step set var_58 (MovementSystem::
    // act_gate). Run on the heavy phase after the movement pass, in civs order. Every 32nd
    // update of the man's +0x44 byte (Entity::look_tick; the director steps it, 0x5D2740 L505),
    // a walking civilian with no +0x64 bit 7 draws rand(0x2AE) & 7; on 0 he sets the bit and
    // pushes a kind-14 goal (0x5614D0) whose sub-kind rand(0x2AF) & 0x1F picks; vt+0x80 then
    // (0x5D7110) starts it. Returns the acts started.
    int tail_acts(EntityStore& entities, MovementSystem& movement, IRng& rng);
    // PERACTOR S1: one man of tail_acts (true when his act roll ran).
    bool tail_act_one(std::size_t k, EntityStore& entities, MovementSystem& movement, IRng& rng);
    // 0x5DDDC0 on civ k alone, past the walk gate (public for the pins): true = an act started.
    bool act_roll(std::size_t k, EntityStore& entities, MovementSystem& movement, IRng& rng);
    std::size_t walking_count() const {
        std::size_t n = 0;
        for (const Civ& c : civs_)
            if (c.mode == Mode::Walking) ++n;
        return n;
    }

    // Weekly civilian replenish (top the population
    // up to `target` = Constants CIVILIANS_IN_CITY, 2000 stock). Fresh
    // civilians spawn inside a random building and join the wander loop.
    // Returns the number spawned (0 on an intact city).
    // N = target - (the live civilians + priests) in one go, no cap; `init` is
    // vt+0xC = 0x5D1FB0 (person_init.h civ_init2_5D1FB0) on each fresh civilian, which places
    // him. R1 (unsettled): the Inside rest draw (16 + rand % 32) stays the director's own.
    int weekly_replenish(EntityStore& entities, MovementSystem& movement, IRng& rng,
                         int target, const std::function<void(Entity&)>& init);

    // (the mode-3 redistribute): the weekly civ16 reset
    // 0x5D1EC0 (the 0x660B70 bank walk's vt+0x50) sets order+0x0C bits
    // 10-14 := 3; the next 0x5D2740 update's mode-3 arm rolls
    // 0x606DC0 and teleports the civilian there (vt+4, sub 48/48), mode 0.
    // 0x606DC0: a threshold by rand%10 {10,160,160,130,110,90,70,50,30,20};
    // uniform fine-cell samples of a building type 2..11 whose 0x6071E0
    // door scan passes, keeping the last; a sample on a block whose land
    // value beats the threshold stops with probability LV/256; >= 100
    // samples once one was accepted. Applied at the rollover (retail: the
    // first update after it). Returns the civilians moved.
    int weekly_redistribute(EntityStore& entities, MovementSystem& movement, IRng& rng,
                            OrderSystem* orders = nullptr);
    // 0x606DC0 alone (public for the pin).
    bool pick_redistribute(const MovementSystem& movement, IRng& rng, int& col,
                           int& row) const;
    // (I9 home cells): 0x606FF0(type) (thunk 0x40427D), the home
    // re-pick of the civ16 weekly 0x5D1EC0 when the 0x609CF0 gate rejects
    // the home +0x3E/+0x3F: the 0x606DC0 threshold / land-value stop / 100-
    // sample rule over uniform fine cells whose GetType() == type (0x5D1EC0
    // passes 9) and whose 0x6071E0 door scan passes, keeping the last.
    bool pick_home(const MovementSystem& movement, IRng& rng, int type, int& col,
                   int& row) const;
    // The 0x5D1EC0 home step on one person: the 0x609CF0 gate on the home,
    // the 0x606FF0(9) re-pick on a failure (home := it), then vt+4 SetPos
    // onto the home at sub 48/48. Returns false (no move) when no home
    // could be found.
    bool weekly_home(Entity& e, std::size_t index, MovementSystem& movement, IRng& rng) const;
    // The draws of that step on a bare home cell (the F.B.I. pool's agents are records,
    // not entities): the 0x609CF0 gate, else the 0x606FF0(9) re-pick, which becomes the home.
    // Returns false when no home could be found (the cell is left as it was).
    bool weekly_home_cell(int& hc, int& hr, const MovementSystem& movement, IRng& rng) const;

    // ---- the retail primitives (public for the pins) ---------------
    struct DoorPoint {
        int col = 0, row = 0, sub_x = 48, sub_y = 48;
    };
    // The route is pushed on dispatch. The first leg out of a building
    // goes in front of the already resolved outdoor walk.
    static void push_errand_goals(Entity& e, std::size_t entity_index, MovementSystem& movement,
                                  IRng& rng, const DoorPoint& out, const DoorPoint& dest,
                                  bool walk_out);
    // 0x6071E0 on the position (fc, fr, 48, 48): true = a door opened onto
    // pavement; `out` = the point just outside it. Draws rand%4 (start
    // side) always and one travel-axis sub draw on success.
    bool door_exit(int fc, int fr, const MovementSystem& movement, IRng& rng,
                   DoorPoint& out) const;
    // 0x6071E0 on a Pos6 in place, as 0x4DB700 @0x4DBB25 calls it on
    // its copy of the criminal's position: the Lot spiral and the block-centre / master
    // redirect write the Pos as they go (kept when the door scan then fails); a
    // door onto pavement moves it just outside with the scan's subs. Same draws as door_exit.
    bool pos_door_exit(int& col, int& row, int& sub_x, int& sub_y,
                       const MovementSystem& movement, IRng& rng) const;
    // / S17: 0x607530, the gang AI's door point (Consolidate's GoTos) for gang
    // `gang` on (fc, fr): 0x6071E0's scan behind a block-centre arm that searches the
    // block's ring for a cell the gang runs or protects (0x609CF0 draws on each).
    bool gang_door(int fc, int fr, int gang, const MovementSystem& movement, IRng& rng,
                   DoorPoint& out) const;
    // The same predicate without the draws (does ANY side work?).
    bool has_door(int fc, int fr, const MovementSystem& movement) const;
    // (lane gapsp3): 0x60A510 (thunk 0x404B38), the compound resolvers'
    // door test on a cell: at a block centre the scan steps one column west and fails when that
    // cell is no building (0x6071E0 has no such gate), then has_door.
    bool door_60a510(int fc, int fr, const MovementSystem& movement) const;
    // 0x5C4610 (thunk 0x408AEE) on the point (col, row), whatever the
    // cell: a type 3 / 9 part moves to its master (vt+0x11C), a type 6 / 7 / 8 cell to its
    // compound's anchor (0x5C4950 / 0x5C4700 / 0x5C4A60, the least column then row of the block's
    // nine inner cells of the same kind that pass 0x60A510; none: the block's far corner,
    // @0x5C4950),
    // every other cell stays. A point off the grid stays.
    void resolve_5c4610(int& col, int& row, const MovementSystem& movement) const;
    // 0x564060's start / dest arm: the door scan 0x4065F0 = 0x6071E0 on the
    // point; none found: 0x408AEE = 0x5C4610 on it (it always answers 1) and the scan AGAIN on the
    // resolved point, a second start-side draw when the point did not move.
    bool door_exit_5c4610(int fc, int fr, const MovementSystem& movement, IRng& rng,
                          DoorPoint& out) const;
    // 0x609CF0, the weekly recruiting-site road-exit gate (one
    // rand % 4 draw once the front gate passes; null rng = a no-draw probe). The front gate
    // and an office's link cell: GetType 1..10, flags & 0x480 clear, works state 0
    // A part answering with its master.
    bool site_gate(int fc, int fr, const MovementSystem& movement,
                   IRng* rng) const;
    // (2): 0x60DB50 (thunk 0x4041AB), the cell's own door test: a type 1..10
    // cell at (fc, fr) whose template opens a door onto a pavement cell, sides 0..3 in
    // order (no draw, no block-centre arm, no flag window).
    bool own_door(int fc, int fr, const MovementSystem& movement) const;
    // vt+0x58(gang) || vt+0x60(gang), the "runs or protects" test of
    // the 0x609F40 / 0x607530 rings and the AI planners; a part forwards both to its master
    // (0x6B7AB0 / 0x6B7AD0), whose +0x07 must be 1..10 (0x61FBE0 / 0x61FCA0).
    bool gang_holds(const Cell& c, int gang) const;
    // The cell that answers c's GetType (vt+0x20) and vacant flag
    // (vt+0xDC). A part (class 0x781260) forwards both to its master (0x6B79A0 / 0x6B7990);
    // every other cell answers for itself. Null for a part whose master is missing.
    const Cell* type_cell(const Cell& c) const;
    // (2): 0x609F40 (thunk 0x4046A6), the Buy exec's phase-1 site test
    // (0x4CC470 phase 1) for gang `gang` on (fc, fr): 0x609CF0's front gate, then a vacant
    // Lot without its own door takes the block's inner cell the gang runs or protects with
    // one (0x60DB50), a block centre the office link or the ring (0x609CF0 on each held
    // cell), and the door scan on the cell found (one rand(0x13) % 4).
    bool buy_site_gate(int fc, int fr, int gang, const MovementSystem& movement,
                       IRng& rng) const;
    // 0x606840 from the walker's position: the destination BUILDING cell. `alias_reference`
    // (0x630F30 @0x63101E-@0x63101F `push edi; mov ecx, edi`): the spy passes his +0x70 slot
    // as BOTH the output and a2, so the river-bank reference (0x606540 on a2) follows every accepted
    // sample; the civilian errand 0x5D25A0 passes his own Pos6 instead.
    bool pick_destination(int cur_col, int cur_row,
                          const MovementSystem& movement, IRng& rng,
                          int& dest_col, int& dest_row, bool alias_reference = false) const;
    // S27: 0x5D25A0, the person's errand (vt+0x84 of the civilian and the hood classes),
    // for a walker the director does not keep (city+0x64's hoods): 0x606840 from where he
    // stands, the run bit rand(0x281) & 0x3F == 0, 0x6071E0 on a copy of the destination,
    // and the walk to that door point. A man on a building cell leaves through one of its
    // doors first (walked since gaps1to1 r5: 0x564060's start arm, walk_out_to; no door
    // falls back to the nearest walkable cell). False, and no walk, when no destination or
    // exit is found (retail's vt+0x30 place-into-world fallback is not modelled).
    bool person_errand(Entity& e, std::size_t entity_index, MovementSystem& movement,
                       IRng& rng) const;

private:
    std::vector<std::uint32_t> base_play_;
    void step_tick(Entity& e, std::size_t index) {   // 0x5D2740
        ++e.look_tick;
        if ((e.look_tick & 0xFu) == 0) base_play_.push_back(static_cast<std::uint32_t>(index));
    }
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): civ
    // wander records (mode/rest/target) round-trip in live vector order —
    // the wander loop's RNG draws follow civs_ iteration order.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    enum class Mode : std::uint8_t { Inside, Walking };
    struct Civ {
        std::uint32_t entity_index = 0;
        Mode mode = Mode::Inside;
        bool yielded = false;   // an explicit order took control
        // The errand machine's code (order +0xC bits 10-14, 0x5D2740 f.474): 0 errand due,
        // 1 errand walk out (a code-1 arm at its end), 2 stand due (the Stop goal is pushed next
        // update). A flee zeroes it (0x5DBF30 f.31).
        std::uint8_t code = 0;
        // The Stop goal's count (0x565C30 +8, 0x5D2740 f.519-f.560): -1 = no Stop goal on the
        // stack; >= 0 = standing, popped at the first update with frame 0 and count <= 0.
        int rest_ticks = -1;
        std::uint16_t building_col = 0, building_row = 0;   // current/target building
        // CIVACT (lane civilians, GOCS v224): +0x64 bit 7 (set by 0x5DDDC0 and by every act
        // start / end, cleared only by the 1-in-8 rand(0x296) at the head of vt+0x80 0x5D7110
        // and by the ctor 0x5D1D20).
        bool act_bit = false;
        // The kind-14 act goal over his errand walk: +8 the sub-kind (0xFF = none), +9 / +10
        // its counters. Stage: 1 walking the 0x565120 detour out to the spot, 2 the act goal on
        // top (0x5D2740 case 0xE), 3 walking the detour back. The detour goals are world px
        // (cell * 96 + sub) and their sign bytes, front = the next to run.
        struct ActGoal {
            std::int32_t x = 0, y = 0;
            std::int8_t gx = 0, gy = 0;
        };
        std::uint8_t act_kind = 0xFF;
        std::uint8_t act_stage = 0;
        std::uint8_t act_t9 = 0, act_t10 = 0;
        std::vector<ActGoal> act_out, act_back;
        // A second 0x5DDDC0 can put another act over a detour after
        // 0x5D7110 clears bit 7. Keep the interrupted goals in stack order.
        struct ActLayer {
            std::uint8_t kind, stage, t9, t10;
            bool run;
            std::vector<ActGoal> out, back;
        };
        std::vector<ActLayer> interrupted;
        // -1 absent, 0..16 type-1 Stop, -2 popped with +0x64 bit 0
        // still set until the next case-2 step (0x5D2740,827).
        static constexpr int kResumeKerb = -2;
        int kerb_stop = -1;
        bool act_run = false;
        bool detour_gate = false;   // transient, consumed in this update
        // B (GOCS v234): the Stop goal a join 0x5DD910 pushed under its walk to
        // the spot (0x402DB0: mode 0, count 127 + rand(0x2A7) & 0x7F): -1 = none. When the walk's
        // goals end it is the top goal (rest_ticks); its pop leaves code 0, so an errand follows.
        int onlook_rest = -1;
        // Stage 2 (GOCS v248): the standing (rest_ticks) is a Stop goal of type 12
        // (0x565790, pushed by a join 0x5DD910 / 0x5DD870 under its walk), not the type-1 stand
        // (0x565C30) of code 2 or indoors. Bribe 0x4D0060 / Intimidate 0x4D1200 read it
        // (0x563190(+0x54)+5 == 12, @0x4D0644 / @0x4D1774).
        bool stop12 = false;
        // Round 10 (GOCS v261 tail): the type-12 Stop's +12, the man he faces
        // (entity index + 1; 0 = none, a pre-v261 file's): the join's a3. `onlook_target1` is
        // the one under the walk (with onlook_rest); it moves to stop12_target1 at the walk's end.
        std::uint32_t stop12_target1 = 0;
        std::uint32_t onlook_target1 = 0;
    };
    // S1: one civilian's brain step, the body of tick()'s pass over civs_.
    void update_one(Civ& c, EntityStore& entities, MovementSystem& movement, const OrderSystem* orders,
                    IRng& rng, int tick_scale);
    // CIVACT helpers (civilian_director.cpp).
    void act_vt80(Civ& c, Entity& e, MovementSystem& movement, IRng& rng) const;
    void act_start_0x5D7110(Civ& c, Entity& e, MovementSystem& movement, IRng& rng) const;
    void act_walk_setup(Civ& c, Entity& e, MovementSystem& movement) const;
    void act_clear(Civ& c, MovementSystem& movement) const;
    // One update of an act in hand (0x5D2740 case 2 on a detour goal / case 0xE on the act).
    void act_update(Civ& c, Entity& e, MovementSystem& movement, IRng& rng, int tick_scale) const;
    bool act_walk_step(Civ& c, Entity& e, MovementSystem& movement, IRng& rng,
                       int tick_scale) const;

    const CityGrid* grid_ = nullptr;
    const PersonLookTables* appearance_ = nullptr;
    std::vector<Civ> civs_;
    std::vector<std::int32_t> civ_of_;   // S2: entity index -> civs_ index (-1), per heavy tick
    void tail_join_one(Civ& c, EntityStore& entities, MovementSystem& movement,
                       OrderSystem* orders = nullptr);
    std::vector<std::uint32_t> buildings_;   // replenish spawn cells (row<<16|col)
    std::vector<TemplateExits> exits_ = stock_template_exit_table();
    RiverCourse river_;

    // The door scan shared by door_exit / has_door: resolves the scan cell
    // (block-centre redirect + master), returns false when none.
    bool door_cell(int fc, int fr, int& col, int& row, const Cell*& cell,
                   const MovementSystem& movement) const;
    bool door_side_ok(int col, int row, int side, const Cell& cell,
                      const MovementSystem& movement) const;
    // The door scan proper (start side, the first door onto pavement, the point).
    bool door_scan(int col, int row, const Cell& cell, const MovementSystem& movement,
                   IRng& rng, DoorPoint& out) const;
    // The earlier anchor (nearest walkable cell, radius 1 then 2): the
    // doorless-building fallback.
    bool find_anchor(int bcol, int brow, const MovementSystem& movement,
                     int& acol, int& arow) const;
};

}  // namespace goc::core
