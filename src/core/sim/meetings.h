// The 0x94 meeting (0x521F90, vtable 0x77F6D0; deep-RE).
// (teamsched round 7):
// retail makes one only in the player's street group order 0x6DA370 -> 0x6DA6D0
// (World::street_group_order) and in the regroup 0x4DC340; the weekly commit 0x48FF60 hands
// its records straight to their men (release_direct) and makes none. The notes below date
// from the recode's weekly musters (retired): a crew walks to its meeting point, the check-in
// machine transfers the roster (hood -> lieutenant PROMOTION when no leader
// came, lieutenant -> hood DEMOTION when a second leader arrives, crew
// hand-over to an arriving boss), the booked week orders are released to
// the assembled crew, and completed week orders BANK the carried take —
// minus the member's own cut only when he is disgruntled AND underpaid
// (Person_WeekOrderComplete 0x4C3AA0).
//
// Staging notes (the recode's flat entity/order model):
// - The original keys crews on the person +0x68 squad pointer and the two
//   book queues (+0x88/+0x140); the recode keys crews on the
//   crew_leader_index1 backref (the +0xC0 team; the check-ins write the +0xBC
//   head, head_index1) and captures the weekly AI's planned orders
//   into the meeting instead of the gangster-book commit path (which the
//   recode does not model yet — SWARM GAP LEDGER item 1).
// - Meetings round-trip through GOCS v13 saves (a mid-muster save resumes
//   with its captured week orders); pre-v13 files still reload with the
//   meeting list reset and re-form at the next weekly pass.
// - P1 / P2: no host at creation (0x521F90 zeroes +0x68); the leader's own update
//   checks him in once his meeting GoTo has gone (0x4C3DD0 mode 2), he hosts (0x5226D0
//   @0x522D3D) and his +0x114 men leave list A with him (@0x522D72); hoods never check in.
//   A meeting finishes only on an empty list A (0x522EA0); what is left at the
//   rollover is deleted by World_cleanup_week 0x663A00 (purge_week, P3).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/sim_log.h"

namespace goc::core {

// Person week-order mode (person +0x150 bits 2-3).
enum : std::uint8_t {
    kModeNormal = 0,
    // 1: the street order's regroup is due (0x6DA6D0 / 0x4DC340 set it; 0x4C3DD0 case 1 runs it
    // once the man has no order). kModeInWeekOrder is the pre-round-7 name.
    kModeStreetOrder = 1,
    kModeInWeekOrder = 1,
    kModeGoingToMeeting = 2,
    kModeAtMeeting = 3,
};

// A captured week order awaiting release (the meeting +0x6C queue): the
// planned order plus the unit it was planned for (release re-targets to
// the host when the unit never arrived — the crew hand-over of jobs).
struct CapturedOrder {
    std::uint32_t unit_index1 = 0;
    Order order;
};

// (lane DSP1): a squad seat. 0x495C00 makes the men of every row a crew-n
// order spans the head's squad (+0xBC = the head), so World::dispatch_team_orders writes
// each such row man as a seat entry straight after the order's own entry: a copy of the
// order with crew 0 and unit_index1 = the row man. A booked order never has crew 0
// (0x4917D0 refuses it @0x491CF1), so the marker cannot collide; the seat is never
// assigned - MeetingSystem::finish hands its man to the preceding order's squad. The
// list round-trips through the meetings' GOCS block unchanged (no format change).
inline bool is_squad_seat(const CapturedOrder& c) { return c.order.crew == 0; }

struct Meeting {
    std::uint32_t id = 0;               // +0x20 serial + 1 (debug "Meeting ID"; 0 = none)
    int gang = -1;
    std::uint16_t anchor_col = 0, anchor_row = 0;   // +0x04 rendezvous
    std::uint32_t host_index1 = 0;      // +0x68 host person
    std::vector<std::uint32_t> en_route;   // CList A: members on the way
    std::vector<std::uint32_t> arrived;    // checked-in crew
    std::vector<CapturedOrder> captured;   // +0x6C captured week orders
    std::uint8_t max_crew = 0;          // +0x8C max crew requirement
    bool done = false;                  // +0x1C done flag
    // P6 (teamsched round 9): the meeting's own spot ring at +4 - the
    // ctor's 0x60BE10 (place (-1, -1), sub 48 / 48, +8..+0x14 zero), moved by 0x5214F0's snap
    // (open). 0x4C3DD0 case 1 deals the leader's and each +0x114 man's place from it
    // (0x404656 -> 0x60BAB0 on meeting+4, @0x4C4E1D / @0x4C4ECB); the ring keeps its position
    // between calls. Saved (GOCS v262 tail; placeholder number).
    MovementSystem::SpotRing ring{-1, -1, 48, 48, 0, 0, 0, 0};
    // On city +0x2A8 (0x40419C, 0x6DA6D0 L754). The regroup 0x4DC340's meeting for a promoted
    // split head (@0x4DC809-@0x4DC836, a bare 0x521F90) is never listed: 0x663EF0 never runs
    // its update (no finish) and 0x663A00 never deletes it. Saved (v262).
    bool listed = true;
};

class MeetingSystem {
    bool fix_original_bugs_ = false;
public:
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    bool fix_original_bugs() const { return fix_original_bugs_; }
    // The regroup's unlisted meetings take recode ids above this (retail's carry serial
    // 0; a listed meeting's id is its 0x5214F0 serial + 1).
    static constexpr std::uint32_t kUnlistedIdBase = 0x80000000u;
    void clear() {
        meetings_.clear();
        direct_.clear();
        next_id_ = 1;
        phase_ = 0;
        promotions = demotions = handovers = releases = 0;
        banked = 0;
    }

