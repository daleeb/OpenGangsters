// Unit order model — port of the order record semantics from
// The 42-value kind enum (OrderTarget+12),
// the serialized flag bits (OTGT+8) and the per-person queue contract
// (current at person+0x54, pending at +0x88, pop-front on completion).
// Execution behaviors land incrementally; GoTo/Patrol/ReturnToBase/Stand are
// live (they drive the movement core), the rest are queued as data.
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace goc::core {

// Kind 0x0F is RECRUIT (adjudication, this wave): the early
// port carried the "Combat at destination" reading, but
// the retail exec 0x4CF0A0 is the recruiting machine end to end — its hire
// arm filters tag-26/27/29 CIVILIANS (faction 15 at +0x84), rolls the offer
// (candidate fear-of-gang via content_get_gang_fear 0x5A2AB0 + loyalty vs
// recruiter +0x80/2 + 128), inserts hires into the gang recruit pool
// (+0x27C, the list with the 5->2 MRU trim), removes them from
// the city "people up for recruitment" list (+0x124) and plays the
// Offer/OkNormal/NoRecruit set. Status
// 0xF = "Recruiting", kind 15 = Recruiting, OrderFailed canonical
// 0xF = recruit — no combat anywhere in the function body.
enum class OrderKind : std::uint8_t {
    GoTo = 0x00, GuardLocation = 0x01, RunBusiness = 0x02, Shoot = 0x03,
    Stand = 0x04, AdjustProtection = 0x05, BuyPremises = 0x06,
    CollectProtection = 0x07, DeliverMoney = 0x08, SetUpBusiness = 0x09,
    Explore = 0x0C, WorkAtBusiness = 0x0D, Patrol = 0x0E,
    Recruit = 0x0F, ReturnToBase = 0x10, BribePerson = 0x11,
    ExtortBusiness = 0x12, IntimidatePerson = 0x13, Kidnap = 0x14,
    Raid = 0x15, Meeting = 0x16, Ambush = 0x17, AssaultPerson = 0x18,
    BombBusiness = 0x19, KillPerson = 0x1A, SmashUpBusiness = 0x1B,
    TorchBusiness = 0x1C, TailPerson = 0x1D, GuardPosition = 0x1E,
    ExportGoods = 0x1F, ArrestEscort = 0x20,
    // Lane squads r10: the class-18 investigation squad's goal 33 (0x576B30; the kind tick 0x747080).
    Investigate = 0x21,
    Audit = 0x24, EvadeTax = 0x25, EmployPolice = 0x26, GoStraight = 0x27,
    RunForOffice = 0x28, BribeOfficial = 0x29,
    // 0x75E0E0 kind 0x2A clears +1256 = Resume crime, 0x2B drops out = Withdraw
    // (0x5B8DC0; Crime.xtx rows 42 / 43).
    ResumeCrime = 0x2A, WithdrawCampaign = 0x2B,
};

const char* order_name(OrderKind k);

// Serialized flag bits (spec §1.3). Bits 10-14 hold the executor PHASE
// (12_orders_net_sweep: `(flags & 0x7C00) >> 10`, written as
// `flags = flags & 0xFFFF83FF | (phase << 10)` by every multi-phase exec).
enum OrderFlags : std::uint32_t {
    kOrderDone = 1u << 0,
    kOrderAggressive = 1u << 1,
    kOrderAreaSmall = 1u << 2,
    kOrderRouteAlt = 1u << 3,
    kOrderPlanned = 1u << 4,
    kOrderReport = 1u << 5,
    // A recode mark, not a retail bit. The ArrestEscort is
    // the F.B.I. detail's goal 32 (the raid squad's, 0x585CB0), whose deliveries (0x583DC0
    // case 3 at the station, 0x580360 at the F.B.I. weekly) append the captive to the force's
    // +0xF8 list; Order::money then holds the detail's +0xBC case (a crime serial, 0 = none).
    kOrderFbiDetail = 1u << 6,
    kOrderAutoIssued = 1u << 7,
    kOrderNoDistract = 1u << 8,
    kOrderWeeklyRepeat = 1u << 9,
    // C4 (a recode mark, not a retail bit): the ArrestEscort is a police squad's goal 32
    // (0x746950; the squad head's street challenge, 0x7496F0). Its station bank puts a class 28 /
    // 31 captive's +0x114 men on the police list first (@0x746F6B), its crew stays held under it
    // (upkeep) and its weekly (0x7425E0 @0x74260B-@0x74278B) delivers them.
    kOrderPoliceSquad = 1u << 15,
    kOrderPhaseMask = 0x7C00,   // bits 10-14: exec phase machine state
    // (lane teamsched): retail's +0x0C is one dword (0x4CB870 tests 0x1, 0x20,
    // 0x80, 0x100, 0x8000 and masks 0x7C00 / 0xFFFF83FF on the same word). The recode's bits
    // 6 / 7 / 15 are its own marks (kOrderFbiDetail / kOrderAutoIssued / kOrderPoliceSquad), so
    // retail 0x80, 0x40 and 0x8000 ride above bit 15 (GOCS v219 saves the word as 32 bits).
    // Retail 0x80: the order copy of an armed street verb, 0x6DA6D0 L659 / L1241 (and the
    // meeting GoTo @0x4C4E0C). The AI's bound orders never carry it (C17.2 / C18.3).
    kOrderCopy80 = 1u << 16,
    // Retail 0x40: Cancel Order 0x4DBF10 L80 (and the meeting's mode-3 exit 0x4C3DD0 L360);
    // read only by 0x495770 L186 (the team grid's rows part).
    kOrderReleased40 = 1u << 17,
    // Retail 0x8000: set only by the GoTo exec 0x4CB870 L78 (@0x4CBCD5) after its 0x495770
    // handback (the waiting GoTo); the order band's "Waiting for hoods" reads it (0x68E120).
    kOrderHandedBack = 1u << 18,
    // Lane squads (a recode mark, not a retail bit): a police squad member's copy of his
    // squad's order, handed by the squad's vt+0xC8 0x747F90 at 0x74A4C0 / 0x587310. The copy
    // sits over the man's own order (retail overwrites his +0x54 and re-copies the squad's
    // next order at the squad's done arm, 0x747B30's tail); it goes when the squad's order is
    // no longer the one copied (World::police_squad_copies). Saved with the v219 tail.
    kOrderSquadCopy = 1u << 19,
    // Lane squads r2 (a recode mark, not a retail bit): the policeman's own shoot goal, the 0x70
    // kind-3 record 0x516770 (constable / squad, vt+0xFC) / 0x425790 (agent) installs; the recode
    // runs it as the KillPerson exec. Its target moves on 0x516A70 / 0x425A90 case 3's 8-tick
    // retarget (World::police_shoot_retarget), not on the Kill's own ends. Saved with the v219
    // tail. The squad's goal 26 (0x74A4C0's kind 0x1A) does not carry it.
    kOrderPoliceShoot = 1u << 20,
    // Lane squads r7 (recode marks, not retail bits): the police squad's goal list. Retail keeps
    // a squad's goals on its current order (+0x54's +0x5C list; 0x743CE0 switches on the top
    // one) and 0x568F20 deletes them when the order is suspended. The recode holds the walk goal
    // (2) as the movement leg (Slot::leg_active) and a timed Stop (goal 1, +10 = 0) as
    // Slot::wait_ticks; these two mark the goals it had no place for. Saved with the v219 tail.
    // Goal 1 with +10 = 1 (0x565C30(1, 0)): the Stop that waits until every man is free
    // (0x743CE0).
    kOrderSquadWait = 1u << 21,
    // Goal 6 (0x565B00, pushed by the squad Kill's tick 0x747B30 phase 0): the pursuit, with
    // its own prune and drain cadence (0x743CE0).
    kOrderSquadPursuit = 1u << 22,
    // A police head cannot have the men-free Stop and goal 6 together.
    // Both bits on its Kill mean a promoted 10 over 6 (0x5E0780).
    // The car itself and its sub-state live on the saved journey.
    kOrderSquadCarOverPursuit = kOrderSquadWait | kOrderSquadPursuit,
    // Lane squads r8 (recode marks): goal 6's own bytes. Its sub-state +0x14 (0 / 2 / 3 / 4,
    // 0x5DF4C0's switch) in bits 23-25, its sight bit (+0x18 & 0x40, set by vt+0xBC and cleared
    // by vt+0x44 at 0x5DF4C0 0x5DE7D0) in bit 26, and its mode (+0x18 bits 3-5:
    // 4 when set, else 1; 0x565B00's a5) in bit 27. Saved with the v219 tail.
    kOrderSquadGoalSubMask = 7u << 23,
    kOrderSquadSight = 1u << 26,
    kOrderSquadMode4 = 1u << 27,
    // (round 11; a recode mark, not a retail bit): a Stand whose
    // Order::money is the count of a goal 12 (0x565790 mode 0) and whose target_index1 is its +12.
    // The Stand's exec pushes the Slot's Stop (0x5D2740 case 0xC: face + draws) and pops with it:
    // 0x462B10's Stop(0, 300, a4) (the Recruit offer's walk, stand and walk back).
    kOrderStop12Stand = 1u << 30,
    kOrderSquadGoals = kOrderSquadWait | kOrderSquadPursuit | kOrderSquadGoalSubMask |
                       kOrderSquadSight | kOrderSquadMode4,
    // P6 (teamsched round 9; recode marks, not retail bits; bits 28-29,
    // moved off squads r8's 23-27 at merge 131): the goal
    // list 0x4C3DD0 case 1 builds on a walker's order. Each +0x114 man's order (@0x4C4EAA-
    // @0x4C4EF2): goals cleared (0x407FD1 = 0x5631B0), the Stop 0x40124E(1, 0) = 0x565C30 (goal
    // 1, +10 = 1: the wait), then 0x401B5E = 0x568870 case 0's walk to the ring spot over it
    // (0x407068 = 0x564060). kOrderMeetStop is that Stop, kOrderMeetWalk the walk goals on top
    // of it (the leader's order, @0x4C4DF6-@0x4C4E37, takes the walk with no Stop). The recode's
    // GoTo exec runs the walk (no car: 0x568870 pushes walk goals, the exec's 0x4C5810 never
    // runs under them); when it is spent the Stop holds the man (OrderSystem's GoTo arm). Saved
    // with the v219 tail.
    kOrderMeetStop = 1u << 28,
    kOrderMeetWalk = 1u << 29,
    // Teamsched r21: the street Stop's copy (0x70D680, flags 0x112) carries it too; retail puts 0x100 on a
    // kind-0 order only at 0x4CB790, 0x70D680 and its net twin 0x4898F0.
    // Carry r11 (3.E; a recode mark, not a retail bit): the crew flee host's GoTo, 0x4CB790's
    // fresh 0x70 order (kind 0, dest words 0 / 0, +0x0C |= 0x110). Retail's GoTo exec 0x4CB870 runs a
    // 0x100 GoTo at phase 0 as the "back off" arm: the order's own dest is not walked; a
    // point 15 cells off (toward the gang's +0x2D0 when 1440+ units away, else on a random heading)
    // is. The card's Wait on a GoTo card carries it too (card_wait_flag, carry r12b); the recode's squad copies and
    // parks stand for retail walk GOALS (no order record), keep bit 8 as their own mark and never take the arm.
    // Saved in the flags dword.
    kOrderFleeHost = 1u << 31,
};

// Lane squads r8: goal 6's sub-state (+0x14) in the order's mark bits.
inline unsigned squad_goal_sub(std::uint32_t flags) {
    return (flags & kOrderSquadGoalSubMask) >> 23;
}
inline std::uint32_t with_squad_goal_sub(std::uint32_t flags, unsigned sub) {
    return (flags & ~static_cast<std::uint32_t>(kOrderSquadGoalSubMask)) | ((sub & 7u) << 23);
}

// S18 / C9: the phase an order ends on when retail's man would still be
// running it at the weekly reset (0x4C3AA0 deletes the schedule unreported, so the done
// path 0x4C5D70 -> 0x495770 and the debrief's settle 0x49B700 never run for it).
inline constexpr std::uint8_t kOrderPhaseUnreported = 31;

// A Kill whose pursuit goal (0x5DF4C0 for a gang hunter; its
// twin 0x5DE990) is in its search phase (goal
// +0x1C == 1): bar to bar, asking. The order's blob A holds the bars picked
// (order +0x28, 0x60BA00), the slot's chase cell the walk point.
inline constexpr std::uint8_t kOrderPhaseKillSearch = 5;

// (capture C30): retail's phase 4 of the Kill exec 0x4D6E40's person
// arm. Phase 3 sets it before the entry 0x665A90 (@0x4D7930); whoever holds the order when the
// entry is over (the intruder, or the man of his party who took a copy of it, 0x4C8450) strikes
// 0x4E0220 on his next exec (@0x4D7947). The recode's phase 4 is its done marker, so the strike
// phase takes an unused number.
inline constexpr std::uint8_t kOrderPhaseKillStrike = 6;

// The same goal with the man out of his gang's sight (0x5DF4C0 cases 2 and 3): 7 walks to the place where he was last
// seen, 8 from there up to 20 cells toward him. Both walk to the slot's chase cell.
inline constexpr std::uint8_t kOrderPhaseKillTrail = 7;
inline constexpr std::uint8_t kOrderPhaseKillNear = 8;

// Order-refusal reason codes (PlayOrderRefusedSpeech 0x5BBEE0):
// resource refusals -1..-12 mapped to the Samples\{Male|Female}\*.wav barks.
// Exposed on the order feedback so the audio layer can voice them.
enum OrderRefusal : int {
    kRefusalNone = 0,
    kRefusalNotEnoughTime = -1,
    kRefusalNotEnoughPeople = -2,
    kRefusalNotEnoughCarsAlt = -3,   // second "NotEnoughCars" string copy
    // (lane ORD7): 0x4917D0 pass 2's preferred person not on the team (@0x4924AE);
    // 0x5BBEE0 has no case for it (silent).
    kRefusalNotOnTeam = -4,
    kRefusalNotEnoughCars = -5,
    kRefusalNotEnoughBombs = -6,
    kRefusalNotEnoughMoney = -7,
    kRefusalNotEnoughLand = -8,
    kRefusalOnlyThisMuch = -10,
    kRefusalCrimesPending = -11,
    kRefusalNotEnoughGuns = -12,
};

// Order feedback record (Msg_OrderFailed 0x481290 + the refusal barks):
// consumed by the UI/audio layer after each tick (public surface only).
struct OrderFeedback {
    std::uint32_t entity_index = 0;
    OrderKind kind = OrderKind::Stand;
    int reason = kRefusalNone;   // OrderRefusal, or 0 = plain order-failed
    // Exchange cell for the refusal-branch barks:
    // the business-exchange executors fill their counter cell so the
    // counterpart's NotPaying line is voiced (and gendered) AT the
    // business, matching the racket-flip sweep's owner convention.
    // 0xFFFF = no cell (person-target / self-voiced fails).
    std::uint16_t fc = 0xFFFF, fr = 0xFFFF;
};

// The order-target bitmap — retail's 16-byte
// {u8* bits; u32 w; u32 h; u32 bytes} (ctor 0x411C90: bytes =
// ((w*h - 1) >> 3) + 1), bit index w*y + x, MSB-first (128 >> (i & 7)).
// test 0x411D30 / set 0x411E80 (bounds-checked) / popcount 0x4125C0.
struct OrderArea {
    std::uint16_t w = 0, h = 0;
    std::vector<std::uint8_t> bits;
    void resize(std::uint16_t nw, std::uint16_t nh) {
        w = nw;
        h = nh;
        const std::size_t n = static_cast<std::size_t>(w) * h;
        bits.assign(n ? ((n - 1) >> 3) + 1 : 0, 0);
    }
    bool empty() const { return bits.empty(); }
    bool test(int x, int y) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return false;
        const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
        return (i >> 3) < bits.size() && (bits[i >> 3] & (0x80u >> (i & 7))) != 0;
    }
    void set(int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
        if ((i >> 3) < bits.size())
            bits[i >> 3] = static_cast<std::uint8_t>(bits[i >> 3] | (0x80u >> (i & 7)));
    }
    // 0x411E80's clear twin (bounds-checked).
    void clear_bit(int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
        if ((i >> 3) < bits.size())
            bits[i >> 3] = static_cast<std::uint8_t>(bits[i >> 3] & ~(0x80u >> (i & 7)));
    }
    // 0x411F40: every bit cleared, the size kept.
    void clear_all() { std::fill(bits.begin(), bits.end(), std::uint8_t{0}); }
    int count() const {
        int n = 0;
        for (const std::uint8_t b : bits)
            for (unsigned v = b; v; v &= v - 1) ++n;
        return n;
    }
};

struct Order {
    OrderKind kind = OrderKind::Stand;
    std::uint32_t flags = 0;   // Retail +0x0C is a dword
    // Destination (fine cell + sub offsets); 0xFFFF col = none (spec: a GoTo
    // with dest 0xFFFF completes immediately).
    std::uint16_t dest_col = 0xFFFF;
    std::uint16_t dest_row = 0xFFFF;
    std::int8_t dest_sub_x = 48;
    std::int8_t dest_sub_y = 48;
    std::uint32_t target_id = 0;   // OTGT+24 target (re-acquired by id)
    // Engine-internal handle: entity INDEX + 1 (0 = unset). Stock ids collide
    // across sections 5/15, so in-process orders address by index.
    std::uint32_t target_index1 = 0;
    std::int32_t money = 0;        // +28 (price/amount/level by kind)
    std::uint8_t crew = 1;         // +13 crew size
    // Patrol anchor radius in cells — the fallback for a Patrol that carries
    // neither a beat (Entity::patrol_area) nor an area (below).
    std::uint8_t patrol_radius = 4;
    // Blob A (OTGT+0x24). Block kinds (5/7/0xC/0xE/0x17/0x26)
    // hold a 40x32 block bitmap, cell kinds (0x12; 0xF/0x13 without a
    // person) the raw 200x160 cell selection (0x5B8DC0). Empty = not
    // picked: OrderSystem::seed_area records the destination point.
    // Serialized in the GOCS v40 tail (b).
    OrderArea area;
    // SetUpBusiness payload (OTGT+68/+69): mode 3 =
    // build legal on a lot, 2 = convert a front to an illegal premises;
    // bkind = the economics/illegal type row.
    std::uint8_t setup_mode = 3;
    std::uint8_t bkind = 0;
    // (2): an illegal set-up's front, the
    // record's +70 / +72 (0x6937D0 writes the AI's host there, the
    // book 0x69DAB0's pick). 0x4CD2E0 case 2 copies +70..+75 into the new
    // premises cell's +86..+91 (the tile record, CellPremises::tile_col /
    // tile_row). 0xFFFF = none. GOCS v77 tail.
    std::uint16_t front_col = 0xFFFF;
    std::uint16_t front_row = 0xFFFF;
    // The GoTo exec 0x4CB870's in-place 0x607530 conversion of a
    // built destination, the point 0x4C5810 decides the car
    // against and walks to. 0xFFFF = not converted yet, 0xFFFE = scanned, no door (the
    // walk keeps 0x564060's own door arm). Kept through the car fetch and the ride.
    // GOCS v83 tail (the order book).
    std::uint16_t door_col = 0xFFFF;
    std::uint16_t door_row = 0xFFFF;
    std::int8_t door_sx = 48;
    std::int8_t door_sy = 48;
    // (PT11): the record's +32 byte, the class a Recruit is
    // for. The ctor 0x566900 sets 16 (no class) on every record and the copy 0x567220 carries
    // it; only the job card's Recruit (0x5B8DC0 case 0xB) writes it, from the card's +12649
    // (the type strip 754 / 755 / 756 = 26 / 27 / 29, 0x5B10E0; 29 when the card opens,
    // 0x5B1D70 / 0x5B85F0). Read by the booked card's browse (0x5B3440 case 0xF -> 0x5BB570,
    // the caption; Edit restores the card's class from it) and the duplicate compare
    // 0x5671B0. The executor 0x4CF0A0 never reads it (its sweep takes any free tag 26 / 27 /
    // 29; the class only shaped the area the card let the player pick). GOCS v107 tail.
    std::uint8_t recruit_class = 16;
    // (2) / (lane econ2): the Bribe order's +0x1C target when it is
    // not a recode entity. Retail's target is a person of class 0x0F (a shop keeper, the cell's
    // vt+0xA8 occupier) or 0x23 (a city+0x44 newspaper org); the recode keeps the keeper as the
    // master cell's bytes and the org as World::newspaper_orgs_[target_org]. kTargetEntity = an
    // entity target (target_id / target_index1); kTargetKeeper = the keeper of the dest's master
    // cell; kTargetOrg = the org target_org. GOCS v226 tail (sparse).
    static constexpr std::uint8_t kTargetEntity = 0, kTargetKeeper = 1, kTargetOrg = 2;
    std::uint8_t target_place = kTargetEntity;
    std::uint8_t target_org = 0;
    // (lane choices): the record's word +0, the order's serial. The ctor
    // 0x566900 takes `word_79D59C++` for a fresh order (a3 != 0; word +2 := the same) and 0
    // otherwise; the copy 0x567220 carries it, so a team's copies of one order share it. Last
    // Week's Orders keys its nodes on it (0x437DC0 @0x437E3A-@0x437E5A). The recode stamps it
    // when the order is first queued or booked (OrderSystem::stamp_serial); 0 = never stamped
    // (a hold / goal host). GOCS v213 tail.
    std::uint16_t serial = 0;
    // r15 ("round 15"): the record's word +8, the order's own countdown.
    // The hand 0x4C8BB0 (thunk 0x401834) writes crime.txt row +0 of the kind into it for kinds
    // 7 / 8 / 0xC / 0xF / 0x11 / 0x12 / 0x13 / 0x15 / 0x19 / 0x1B / 0x1C / 0x1E (0 for 2 / 6 / 9;
    // the others keep the constructor's value: 0 here). Only the Donate exec (0x4CE040 phase 3)
    // reads it from the order; the other kinds' countdowns ride Slot::wait_ticks. GOCS v273 tail.
    std::int16_t timer = 0;
    // Only for a live order under 0x74A090 / 0x462B10's temporary goals.
    // Copied queues share an immutable snapshot. Deleting the host drops it.
    std::shared_ptr<const struct InterruptedWalk> interrupted;