    // A staging composite for the mechanics' pins (the sim's maker is World::street_group_order):
    // a street meeting (open) on the leader with the given men, then him, on list A, and his
    // 0x4C3DD0 case 1 at once (everyone gets a GoTo to the anchor; the leader's carries 0x20 |
    // 0x80 | 0x10 and mode GoingToMeeting). `host_index1` is the leader (0 or not a field unit:
    // no meeting, returns 0); the meeting's host stays 0 until a check-in (P1).
    std::uint32_t create(int gang, std::uint32_t host_index1,
                         const std::vector<std::uint32_t>& members_index1,
                         std::vector<CapturedOrder> captured,
                         EntityStore& entities, OrderSystem& orders,
                         MovementSystem& movement, IRng& rng);

    // (round 7): 0x6DA6D0's meeting: the 0x94 ctor 0x521F90
    // (host 0), 0x5214F0 on the leader's +4 (the nearest street spot, 0x608B00's draws; +0x20 :=
    // dword_79D000++, the counter MovementSystem's 0x68 records share), onto city +0x2A8
    // (0x40419C) with `captured` (his +0x88 / +0x140, 0x407BE4). Nobody joins or walks here.
    // Returns the id (serial + 1); 0 for a bad leader.
    std::uint32_t open(int gang, std::uint32_t leader1, std::vector<CapturedOrder> captured,
                       EntityStore& entities, MovementSystem& movement, IRng& rng);
    // vt+8 0x522510: List_add_unique onto list A (+0x28).
    void add_member(std::uint32_t id, std::uint32_t index1);
    // The recode's person +0x68: the live meeting whose list A, arrived list or host holds him
    // (its id, 0 = none).
    std::uint32_t meeting_of(std::uint32_t index1) const;
    Meeting* find(std::uint32_t id);

    // A crew's week orders handed straight to their men (0x48FF60 ->
    // 0x496310 -> 0x4C8BB0, no meeting): each order goes to its unit, a hood taker becomes
    // a class-28 head (A, as finish), each order's seat men become his squad. No
    // +0x150 is written (0x4C8BB0), nobody walks, and no crew prune runs (0x522EA0 is the
    // meeting's update). `captured` keeps each order followed by its seats.
    void release_direct(int gang, const std::vector<CapturedOrder>& captured,
                        EntityStore& entities, OrderSystem& orders);
    // The week's direct hand-outs (a test / debug view: gang and the entries as handed, each a
    // done record). Not saved; emptied at each human commit and by clear().
    const std::vector<Meeting>& direct_releases() const { return direct_; }
    void clear_direct() { direct_.clear(); }

    // Per-person-update pump (the World calls it on its heavy tick only):
    // 0x4C3DD0 on class-28 / 31 men with no current order: mode 1 runs case 1 (the regroup
    // 0x4DC340, the walk; round 7), mode 2 checks in (P2); then each meeting's update
    // 0x522EA0 on its phase (P3): the list-A purge, and on an empty list A the
    // crew-size prune and the finish (release orders). `rng` draws 0x60BAB0's spot jitter (the
    // World's stream; a pin passing none gets a fixed-seed local one). Unlisted meetings
    // take check-ins but never run the update.
    void tick(EntityStore& entities, OrderSystem& orders,
              MovementSystem& movement, std::vector<GangDef>& gangs,
              const CityGrid* grid, IRng* rng = nullptr);

    // Telemetry sink (crew-prune drops); optional.
    void set_telemetry(SimTelemetry* t) { telemetry_ = t; }
    // Each gang's command object (entity index + 1), retail's
    // class 30, which 0x5226D0's class switches send to their exits.
    void set_gang_commands(const std::array<std::uint32_t, 4>& c) { commands_ = c; }
    // U7: the Crime.xtx table the crew prune reads (0x522EA0 tests
    // the order kind's authored manpower, game+0x16F8 + 32 * kind + 4).
    void set_crime_table(const data::CrimeTable* t) { crimes_ = t; }

    const std::vector<Meeting>& meetings() const { return meetings_; }
    // P3: 0x663EF0 runs a meeting's update vt+0x10 = 0x522EA0 inside the heavy
    // branch when ((its +0x20 byte) + (city+0x504 >> 1)) & 0xF == 0. city+0x504 steps 1 every
    // tick at any speed (after the heavy branch; the City ctor zeroes it @0x651CB0,
    // no weekly reset), so (city+0x504 >> 1) steps 1 per heavy tick: `phase_` is that byte,
    // stepped at the end of each tick() call (one call = one heavy tick). Saved (GOCS v251).
    static bool update_due(std::uint32_t id, std::uint8_t phase) {
        return (((id & 0xFFu) + phase) & 0xFu) == 0;
    }
    std::uint8_t phase() const { return phase_; }
    void set_phase(std::uint8_t p) { phase_ = p; }
    // P3: World_cleanup_week 0x663A00 (rollover step 34) stamps every +0x2A8
    // meeting's id -1 and deletes them all (vt[0](1)), their captured orders with them.
    // The regroup's unlisted meetings are not on the list and stay.
    void purge_week() {
        meetings_.erase(std::remove_if(meetings_.begin(), meetings_.end(),
                                       [](const Meeting& m) { return m.listed; }),
                        meetings_.end());
    }
    // The meeting's vt+4 0x522570 (vtable 0x77F6D0), run by a record maker (Bribe
    // 0x4D0060 / Intimidate 0x4D1200 phase 0 on a class-16 target) on its man before it sets his
    // +0x68: off list A +0x28 (the recode's en_route); not there, and the meeting has a host
    // (+0x68), a class-29 man comes off the host's squad +0x114 (0x40600A; the recode's arrived
    // list and his +0xBC link). His +0x150 mode bits stay. Returns true when he was on a live
    // meeting (the recode keeps no +0x68 to it: MovementSystem::Record68).
    // `stop_521E00` (round 4): the Kidnap grab 0x4D45B0 follows the vt+4
    // with 0x521E00 on the same +0x68 (+0x1C := 1): the meeting is done. 0x522EA0 then skips its
    // prune and release (`if (!this[7])`), so its captured orders are never handed out,
    // and a leader still on it drops it at his next idle update (0x4C3DD0: +0x68 := 0,
    // +0x150 &= ~0xC) without checking in. The recode erases a done meeting at the end of tick().
    bool leave_522570(std::uint32_t index1, EntityStore& entities, bool stop_521E00 = false);
    bool any_live() const { return !meetings_.empty(); }