    // The card's Priority toggle is bit 1. Ordinary bookings also carry bit 5.
    bool priority_notice() const {
        constexpr auto required = kOrderReport | kOrderAggressive;
        return (flags & (required | kOrderCopy80 | kOrderAutoIssued)) == required;
    }
    bool priority_complete() const;

    // Exec phase machine state, stored in flags bits 10-14 exactly like the
    // original OTGT (phase 0 = regroup/approach for every multi-phase exec).
    std::uint8_t phase() const {
        return static_cast<std::uint8_t>((flags & kOrderPhaseMask) >> 10);
    }
    void set_phase(std::uint8_t p) {
        flags = static_cast<std::uint32_t>((flags & ~kOrderPhaseMask) |
                                           ((p & 0x1Fu) << 10));
    }
};

// Carry r12b (3.E rest): the job card's Wait option (0x5B8DC0 L531: +11704 == 1 -> flags bit 0x100) on a card whose
// order is a kind-0 GoTo (0x5B8DC0 case 0xC, @L327) is the SAME 0x100 the street Stop carries, so the GoTo exec's
// phase-0 back-off arm (0x4CB870) runs on it (the toggle 0x5B10E0 case 0xBE is unconditional: no card kind
// withholds it). Every other kind keeps the plain bit (their execs read it as their own, order_system.cpp).
inline void card_wait_flag(Order& o) {
    o.flags = static_cast<std::uint32_t>(o.flags | kOrderNoDistract);
    if (o.kind == OrderKind::GoTo) o.flags = static_cast<std::uint32_t>(o.flags | kOrderFleeHost);
}

// A booked (week) order carries +0x0C bit 0x20: the book's post 0x48F860 L83 and the
// specialist post 0x4C0390 L41 set it; the commit hands the record on (0x4C8BB0). The week's
// release stamps it; live, reactive and auto orders never have it.
inline Order booked_order(Order o) {
    o.flags = static_cast<std::uint32_t>(o.flags | kOrderReport);
    return o;
}

// The order end 0x4C5D70 (@0x4C5E74-@0x4C5E83) runs the team handback
// 0x402040 -> 0x495770 only for a schedule order (0x20) that is not a street copy (0x80) unless
// the GoTo exec has handed it back already (0x8000); the caller adds the +0xC0 test. Without
// 0x20 nothing is handed back (and no Msg complete goes out).
inline bool handback_at_order_end(std::uint32_t f) {
    return (f & kOrderReport) != 0 &&
           ((f & kOrderCopy80) == 0 || (f & kOrderHandedBack) != 0);
}

// Per-person order queue (current + pending; pop-front on completion).
class OrderQueue {
public:
    bool has_current() const { return current_.has_value(); }
    const Order* current() const { return current_ ? &*current_ : nullptr; }
    Order* current_mutable() { return current_ ? &*current_ : nullptr; }
    // 4b: the order a reactive goal was pushed over (preempt() puts it at the pending
    // front): retail's goal 3 sits ON that order's object, so its kind is the host's
    // (0x6F97A0 reads +0x10 == 24, Assault).
    const Order* below_current() const {
        return current_ && !pending_.empty() ? &pending_.front() : nullptr;
    }