    // Weekly telemetry (tests + the report line).
    int promotions = 0;   // hood -> lieutenant (29 -> 28)
    int demotions = 0;    // lieutenant -> hood (28 -> 29)
    int handovers = 0;    // crew members transferred to a new leader
    int releases = 0;     // captured orders released
    long long banked = 0; // week-order income banked (after the cut)
    // Test/debug hook: one 0x4C3AA0 banking against grid.
    void debug_bank_till(Entity& e, std::uint32_t index1,
                         std::vector<GangDef>& gangs, const CityGrid* grid) {
        grid_scratch_ = grid;
        bank_till(e, index1, gangs);
    }

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): live
    // meetings (en-route/arrived rosters + captured week orders) round-trip
    // so a mid-muster save resumes instead of losing the captured book.
    // (The pre-v13 "meetings are transient" note above is now historical —
    // v13 files carry them; older files still reload with the meeting reset.)
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    void check_in(Meeting& m, std::uint32_t person_index1,
                  EntityStore& entities, OrderSystem& orders,
                  MovementSystem& movement);
    void finish(Meeting& m, EntityStore& entities, OrderSystem& orders);
    // 0x4C3DD0 case 2's tail / case 3: the man's kind-4 order over Stop(1, 0) and its vt+0xC8
    // copy over his +0x114 (the recode's +0xBC links, head_index1) not dead.
    void stand_4C3DD0(std::uint32_t idx1, EntityStore& entities, OrderSystem& orders,
                      MovementSystem& movement, IRng& rng);
    // 0x4C3DD0 case 1's walk: the leader (mode 2, the 0x20 | 0x80 | 0x10 GoTo) and his +0x114,
    // each to the next spot of the meeting's ring (0x60BAB0 draws on `rng`).
    void summon_one(Meeting& m, std::uint32_t idx1, bool leader, EntityStore& entities,
                    OrderSystem& orders, MovementSystem& movement, IRng& rng);
    void walk_to_meeting(Meeting& m, std::uint32_t leader1, EntityStore& entities,
                         OrderSystem& orders, MovementSystem& movement, IRng& rng);
    // 0x4DC340: the leader's +0x114 regrouped by their meetings.
    void regroup_4DC340(std::uint32_t leader1, EntityStore& entities, OrderSystem& orders,
                        MovementSystem& movement, IRng& rng);
    std::vector<Meeting> direct_;   // direct_releases()
    // finish's release half: the kept orders to their men (or the host), the squads.
    void release_kept(Meeting& m, std::vector<CapturedOrder>& kept, EntityStore& entities,
                      OrderSystem& orders);
    // Person_WeekOrderComplete 0x4C3AA0 banking: the member keeps
    // a cut (resistance * till >> 8 into his +0x13C box) only when HE is
    // disgruntled (hostility - fear > 64) AND underpaid; till - +0x13C
    // lands in the weekly income lane + the treasury.
    void bank_till(Entity& e, std::uint32_t index1, std::vector<GangDef>& gangs);

    std::vector<Meeting> meetings_;
    std::uint32_t next_id_ = 1;
    std::uint8_t phase_ = 0;   // P3: city+0x504 >> 1
    std::vector<GangDef>* gangs_scratch_ = nullptr;   // finish() banking ctx
    const CityGrid* grid_scratch_ = nullptr;
    SimTelemetry* telemetry_ = nullptr;               // Event counters
    std::array<std::uint32_t, 4> commands_{};   // set_gang_commands (a copy: a moved World keeps it)
    const data::CrimeTable* crimes_ = nullptr;        // U7: the prune's manpower column
};

}  // namespace goc::core