    // Assign appends; the first order becomes current immediately.
    void assign(const Order& o) {
        if (!current_) { current_ = o; ++generation_; }
        else pending_.push_back(o);
    }
    // Reactive goal push (ai_EngageTarget 0x6F7360): the bare host order for
    // a reactive Shoot goal becomes current at once; the interrupted order
    // resumes when it completes (the original pushes the Shoot goal ON TOP
    // of the current order's goal stack — same net contract).
    void preempt(const Order& o) {
        if (current_) pending_.push_front(*current_);
        current_ = o;
        ++generation_;
    }
    // Person_SetOrder 0x4C8A70 — the new order takes the current
    // slot outright (0x4C8940 abandons the old one); the booked pending
    // list is not touched.
    void replace_current(const Order& o) {
        suspend_current();
        current_ = o;
        ++generation_;
    }
    // Person_SetOrder's abort 0x4C8940 (L21 @0x4C8954). It acts only on a BOOKED
    // current order (+0x0C bit 0x20, kOrderReport): the phase bits are cleared by the kind
    // table byte_4C8A4C (kind 1: the done bit is set first; kinds 10, 11, 22 and a Kidnap past
    // phase 6, a Bomb past its two-phase rule keep their phase), then the order's goals are
    // cleared and it is pushed to the FRONT of the pending queue (0x568F20 on +0x88, @0x4C89F4)
    // and +0x54 := 0. An unbooked current order (a live or reactive one) stays and the caller's
    // overwrite drops it. The pending queue is never cleared.
    // Kidnap phase 6's held captive (Stop(0, 12000) on the target, @0x4C8992-@0x4C89C2) needs
    // the OrderSystem and is not made here.
    // `keep_unbooked`: the player's Wait keeps a street order too (OrderSystem::wait_hold).
    void suspend_current(bool keep_unbooked = false) {
        if (!current_ || (!keep_unbooked && !(current_->flags & kOrderReport))) return;
        Order o = *current_;
        o.interrupted.reset();  // 0x568F20 clears the goals
        const auto kind = static_cast<unsigned>(o.kind);
        const unsigned ph = o.phase();
        bool clear_phase = true;
        if (kind == 1) {
            o.flags = static_cast<std::uint32_t>(o.flags | kOrderDone);
        } else if (kind == 10 || kind == 11 || kind == 22) {
            clear_phase = false;
        } else if (kind == 20) {
            clear_phase = ph < 6;
        } else if (kind == 25) {
            const bool two = (o.flags & kOrderAreaSmall) != 0;   // +0x0C bit 4
            clear_phase = two ? ph < 4 : ph < 2;
        }
        if (clear_phase) o.set_phase(0);
        pending_.push_front(o);
        current_.reset();
        ++generation_;
    }
    // Completion pops the next pending order into current (spec 0x4C5D70).
    void complete_current() {
        // The executor may advance the phase on its last update. Check the
        // finished order before the queue replaces it with the next one.
        if (current_ && current_->priority_complete()) priority_end_ = generation_ + 1;
        if (pending_.empty()) {
            current_.reset();
        } else {
            current_ = pending_.front();
            pending_.pop_front();
        }
        ++generation_;
    }
    void clear() { current_.reset(); pending_.clear(); ++generation_; }
    // The goal +0x54 deleted outright (0x4F4340 -> the order's slot-0 dtor
    // 0x56BBA0, which frees only): the current order goes, the pending queue +0x88 stays and
    // nothing is popped. A later assign() on the empty current starts that order with the old
    // pending behind it (0x4C8A70; 0x4C5D70 pops them when it ends).
    void delete_current() { current_.reset(); ++generation_; }
    // Lane gapmisc r10: the police squad's queue collapse, 0x74AF90 / 0x7425E0 @L267-@L279: with a
    // queue the current order is deleted, the queue is walked front to back with each order's phase
    // bits cleared (& 0xFFFF83FF) and the LAST (the oldest suspended order) is current; 0x405FB0
    // unlinks it and 0x403BF2 deletes the rest.
    bool collapse_to_oldest() {
        if (pending_.empty()) return false;
        current_ = pending_.back();
        current_->interrupted.reset();  // 0x74AF90 clears the goals
        current_->set_phase(0);
        pending_.clear();
        ++generation_;
        return true;
    }
    std::size_t pending_count() const { return pending_.size(); }
    // Read-only pending walk (GOCS v13 order-book serialization; replay via
    // assign() reconstructs current+pending exactly).
    const std::deque<Order>& pending() const { return pending_; }
    // GOCS v40 (b) loader: the pending orders' areas are restored in place.
    std::deque<Order>& pending_mutable() { return pending_; }
    // Current-order generation: bumps whenever the CURRENT slot changes
    // (assign-when-idle / preempt / completion pop / clear). Transient —
    // never serialized; the order-report watch diffs it per tick
    // to place the retail starting/completed builders without hooking the
    // ~40 complete_current() sites.
    std::uint32_t generation() const { return generation_; }
    bool ended_priority() const { return generation_ != 0 && priority_end_ == generation_; }

private:
    std::optional<Order> current_;
    std::deque<Order> pending_;
    std::uint32_t generation_ = 0;
    std::uint32_t priority_end_ = 0;   // transient, like generation_
};

}  // namespace goc::core
