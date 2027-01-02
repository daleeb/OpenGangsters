// Order execution layer over the movement core (§2).
// Live behaviors this increment: GoTo (0x00; dest 0xFFFF completes
// immediately, per the exec dispatch), Patrol (0x0E; anchor + radius walk
// legs approximating the 40x32 area bitmaps), ReturnToBase (0x10) and
// Stand (0x04). Other kinds complete as soon as they become current (the
// original's dispatch-default = complete-and-start-next) until their
// executors land.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "data/gangs.h"
#include "core/combat/bout.h"
#include "core/combat/choreo.h"
#include "core/combat/combat.h"
#include "core/entity/entity.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/orders/order_results.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/telegrams.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"

namespace goc::core {

// Execution state belonging to the order underneath a temporary walk,
// Stop and return walk. The actor's controls, zone, markers and animation
// remain live. The old path and its cursor belong to the interrupted goal.
struct InterruptedWalk {
    MovementSystem::State walk;
    std::uint16_t chase_col{}, chase_row{}, wait_ticks{}, hold_ticks{}, copy_col{}, copy_row{}, gather_col{}, gather_row{};
    std::uint8_t phase{}, gate_state{}, copy_range{};
    std::int16_t stop12_count{};
    std::uint32_t stop12_target1{}, copy_target1{};
    bool leg_active{}, stop12{}, stop12_hold{}, stop12_crew{}, copy_walk{}, gather_stop{};
    bool squad_started = false;
    // v296 sub-cell bytes of the copied / gathered walk ends (0x4E2240).
    std::int8_t copy_sx = 48, copy_sy = 48, gather_sx = 48, gather_sy = 48;
};

// World-side business operations the executors trigger (SetUpBusiness
// converts fronts / builds on lots — install lives on the World because it
// touches EconState NumberPresent bookkeeping and the churn machinery).
class IBusinessOps {
public:
    virtual ~IBusinessOps() = default;
    // Illegal set-up (mode 2; 0x4CD2E0 case 2 -> 0x556110 case 2): the Lot at
    // (fc, fr) becomes a type-2 premises cell behind the front (front_col,
    // front_row), run by the builder (entity index `builder`).
    virtual bool install_illegal(std::uint32_t fc, std::uint32_t fr, int type,
                                 int gang, std::int32_t money, std::uint16_t front_col,
                                 std::uint16_t front_row, std::size_t builder) = 0;
    // Legal build (mode 3): develop a Lot cell into a gang-run business.
    virtual bool build_legal(std::uint32_t fc, std::uint32_t fr, int kind,
                             int gang, std::int32_t money) = 0;
    // S40: the warehouse (mode 6) and charity (mode 7) Set Up, 0x4CD2E0 cases 6 / 7
    // -> 0x556110 cases 6 / 7; `kind` = the order's kind byte inside its group.
    virtual bool build_civic(int mode, std::uint32_t fc, std::uint32_t fr, int kind,
                             int gang, std::int32_t money) = 0;
    // The buy settle's vacant arm (0x4CC8F0): the master is razed through
    // 0x557AF0 (thunk 0x4095E8), then the cell at the master's position takes vt+0xD8(1)
    // and the buyer's command (vt+0xAC). False = no such cell.
    virtual bool buy_vacant(std::uint32_t fc, std::uint32_t fr, int gang) = 0;
};

// Politics/legitimacy state (A6): tax ledger, election campaigns, the
// go-straight mode. Owned by the World; mutated by the politics executors.
struct PoliticsState {
    PerGang<std::int64_t> tax_due{};       // accrued 10% of positive net
    PerGang<std::int64_t> tax_paid{};      // lifetime paid (ledger row)
    // NOT state any more. The toggle is the accountant's +0xF8 (Entity::evade_tax,
    // World::gang_evading). The member only carries a pre-v123 save's per-gang byte from the
    // loader to its migration (save_state.cpp), and the layout's section C still writes a byte.
    PerGang<bool> tax_evading{};
    PerGang<bool> campaigning{};           // RunForOffice active
    PerGang<std::int64_t> campaign_spend{};
    PerGang<bool> straight{};              // GoStraight mode
    int mayor_gang = -1;   // latest gang winner for news and legacy saves
    // 0x4BD310 sets only the winning command's +1228.
    std::uint8_t mayor_flags = 0;
    bool has_mayor(std::size_t gang) const {
        return (mayor_gang >= 0 && static_cast<std::size_t>(mayor_gang) == gang) ||
               (gang < kMaxGangs && (mayor_flags & (1u << gang)) != 0);
    }
    void elect_gang(int gang) {
        if (gang >= 0 && gang < kMaxGangs) mayor_flags |= static_cast<std::uint8_t>(1u << gang);
        mayor_gang = gang;
    }
    // The lawyer's employed-police book (gang+0x48C lawyer +0xD8
    // officers count — the FBI corruption-purge story gates on the four
    // gangs' books exceeding 100, 0x59B9C0). One Employ Police purchase
    // greases one precinct.
    PerGang<std::int32_t> employed_police{};
    // ---- election race (16a; retail race record
    // 0x4BBD30 {principals +0xC/+0x10, extras[4], tallies[6]}): both
    // principal slots are NPC officials drawn from the judges pool
    // (ElectionRace_Begin 0x4BCD00 — the incumbent defends iff alive; two
    // officials stand when the mayor is dead); the up-to-4 gang extras are
    // the campaigning[] flags above. Principals are entity index1 refs
    // into the tag-21 officials; 0 = slot empty (a GANG mayor defends
    // through its own weighted score, no person principal).
    // race_active = the race is RUNNING (phases 1..5: the news/UI flag);
    // it drops on the phase-6 result week, one rollover before the record
    // resets (phase 7 -> 0).
    bool race_active = false;
    bool race_by_death = false;             // "ELECTION CALLED AS MAYOR DIES!"
    std::uint32_t principal_a_index1 = 0;   // slot 1 (+0xC)
    std::uint32_t principal_b_index1 = 0;   // slot 2 (+0x10)
    // The seated NPC mayor person (0 = City Hall NPC but unnamed — the
    // scenario-load default; an official wins -> he is seated here and can
    // later DIE, which calls the death election).
    std::uint32_t mayor_person_index1 = 0;
    // ---- the retail race record 0x4BBD30 (city+0x2554) ----------
    // race_phase = record byte +1 (0 = no race; 0x4BCD00 begins at 1 with
    // the +4 repeat flag set, 0x4BD310 steps it weekly, 6 = election day,
    // 7 = reset). race_extras = +0x14..+0x20, the campaigning GANGS in
    // entry order (0x4BC040 appends, 0x4BC0A0 compacts; -1 = empty).
    // principal_a_is_mayor: slot 1 holds the incumbent mayor ORG record
    // (city[169]+72), not a drawn official — its attitude pair is the
    // CivicSentiment channel. tallies = +0x24 u32[6] (percentages, slot
    // order A, B, extras; written by every tally call, saved since 1.9).
    // drafted = the officials whose byte +0x80 "drafted" flag a
    // race begin / top-up set (never cleared by the election machine).
    std::uint8_t race_phase = 0;
    bool race_repeat = false;
    bool principal_a_is_mayor = false;
    PerGang<std::int8_t> race_extras = per_gang<std::int8_t>(-1);
    std::array<std::int32_t, 2 + kMaxGangs> tallies{};
    std::vector<std::uint32_t> drafted;
    // The mayor org (city[169]) and its official record's +0x70 counter:
    // 0x4C32F0 counts it weekly and begins a race when it passes 21 (then
    // 0); a new org (ctor 0x4C2E20) starts at 4. No org (the seated mayor
    // died) -> no counter until an official wins.
    bool mayor_org = true;
    std::int32_t mayor_counter = 4;
};

// The armory stride shared with World::kArmorySlots (order executors index
// the flat armories vector; the World owns the authoritative constant —
// kept in lockstep by a static_assert in world.cpp).
inline constexpr std::size_t kOrderArmorySlots = 10;
// S28: the gang's bomb stock, the +0x340 word (World::kArmoryBomb). The bomb
// exec 0x4D2950 reads it @0x4D2CE1 only as the fallback test of its team spend (the stick spent
// is the crew head's +0x198). Kept in lockstep by a static_assert in world.cpp.
inline constexpr std::size_t kOrderBombSlot = 5;

// The person +0xC4 carried-weapon codes that SHOOT in
// 0x4D6E40 (1 rifle / 2 shotgun / 3 tommy / 9 pistol / 10 twin pistols),
// and each code's gang stock dword (+0x32C twins / +0x330 pistol / +0x334
// shotgun / +0x338 rifle / +0x33C tommy — the 0x6F84B0 death decrement and
// the 0x6D8D10 hire increment agree) as a recode armory slot; -1 = no gun.
// (1): one class-35 newspaper organisation of the
// city+0x44 list — its office fine cell (Pos6 +0xCC/+0xCE) and its M-base
// per-gang attitude pair (+0x18 / +0x1C), which the kind-139 Newspaper buy
// (0x4CC8F0) halves / lowers by 64 for the buyer. GOCS v37 tail (d).
struct NewspaperOrg {
    std::int16_t office_col = -1, office_row = -1;
    PerGang<std::uint8_t> hostility = per_gang<std::uint8_t>(128);
    PerGang<std::uint8_t> fear = per_gang<std::uint8_t>(128);
    // (2) (lane econ2): the rest of the org's M base the Bribe roll 0x4DD6A0 reads and
    // writes. crime = +0x20[g] (0x5A4380; the fail arm files the crime when it is over 200): a
    // stock org's stream bytes +22..25 or 0x702710 (vt+0x78 =
    // 0x7029B0) on the generated org before its move to the office. bribed = +0x24 bits
    // 16..19 (vt+0x34 = 0x5A3B50 @0x4DD72A); tip_marks = +0x24 bits 20..23 (0x5A4780 after the
    // fail arm's filing). GOCS v226 tail.
    PerGang<std::uint8_t> crime{};
    std::uint8_t bribed = 0;
    std::uint8_t tip_marks = 0;
};

inline constexpr bool is_gun_code(std::uint8_t w) {
    return w == 1 || w == 2 || w == 3 || w == 9 || w == 10;
}
inline constexpr int gun_armory_slot(std::uint8_t w) {
    switch (w) {
        case 9: return 0;    // Pistol
        case 2: return 1;    // Shotgun
        case 3: return 2;    // Tommy Gun
        case 1: return 6;    // Rifle
        case 10: return 7;   // Twin Pistols
        default: return -1;
    }
}
// Each gun code's crew-head armory dword as an index
// into Entity::lt_armory (+0x184 + 4*i; the 0x494410 locals, the cmd27
// table, Person_DropWeapon 0x6F8D70 agree); -1 = no gun.
inline constexpr int lt_armory_slot(std::uint8_t w) {
    switch (w) {
        case 10: return 0;   // +0x184
        case 9: return 1;    // +0x188
        case 2: return 2;    // +0x18C
        case 1: return 3;    // +0x190
        case 3: return 4;    // +0x194
        default: return -1;
    }
}

// (14): the mayor org's per-gang sentiment pair — the
// retail city-hall official record's +0x18 hostility / +0x1C counter
// channels (game+0x2A4 +0x48, getters 0x5A2AB0/0x5A42B0). Written by the
// damage resolution (0x4DE430: 8x damage/100 for bomb cases, 4x for the
// block-walk cases), relieved x0.95 by the Donate exec (0x4CE3A0) and aged
// by the weekly officials pass; read by the police beat allocator
// (Mayor_ScalePoliceAllocation 0x4C3190: n*(sumDelta/4+355)/1320) and the
// week-end "MAYOR SLAMS THE MOB" story generator (0x599520 argmax).
struct CivicSentiment {
    PerGang<std::uint8_t> hostility{};   // +0x18[g] anti-gang anger
    PerGang<std::uint8_t> counter{};     // +0x1C[g] counter channel
    // +0x20[g], the crime channel (0x5A4380). The mayor's randomize 0x4C2FD0
    // stores u8(Constants[83] + hostility_pre_step - counter) per gang (0x40285B = 0x5A43B0),
    // before the opponents-byte step; a stock scene carries the stream's byte (+22..25); the
    // election copy 0x5A18C0 replaces it with the winner's. No other writer.
    PerGang<std::uint8_t> crime{};
    // +0x24 bits 20..23, bit g = "he tipped the police off about gang g" (0x5A4780).
    std::uint8_t tip_marks = 0;
};

// / S16: the police chief, the person the police
// force embeds at city+0x29C + 0x48 (vtable 0x77FC20, type 33). Per gang g: A =
// +0x18+g (0x5A2AB0 / vt+0x68 0x5A2C50 / vt+0x6C 0x5A2B10), B = +0x1C+g (0x5A42B0 /
// 0x5A42E0), C = +0x20+g (u8(Constants[73] + A - B), set at load, never written in
// play), and +0x24 bit 16+g, bribed by g (vt+0x34 0x5A3B50). Writes clamp to 0..255.
// The writers in play: the mayor's weekly pull of A (0x4C32F0), the lawyer's
// kind-41 bribe (0x75F940) and the 0x4DE430 cascade's police arms (A += 4 / 16 / 64
// x a2 / 100 through vt+0x6C, @0x4DE769 / @0x4DE983 / @0x4DF3EA ...). Officials 31's gate and Bribe 36's price read him.
struct PoliceChief {
    PerGang<std::uint8_t> a{};
    PerGang<std::uint8_t> b{};
    PerGang<std::uint8_t> c{};
    std::uint8_t bribed = 0;   // bit g = +0x24 bit 16+g
    std::uint8_t tip_marks = 0;   // +0x24 bits 20..23 (0x5A4780), GOCS v125
    // 0x5A4400: the resistance toward gang g.
    int res(int g) const {
        const auto i = static_cast<std::size_t>(g & (kMaxGangs - 1));
        return (static_cast<int>(a[i]) - static_cast<int>(b[i]) + 256) >> 1;
    }
};
// 0x579820, the chief's vt+0x64 quote to gang g: Constants[118] (POLICE_CHIEF_BRIBE_BASE)
// + Constants[119] (POLICE_CHIEF_BRIBE_MULTIPLIER) * res(g) / 255.
std::int64_t police_chief_price(const PoliceChief& chief, int g,
                                const data::GameConstants* constants);

// Mutable world context for order executors that touch the map/economy
// (extortion writes racket owners; collections move money; kills fire the
// combat resolver; crimes file into the justice system).
struct OrderWorldContext {
    CityGrid* grid = nullptr;
    // The live entity store (the reveal riders' occupier-identity writes;
    // rebuilt per context refresh like every other pointer here — a moved
    // World re-stamps it, so it can never dangle across the test pattern
    // of returning World by value).
    EntityStore* store = nullptr;
    std::vector<GangDef>* gangs = nullptr;
    const data::EconState* econ = nullptr;
    const data::HitDamageTables* combat = nullptr;
    int wage_percent = 100;   // a custom game's wages
    // Cart.xtx melee attack->reaction rows (the
    // 0x5D2740/0x5D6B70 rows[section][rand%n] pick). Bound but currently
    // UNCONSUMED: its only consumer was the assault kill escalation that
    // retired (retail's row consumer 0x465C20 writes stamina, which
    // the recode does not model). Kept wired for that future stamina port.
    const data::CartTable* cart = nullptr;
    // Gang armories (n gangs x kOrderArmorySlots: pistol/shotgun/tommy/
    // sedan/bomb/armour + the rifle/twins/truck/speedster rows).
    // Shooters pick the best stocked weapon; bombers consume stock.
    std::vector<std::int32_t>* armories = nullptr;
    // (1): the city+0x44 newspaper orgs (kind-139 buy bonus); optional.
    std::vector<NewspaperOrg>* newspaper_orgs = nullptr;
    // (2) (lane econ2): org `oi` still on city+0x44 -> true and its own cell +0x3E /
    // +0x3F (the 0x4D0060 ph0 dest). Unset or false: the order's target is gone.
    std::function<bool(std::size_t oi, int& col, int& row)> newspaper_org_home;
    // The current week (Recruit join stamps); optional.
    const std::uint32_t* week = nullptr;
    // Justice pipeline (crime filing + arrests); optional.
    class JusticeSystem* justice = nullptr;
    // C: the police department's squad objects (A), for 0x4E02E0's class 17 /
    // 18 arms (the squad's +0xA4 member count); optional.
    const class PoliceSquads* police_squads = nullptr;
    // Politics state (bribes/tax/elections/go-straight); optional.
    PoliticsState* politics = nullptr;
    // Mayor-org sentiment channels (Donate relief writer); optional.
    CivicSentiment* mayor = nullptr;
    // / S16: the police chief (the AI lawyer's kind-41 bribe); optional.
    PoliceChief* chief = nullptr;
    // The F.B.I. head (city+0x2A0 + 0x48) and the newspaper orgs' reporters, for the
    // 0x4DE430 cascade's F.B.I. / press arms; optional.
    PoliceChief* fbi_head = nullptr;
    const class ReporterPatrol* reporters = nullptr;
    // Business operations (SetUpBusiness executor); optional.
    IBusinessOps* biz_ops = nullptr;
    // Economy formula engine (value inputs for the 0x627F90 demand); optional.
    const class Economy* economy = nullptr;
    // Data\Constants.txt service (bribe quote bases/multipliers); optional.
    const data::GameConstants* constants = nullptr;
    // Fire/projectile system (bomb fuses, torch incendiaries, blasts).
    FireSystem* fire = nullptr;
    // Driver-based vehicle model (ai_Person_BeginTravel 0x4BFE00): far
    // travel legs stage a garage-car journey instead of walking; optional.
    class DrivingSystem* driving = nullptr;
    // 0x568CF0 replaces the whole held goal chain, including the movement leg.
    MovementSystem* boarding_movement = nullptr;
    IRng* boarding_rng = nullptr;
    // Sim event counters + "[sim]" lines (observability); optional.
    struct SimTelemetry* telemetry = nullptr;
    // Each gang's leader, entity index + 1 (0 = none): retail's class-30 command
    // object, which the enter-building collector 0x665A90 never takes as a
    // defender; optional.
    const PerGang<std::uint32_t>* gang_command = nullptr;
    // The keepers' mailboxes, for the 0x5DD420 code-11 stimulus (Extort ph1);
    // optional.
    class WitnessSystem* witness = nullptr;
    // Telegram producer sink (the retail Msg_* thunk sites live
    // in the exec bodies); optional — World wires its feed here.
    class TelegramFeed* telegrams = nullptr;
    // S23: each gang's +0x27C people up for recruitment (entity index + 1). An AI
    // gang's Recruit order appends to it (0x4CF0A0); optional.
    PerGang<std::vector<std::uint32_t>>* recruit_lists = nullptr;
    // GAPBOOK: the accepted targeted offers for 0x4D0010 (World::recruit_wage_reports_).
    PerGang<std::vector<std::uint32_t>>* recruit_wage_reports = nullptr;
    // S26: the city's reserve city+0x124; a listed man leaves it (0x4CF0A0).
    std::vector<std::uint32_t>* reserve_list = nullptr;
    // S34: the door points (0x607530, CivilianDirector::gang_door) the Collect walks to.
    const class CivilianDirector* civilians = nullptr;
    // The musters, for the shared person slot +0x68 (MeetingSystem::leave_522570).
    class MeetingSystem* meetings = nullptr;
    // 0x4C6A10 (thunk 0x403F44), is an officer watching that point
    // (World::look_police_watch_at); optional.
    std::function<bool(std::size_t, int, int, int, int)> police_watch_at;
    // (lane LAW2): 0x75F940 phase 1, the official's answer to the lawyer (entity
    // index) of a kind-41 order (World::official_bribe_answer); false = refused. The World
    // always installs it (no hookless chief arm).
    // The return is the outcome 0x75F940 phase 1 reaches: kBribeEnded (the target gone
    // or his cell outside 1..10: the done bit, nothing said), kBribeAccepted (phase 2: the order
    // holds its CrimeTime[41] wait), kBribeRefused ("%s order failed.", the done bit).
    static constexpr int kBribeEnded = 0, kBribeAccepted = 1, kBribeRefused = 2;
    std::function<int(std::size_t, const Order&)> official_bribe;
    // D: a policeman's vt+0xA8 (constable 0x51B5C0 / agent 0x429A30 through the +0x88
    // squad / detail; the squad's 0x74AB40, the detail's 0x5874F0), target then attacker (entity
    // indices): World::police_answer_assault. 0 no fight, 2 the squad turns on him. Police never
    // take goal 13. Unset (a bare OrderSystem): 0.
    std::function<int(std::size_t, std::size_t)> police_answer_assault;
    // The Die's gun destruction (0x6F84B0 0x496FF0), the entity
    // index of the man dying (World::die_weapon); optional.
    std::function<void(std::size_t)> die_weapon;
    // Lane GAPMISC: the specialists' Die, accountant 0x4C0150 (class 26) / lawyer 0x75EF50
    // (class 27), before their HoodBase_die (thunk 0x404881); the entity index (World::staff_die).
    std::function<void(std::size_t)> staff_die;
    // 0x496FF0 makes a class-16 corpse walker of the fallen lieutenant. The store
    // grows at the tick boundary (World drains the requests), the corpse's own Die follows there.
    std::function<void(std::size_t)> spawn_corpse;
    // (lane police2): the consenting squad head's 0x74A090 investigation drop
    // (lawyer index, head index; World::employ_police_drop) and the squad's +0x98 men (head index
    // -> entity index + 1, append order; World's PoliceSquads). Optional.
    std::function<void(std::size_t, std::size_t)> employ_police_drop;
    std::function<std::vector<std::uint32_t>(std::size_t)> police_squad_members;
    // 4A / the person's vt+0x14C (0x6F7360 for a hood, 0x4C8520 for a head;
    // World::look_engage); optional (fixtures without a World fall back to the 0x6F7360 gun
    // gate on the man himself).
    std::function<void(std::size_t, std::uint32_t)> person_engage;
    // vt+0x5C(sender, code) of a person (World::person_message: victim index, sender
    // index, code); optional (a fixture without a World falls back to the base arm).
    std::function<void(std::size_t, std::size_t, std::uint8_t)> person_message;
    // (lane gaps1to1 r3): a gang man's shoot-goal pick 0x6F76B0(a2) (thunk
    // 0x404EB2; World::shoot_pick_6F76B0: shooter index, target index + 1 or 0 -> index + 1 or 0)
    // and his vt+0x44 sight test (0x6F6660 / 0x4DCC10; World::street_look_valid). Optional: a rig
    // without them keeps the goal's old end on a lost target.
    std::function<std::uint32_t(std::size_t, std::uint32_t)> shoot_pick;
    std::function<bool(std::size_t, std::size_t)> shoot_sight;
    // left187: the gang's +0x1FC premises list in list order (World::ai_premises_view: the
    // 0x6E0890 column-major scan, then the installs since); optional (a rig without it walks the
    // owned premises in cell order).
    std::function<std::vector<const Cell*>(int)> premises_list;
    // 0x4C3DD0: same live posted managers as the gang list walk.
    std::function<const std::vector<std::size_t>*()> runner_cells;
    std::function<void()> runner_installed;
    // (lane teamsched): 0x495770's rows part (World::team_handback; the man, the ending
    // order) and the waiting Guard's +0x179 (World::team_poke). Optional.
    std::function<void(std::size_t, const Order&)> team_handback;
    std::function<void(std::size_t)> team_poke;
    // (round 12): the man's +0xB8 bit 0, a row man of a team's schedule
    // (World::team_row_man). Optional: unset = no man is one.
    std::function<bool(std::size_t)> team_row_man;
    // A beaten man leaves his crew and his meeting before he walks home (World::beaten_leaves). Optional.
    std::function<void(std::size_t)> beaten_leaves;
    // (lane squads r6): the person's vt+0x88 0x5DD630(r, mask, code, now)
    // from the order executors (the crime execs' code 0xA, immediate, mask 2), sender = entity
    // index (World::police_broadcast). Optional.
    std::function<void(std::size_t, int, unsigned, std::uint8_t, bool)> area_broadcast;
    // (lane gapsp3): 0x5DB940 L350's vt+0x88(5, 2, 21, 0) from the dying man, entity
    // index (World::die_stimulus_5db940). Optional.
    std::function<void(std::size_t)> die_stimulus;
    // Round 8 (FG.17): 0x6F9BA0's re-make of a boss-less kidnapped hood
    // (World::kidnap_reclass_hood); the new class (28 / 31), or 0 when he is not re-made.
    std::function<int(std::size_t)> kidnap_reclass_hood;
    // Round 21: the Export order's phase 2 on gang g's truck (store index + 1):
    // +0x54 &= ~4, 0x618C50, then 0x41FD70 on the ledger (World::export_unload_41FD70); true while
    // an item still names it.
    std::function<bool(int, std::uint32_t)> export_unload;
    // Lane trucks: the Export order's phase 1 tail on the truck (store index + 1) for the man
    // (entity index): +0x54 |= 4, then vt+0xE8 = 0x4C5940 to (col, row) (World::export_board_4C5940).
    std::function<void(std::size_t, std::uint32_t, std::uint16_t, std::uint16_t)> export_board;
    // Lane squads r10 (0x747080, the investigation squad's kind-33 tick): the squad's case (+0xC0,
    // the police docket's crime): its Pos (+0, +4) and the homes (+0x3E / +0x3F) of the persons of
    // its +0x18 / +0x1C list; false = no case (World::police_squad_case). The 0x408C33 = 0x609CF0
    // gate on a point (its own draw, World::police_site_gate). The squad's vt+0xD0 0x744FE0 over
    // its +0x98 men (World::police_squad_men_idle; the escort's station test, 0x746950 case 3).
    // Optional.
    struct PoliceCase {
        int col = 0, row = 0;
        std::vector<std::pair<int, int>> witness_homes;
    };
    std::function<bool(std::size_t, PoliceCase&)> police_case;
    std::function<bool(int, int)> police_site_gate;
    std::function<bool(std::size_t)> police_men_idle;
    // Lane squads r12: the squad's move 0x744A70 / 0x40131B on a head with a car (0x576B30's
    // +0xB8): true when the car goal was started (World::police_squad_ride_start: 0x4BFE00's gate,
    // the head's ride and each +0x98 man's goal 10). 0x746950 phases 0 / 1's men routing
    // (World::police_squad_route_men): each man holding the squad's escort copy walks to the
    // cell. Optional.
    std::function<bool(std::size_t, int, int)> police_squad_ride;
    std::function<void(std::size_t, int, int, bool)> police_squad_route_men;
    // Escort station from the owning force, and the optional goal-10 trip to it.
    std::function<bool(bool, int&, int&)> escort_station;
    std::function<bool(std::size_t, std::size_t, bool, int, int)> escort_ride;
    // Lane squads r15 (the escort car): 0x746950 phase 0's car (@0x7469C7:
    // the squad's +0xB8, else 0x5737D0 = a new car at the station point, 0x617010 to the captive's
    // point): true when a car drives to (col, row) for the squad head (World::
    // police_escort_car_send); false = no car (the squad's walk to the station, case 1's else arm).
    // The car's arrival is code 6 to the squad (0x745E70 case 6: the goal-32 phase := 2), polled
    // once per update (World::police_escort_car_arrived). The captive's own car word := the car
    // (0x746950 case 2 @0x746E6C-@0x746E8E, classes 28 / 31: +0x154; World::police_escort_car_seat).
    // Optional.
    std::function<bool(std::size_t, int, int)> police_escort_car_send;
    std::function<bool(std::size_t)> police_escort_car_arrived;
    std::function<void(std::size_t, std::size_t)> police_escort_car_seat;
    // Lane squads r17 (the F.B.I. twin): 0x583DC0 phase 0 @0x583E37-@0x583E4F / case 1 /
    // case 2 is 0x746950's with the detail's own car (+0xB4, this[45], made with the detail by
    // 0x4F6ED0 at the F.B.I. station point; the recode's: the raid squad's car, kept per
    // officer, World::fbi_detail_car1_). Same three calls for a kOrderFbiDetail order. Optional.
    std::function<bool(std::size_t, int, int)> fbi_escort_car_send;
    std::function<bool(std::size_t)> fbi_escort_car_arrived;
    std::function<void(std::size_t, std::size_t)> fbi_escort_car_seat;
};

// Live abduction record (the city+0x2A8 escort-controller list the kidnap
// exec and the police arrest escorts share — 12 §kidnap ph1). The
// player's prisoner-choice layer rides the record — a HUMAN-gang
// captive holds for the chosen action; AI captors keep the earlier
// auto-interrogate. Serialized in GOCS v22 (pre-v22 loads hold pending).
enum : std::uint8_t {
    kPrisonerHold = 0, kPrisonerInterrogate = 1, kPrisonerAssault = 2,
    kPrisonerKill = 3, kPrisonerRelease = 4,
};
// The event book's type-2 node (0x4386E0, a4 = 0): the human gang's man
// saw this rival there. Emptied with the rest of the log (0x437D70). GOCS v58.
struct SeenRival {
    std::uint32_t looker_index1 = 0;
    std::uint32_t seen_index1 = 0;
    std::uint16_t col = 0, row = 0;
    // The order copy of 0x4C9A60 case 20 (0x4386E0's a4). GOCS v59.
    bool has_order = false;
    OrderKind kind = OrderKind::Stand;
    std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;
    std::uint32_t target_index1 = 0;
    std::int32_t money = 0;
};
// The event book's type-1 node (0x438480 / 0x438580): a dead or deserting man's
// id and his cell at the log (node +13 / +14), -1 / -1 for the masked cell. Appended in log
// order, no dedupe; emptied at Begin with the rest of the log (0x437D70). GOCS v151.
struct DeadLogNode {
    std::uint32_t index1 = 0;
    std::int16_t col = -1, row = -1;
    // The human gangs (bit g) that do not know the building he died in: their report
    // shows no place. With one human the place itself is blanked, as retail books it.
    std::uint8_t hidden = 0;
};
// One order just ended (0x4C5D70), for the world's stimulus 20. Transient.
struct EndedOrder {
    std::uint32_t entity_index = 0;
    OrderKind kind = OrderKind::Stand;
    std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;
    std::uint32_t target_index1 = 0;
    std::int32_t money = 0;
    bool carried_out = false;   // It neither failed nor was refused
};
struct Abduction {
    std::uint32_t captor_index1 = 0;
    std::uint32_t captive_index1 = 0;
    // the queued choice. actions apply at once, so nothing reads
    // this; it stays for the v22 save bytes.
    std::uint8_t action = kPrisonerHold;
    std::uint16_t weeks_held = 0;          // rollovers survived in custody
    // (0x4D45B0 ph6): custody REGISTERED at the hideout — the retail
    // order completes there (the gang+0x17C prisoner record, ctor
    // sub_402635) and the captive stays held until the prisoner-choice
    // layer resolves it. Pre-custody entries (the grab/drag legs) still
    // ride the captor's live Kidnap order. Serialized in GOCS v27
    // (pre-v27 files can only carry pre-custody entries — the old model
    // released at completion — so held=false is exact for legacy loads).
    bool held = false;
    // The 0x5C record's report state. GOCS v58.
    std::uint8_t status = 0;   // +85: 0 held, 1 released, 2 killed (0x4AE3A0)
    bool talked = false;       // +8: set by 0x4A7A10's success, 743 reads it
    // +0x58, the weekly test latch (0x4A7A10 f.56-f.76; cleared by 0x4A79C0 f.25).
    // Not saved: retail's record save / load omit it, a loaded record is ctor-built clear.
    bool checked_this_week = false;
    std::int32_t progress = 0;  // +76: the beating, 16 kills (0x4A7D00)
    bool read = false;         // 743 has opened the card (+18112[i] != 0)
    int read_cursor = 0;       // the card's entry, 226 / 227 (+18116[i])
    // +0xC persons and +0x2C cells, in that order on the card (0x4AFAD0): the subset
    // drawn at capture (0x4A6C60, draw_prisoner_told). 0x4A7A10 reveals exactly these.
    std::vector<std::uint32_t> told_persons;              // index + 1
    std::vector<std::pair<std::uint16_t, std::uint16_t>> told_cells;
};

class OrderSystem {
    bool fix_original_bugs_ = false;
public:
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    bool fix_original_bugs() const { return fix_original_bugs_; }
    // Rebuild per-entity queues. `preserve` keeps existing queues + anchors
    // for entities that already had slots (mid-game roster growth): only
    // the movement-leg state resets (executors re-issue their legs).
    // preserve=false drops everything (fresh scenario load).
    void bind(EntityStore& entities, bool preserve = false);
    // The book grows over persons appended since the last bind /
    // extend (a mid-week spawn or hire). Every existing slot is left as it is:
    // bind(preserve) reset every executor's movement leg (they re-issued their
    // walks on the next tick) and re-anchored every report shadow.
    void extend(EntityStore& entities);
    // World context for economy-touching executors (extort/collect).
    void set_world(const OrderWorldContext& ctx) {
        world_ = ctx;
        world_owner_ = this;   // See live_store()
    }
    // Crime.xtx (the per-kind order times, game+0x16F8 + 32*kind): the
    // executors' Crime-table waits. Survives set_world refreshes.
    void set_crime_table(const data::CrimeTable* t) { crime_table_ = t; }
    // S32: whether this tick is a person update (the World's heavy phase,
    // city+0x86F8, the tick its movement steps on). Person_Tick 0x4C3DD0 runs the order
    // exec and the goal runner 0x6F22D0 in the same vt+0x4C call, so the execs step on
    // that tick. Transient: the World sets it every tick from its saved alternator.
    void set_person_update(bool v) { person_update_ = v; }

    // Appending is silent. Only an actual hold (0x4DC130) reports Waiting.
    void assign(std::size_t entity_index, const Order& o);
    // gapai: 0x49C1A0's per-man step: no current order (+0x54) -> a new kind-4 one (Order_ctor
    // 0x568670, type byte +0x10 = 4); then the Stop goal 0x565C30(0, ticks) at the head of his
    // goal list (Slot::lead_stop).
    void push_lead_stop(std::size_t entity_index, std::uint16_t ticks, bool meeting = false);
    // Lane squads r4: 0x7496F0 case 0x1E on a challenged gang command: 0x403BF2, his
    // current order's kind byte +0x10 := 0 (its position words kept), 0x407FD1 (the goals
    // rebuilt) and 0x40124E(0, ticks), a Stop at the head of his goal list. No current order:
    // a kind-4 one (as push_lead_stop).
    void command_hold(std::size_t entity_index, std::uint16_t ticks);
    // P6 (teamsched round 9): 0x4C3DD0 case 1's walk on one man to the
    // ring spot (col, row, sub). The leader (@0x4C4DC6-@0x4C4E37): a new 0x70 order (0x408003)
    // at +0x54, kind byte 0, +0x0C |= 0x20 | 0x80 | 0x10, then 0x568870's walk (kOrderMeetWalk);
    // his pending +0x88 is not touched. A +0x114 man (@0x4C4E6E-@0x4C4EF2): his current order
    // when he has one (else a new 0x70) - goals cleared, Stop(1, 0), the place, kind byte 0,
    // `|= 0x10`, the walk (kOrderMeetStop | kOrderMeetWalk); the phase bits and the other flags
    // stay as they were, and his pending +0x88 is kept. The goal scratch resets (0x5631B0).
    void meeting_walk_4C3DD0(std::size_t entity_index, bool leader, int col, int row, int sub_x,
                             int sub_y, MovementSystem& movement);
    // (teamsched round 10): 0x4C3DD0 case 2 (@0x4C4F7D-@0x4C4FE0, after
    // the check-in) and case 3 (@0x4C4FF2-@0x4C5043), both on a man with no +0x54: a new 0x70
    // order (0x408003) at +0x54, kind byte 4, 0x401B5E(0) = 0x568870 case 4: Stop(1, 0) (the
    // wait byte; kOrderMeetStop here); his pending +0x88 and his +0x114 untouched. Then vt+0xC8 =
    // 0x4D7B90 (classes 28 and 31: .rdata 0x77F028 / 0x77E910): each +0x114 man not dead gets
    // the order copied over his +0x54 (0x568CF0, the goals too; a new 0x70 when he has none),
    // his pending kept. `men1` are those men (index + 1), the caller's +0x114 walk.
    // Round 16: the draws of the vt+0x80 calls - each man's (0x4D7B90 loop, @0x4D7C20) in list
    // order, then the arrival's (@0x4C4FDA / @0x4C503D): one rand(0x296) each (0x5D7110 L86).
    void meeting_stand_4C3DD0(std::size_t entity_index, const std::vector<std::uint32_t>& men1,
                              MovementSystem& movement, IRng& rng);
    // Teamsched round 10: 0x522EA0's finish on the host (@0x522FCB-@0x522FEE): his +0x54 freed
    // and +0x54 := 0, then `host+0x88 = meeting+0x6C` (0x407BE4 = 0x569660, the list assignment:
    // the old +0x88 nodes are freed first). Nothing is reported. The caller hands the
    // meeting's list over after this (the recode's release_kept).
    void meeting_finish_522EA0(std::size_t host_index, MovementSystem* movement);
    // The orders waiting behind the one he is on, dropped.
    void drop_pending(std::size_t entity_index);
    // Teamsched round 10: 0x4C3DD0 (@0x4C3EF6-@0x4C3FA2), a man in mode 3 WITH a +0x54
    // whose +0x68 meeting is done (+0x1C): every +0x88 record moved to +0x140 with |= 0x40 (not
    // kept: REDUCTION), his current record re-made in place as kind 16 to 0x6E1350's spot (the
    // goals freed). The caller clears his mode and +0x68.
    void meeting_exit_4C3DD0(std::size_t entity_index, const Entity& man,
                             MovementSystem& movement);
    std::uint16_t lead_stop(std::size_t entity_index) const {
        const Slot* s = slot_for(entity_index);
        return s ? s->lead_stop : 0;
    }
    void set_lead_stop(std::size_t entity_index, std::uint16_t ticks) {   // GOCS v207 load
        if (Slot* s = slot_for(entity_index)) s->lead_stop = ticks;
    }
    // (lane choices): the order ctor 0x566900's serial (
    // `*(_WORD *)this = word_79D59C++`, word +2 := the same) for an order that has none yet;
    // a copy keeps it (0x567220). Called where an order is first queued (assign) or booked.
    void stamp_serial(Order& o) {
        if (o.serial == 0) {
            o.serial = next_serial_;
            next_serial_ = static_cast<std::uint16_t>(next_serial_ + 1);
            if (o.serial == 0) {   // retail's u16 wraps through 0 too; 0 is the recode's
                o.serial = next_serial_;   // "unstamped", so the wrap skips it
                next_serial_ = static_cast<std::uint16_t>(next_serial_ + 1);
            }
        }
    }
    std::uint16_t next_serial() const { return next_serial_; }
    void set_next_serial(std::uint16_t v) { next_serial_ = v; }
    // Drop all of an entity's orders (player "stop" command, the weekly
    // recall). The man also leaves his squad, and a leader's men
    // are freed and lose their copies of his order. (retired D11's
    // refund: an Export carries no cases; its truck's item stays on the ledger, 0x4CB340.)
    void clear(std::size_t entity_index);
    // The current order deleted outright (0x496310 fL615-fL621 deletes the waiting
    // Guard; no 0x4C5D70), the next pending one current.
    void drop_current(std::size_t entity_index);
    // Lane squads r8: the current tick's fast-forward scale (city+0x16D8), for the look pass.
    int tick_scale() const { return tick_scale_; }
    // 0x4C8BB0's write of the order's +8 (see Order::timer) for `k`.
    std::int16_t hand_timer(OrderKind k) const;
    // 0x6E1350, the spot a released gangster walks home to (gang_base_spot).
    bool gang_base_of(const Entity& man, int& col, int& row, Order* point = nullptr) const;
    // 0x495C00's relink of a group's non-head man (D4's both-way unlink).
    void leave_squads(std::size_t entity_index, EntityStore& entities) {
        dissolve_squad_links(entity_index, entities);
    }
    // The F.B.I. custody walk's goal delete (0x4F4340): the current order
    // only - no pop, no Export refund, no squad dissolve; the executor scratch resets.
    void delete_current(std::size_t entity_index);
    void inherit_police_orders(std::size_t fallen, std::size_t heir);
    // A set-down mid-order (0x5D1E50 vt+4): the order stays, the walk leg re-plans.
    void reset_leg(std::size_t entity_index);
    // Lane squads: 0x568F20 (thunk 0x404A5C) under a new current order. The current order (if
    // any) loses its goals and goes to the FRONT of the pending queue (the queue is kept), with
    // its +0x0C word first rewritten by `rule`; `o` becomes current. Rules:
    //   AsIs       0x516770 (the man's shoot goal, vt+0xFC): pushed as it stands;
    //   PhaseClear 0x7496F0's escort arm (`&= 0xFFFF83FF`, then 0x404A5C);
    //   Squad      0x74A360 (0x74A4C0's suspend, class 18): kinds 0/3/0xC/0xE/0x10/0x15/0x1A/
    //              0x1D/0x22/0x23 phase 0; 1/0x1E done bit and phase 0; 0x20 / 0x21 in phase 0 or
    //              2 as they stand, phase 3 -> 0 (0x20) / 2 (0x21), any other phase 0; others as is;
    //   Detail     0x5871C0 (0x587310's suspend, class 20): the same, except kind 1 keeps its
    //              done bit (phase 0 only) and 0x1E is pushed as it stands.
    // A current order that is a police squad copy (kOrderSquadCopy) is overwritten, not pushed
    // (0x747F90 copies over the man's +0x54 record). The executor scratch resets.
    enum class SuspendRule : std::uint8_t { AsIs, PhaseClear, Squad, Detail };
    void suspend_install(std::size_t entity_index, const Order& o, SuspendRule rule);
    // Refresh goal 3 when installed, even if the target drops out
    // before the holder's next update.
    void refresh_installed_shoot(std::size_t i, MovementSystem& movement,
                                 EntityStore& entities, IRng& rng);
    // Lane squads: a police man's squad copy (kOrderSquadCopy) goes and his own order resumes
    // (the copy was over it). No-op when his current order is not a copy.
    void drop_police_squad_copy(std::size_t entity_index);
    // 0x747F90 (squad vt+0xC8): hand off the head's route to his
    // post or the men of his escort. 0x565F00 rolls the copied goals.
    void police_post_hand_off(std::size_t head, const Order& o, bool walk,
                              MovementSystem& movement, EntityStore& entities, IRng& rng,
                              const std::vector<std::uint32_t>* escort = nullptr);
    // 0x516A70: install the new target on goal 3 itself.
    void police_shoot_target(std::size_t index, std::uint32_t target1, bool shift,
                             MovementSystem& movement, EntityStore& entities);
    // A person's Die (vt+0x30) ran outside the order
    // system - the street bomb 0x722610 (@L53) or a set-on-fire 0x5DC080 with no door
    // (@L91) in the fire tick. For a class-28 / 31 head it runs the team arm of his
    // vt+0x30 (0x4C7700 / 0x496FF0 -> 0x4C8450, hand_over_team); anyone else is a no-op.
    void head_fell(std::size_t dead_index, EntityStore& entities) {
        (void)hand_over_team(dead_index, entities, nullptr);
    }
    // (0x5DB940 / 0x6D9C20 / 0x496FF0 / 0x6F84B0 / 0x4C7700, vt+0x30 per class): the one Die
    // every death site calls (the strike 0x4E0288, the shot 0x6F2BF6 / 0x517328, the entry fight
    // 0x665A90 L698 / L917, the burning run's end, the no-door ignition, the street bomb's walk).
    // From life state 0 or burning (not custody) it counts the kill (the recode-only counter) and
    // then, by class:
    //   30 gang command  (0x6D9C20): the type-6 record unless burning, Msg_Dead, dead at once - no fall;
    //   31 lieutenant    (0x496FF0): the team arm, a class-16 corpse walker that falls in his place
    //                    (World::spawn_corpse, queued to the tick boundary), Msg_Dead, the gun;
    //   28 / 29 hood     (0x4C7700 / 0x6F84B0): the team arm (a head), the gun, then the fall;
    //   all others       (0x5DB940): the fall (person_die_drift), booked at its end (fall_ended).
    // `walk_dx/dy` is the Walk goal's step (the fall's direction), both 0 = none. No killer is
    // credited here. Returns false when the gate refused him.
    // heir_out / promoted_out (optional) receive hand_over_team's result for a head.
    bool die(std::size_t dead_index, EntityStore& entities, IRng& rng, int walk_dx = 0,
             int walk_dy = 0, std::size_t* heir_out = nullptr, bool* promoted_out = nullptr,
             bool has_walk = false);
    // The bookkeeping at the end of a fall (0x5D2740 case 4, the
    // hood's 0x6F22D0 case 4): Msg_Dead (the 0x5D2740 family only for
    // class 26..31, the hood's for any; never gang 15 = -1) and, off the animSet-12 arm, the
    // type-6 record 0x43AB60(this, 2). The police / F.B.I. (classes 17..20) book nothing.
    void fall_ended(const EntityStore& entities, std::size_t dead_index, bool arm12);
    // Msg_Dead 0x480530 is posted by the producer, after retail's gates: gang != 15 and,
    // for 0x5D2740's two sites (`class_gate`), 0x712D30 = class 26..31. 0x6F22D0, 0x496FF0 and
    // 0x6D9C20 test the gang only. The receiving inbox is the dead man's own gang's.
    void send_msg_dead(const Entity& e, std::uint32_t index1, bool class_gate);    // The person is on this week's type-6 death book (0x43AB60's walk).
    bool death_booked(std::uint32_t index1) const;
    // (core/sim/street_look.cpp): the AI's own order writes.
    // set_order = Person_SetOrder 0x4C8A70 (the current order is replaced,
    // the pending book kept, the executor's leg state reset); engage = the
    // 0x6F7360 reactive Shoot push (a host order preempts the current one,
    // which resumes when the shot ends — OrderQueue::preempt).
    void set_order(std::size_t entity_index, const Order& o);
    void push_goal_host(std::size_t entity_index, const Order& o);
    void engage(std::size_t entity_index, std::uint32_t target_index1,
                std::uint32_t target_id);
    // The watch window's strip 102 / 103 (entity sub-commands 14 /
    // 15 through 0x487EF0). Player verbs only - no AI
    // or scheduler path calls them.
    // 0x4DBF10 "Cancel Order": a man who is neither arrested nor dead, with
    // a current order that is not ReturnToBase (kind 0x10), drops it and
    // takes his next order. False = refused / nothing to cancel.
    bool cancel_current(std::size_t entity_index);
    // 0x4DC130 "Wait": a man who is neither arrested nor dead and is not
    // already holding gets a GuardPosition hold at his cell over his current
    // order (which resumes after the hold), with the "I'm waiting to do the
    // %s order." telegram (0x481480) naming the order he held (0 = none);
    // no telegram for a policeman (gang 15). False = refused / holding.
    bool wait_hold(std::size_t entity_index);
    // 0x4DC2E0 "Continue": on a current GuardPosition hold, the done bit
    // (+12 |= 1); execute_guard ends the hold at its next step. False = no
    // hold.
    bool release_hold(std::size_t entity_index);
    const OrderQueue* queue(std::size_t entity_index) const;
    // At a Walk pop the active order has at most two parents. The first is
    // the exposed goal, the second the enclosing pursuit (zero = none).
    std::array<std::uint8_t, 2> walk_parents(std::size_t entity_index) const;
    // Lane squads r8: the current / first pending order, for the squad tick's own writes.
    Order* current_mutable(std::size_t entity_index);
    Order* pending_front_mutable(std::size_t entity_index);
    // checks14 (GOCS v223, test view): the slot's open generation latches, bit 0 the squad
    // dispatch (generation != squad_gen), bit 1 the "about to start" report (!= gen_shadow),
    // bit 2 a gave-up chase still to complete; -1 = no slot.
    int debug_open_latches(std::size_t entity_index) const;
    // Goal 13 runs whenever the Cart and hit tables are both loaded.
    // set_close_combat(false) is the tests' way back to the one-roll execute_assault
    // and Kidnap grab, which a world with no tables still runs (lists the
    // tests). A save loaded mid-fight finishes its fights whatever this says.
    void set_close_combat(bool on) { close_combat_ = on; }
    bool close_combat() const { return close_combat_; }
    bool in_close_combat(std::size_t entity_index) const;   // vt+0xB0 0x5DE500
    bool bout_holds_orders(std::size_t entity_index) const;
    // (0x5C8F80 @0x5CA2A8-0x5CA2E2, the guard hand D[11] on a kind-4 Stand order):
    // the hand needs a Stop on top of the goal stack. True while the man's close-combat goal 13
    // (or the walk pushed over it) is on top, i.e. a bout is on and not in the get-up phase
    // (0x5DE580's get-up pushes a type-1 Stop, so the hand shows there).
    bool bout_covers_stop(std::size_t entity_index) const;
    // True for one update after a flee ended on a resumed Stand: 0x5DBF30 emptied the goal
    // stack (@0x5DBF8D), goal 5's pop leaves it empty and 0x6F22D0 re-parks him (a Stop,
    // @0x6F6236) only at his next update.
    bool stand_hand_gap(std::size_t entity_index) const {
        const Slot* s = slot_for(entity_index);
        return s && s->restop_gap;
    }
    // The weekly person reset 0x460300 deletes the person's order (@0x46038E),
    // and goal 13 sits on that order's goal stack (order +0x54, read by vt+0xB0
    // 0x5DE500): his fight ends with it, with no notify. He stands (action 2,
    // the row for his set, frame 0). The opponent's next mirror check finds no
    // goal 13 and re-targets or pops (order_bout.cpp). False when he was not fighting.
    bool end_bout_at_reset(std::size_t entity_index, MovementSystem& movement);
    const std::vector<BoutRecord>& bouts() const { return bouts_; }
    // Tests and QA views only: put tt and def in contact in goal 13 with tt
    // to pick next and def's state word as given (its outcome and stamina bits).
    // The kick and the coup need an opponent who is down or on his knees at a pick,
    // which a walk-on-top always prevents in play.
    void debug_stage_bout(std::size_t att, std::size_t def, std::uint32_t def_word,
                          MovementSystem& movement, IRng& rng);
    // Tests only (pins): push a lone goal-13 record on i (phase 7, no opponent) with the
    // given state word, and run one goal-13 update of i.
    void debug_stage_lone_bout(std::size_t i, std::uint32_t word, MovementSystem& movement,
                               IRng& rng);
    void debug_bout_update(std::size_t i, MovementSystem& movement, IRng& rng) {
        bout_update(i, movement, rng);
    }
    void debug_beaten_react(std::size_t i, MovementSystem& movement, IRng& rng) {
        bout_beaten_react(i, movement, rng);
    }
    // Tests only (carry r14): 0x466240 on i with his opponent's word set to `opp_word` first (a downed
    // opponent's outcome 2 reaches arm 2), and the goal-13 pop (bout_pop) on i.
    bool debug_bout_sidestep(std::size_t i, std::uint32_t opp_word, MovementSystem& movement, IRng& rng) {
        BoutRecord* r = bout_of(i);
        if (!r || r->opp1 == 0 || !bout_of(r->opp1 - 1) || i >= world_.store->all().size()) return false;
        bout_of(r->opp1 - 1)->word = opp_word;
        bout_sidestep(*r, world_.store->all_mutable()[i], movement, rng);
        return true;
    }
    void debug_bout_pop(std::size_t i, MovementSystem& movement, IRng& rng) { bout_pop(i, movement, rng); }
    void debug_bout_notify19(std::size_t i, MovementSystem& movement, IRng& rng) { bout_notify19(i, movement, rng); }
    // Tests only (carry r5, 4a): SetPhase(from -> to) on i's slot, with i's own weapon.
    bool debug_shoot_set_phase(std::size_t i, int from, int to, Entity& e,
                               const MovementSystem& movement) {
        Slot* s = slot_for(i);
        if (!s) return false;
        goal_phase(*s);
        shoot_set_phase(*s, e, from, to, shooter_kit(e).weapon, movement);
        return true;
    }
    // Tests only (carry r6, 4f): the goal's phase byte of i's current order.
    int debug_goal_phase(std::size_t i) {
        Slot* s = slot_for(i);
        return s ? goal_phase(*s) : -1;
    }
    int debug_shoot_fire_count(std::size_t i) const {
        const Slot* s = slot_for(i);
        return s ? s->fire_cooldown : -1;
    }
    // The executor scratch for the police-standing probe.
    bool leg_active_of(std::size_t entity_index) const;
    // (teamsched round 11): the slot's live gather state, for the pins.
    struct GatherView {
        std::uint8_t gate_state = 0;
        bool copy_walk = false;
        std::uint16_t copy_col = 0xFFFF, copy_row = 0xFFFF;
        std::uint32_t copy_target1 = 0;   // round 12: a copied pursuit goal's target
        bool gather_stop = false;
        std::uint16_t gather_col = 0xFFFF, gather_row = 0xFFFF;
    };
    GatherView gather_view(std::size_t entity_index) const;
    // (0x4C3DD0 0x4BF5D0): the walk a driver gets when his ride ends,
    // from where he was set down to the trip's destination; it becomes the slot's live leg so the
    // executor's drive decision (0x4BFE00) is not consulted for it. No-op without a live order, with
    // a leg in flight, or for the Extort exception (see the definition).
    void adopt_post_ride_walk(std::size_t entity_index, std::uint16_t dest_col,
                              std::uint16_t dest_row, MovementSystem& movement,
                              EntityStore& entities, IRng* rng = nullptr);
    int exec_phase_of(std::size_t entity_index) const;
    std::size_t active_orders() const;

    // One sim tick: progress current orders through the movement system.
    // tick_scale = the fast-forward tickScale (city+0x16D8): combat cadence
    // counters follow the anim cycle, which advances by tickScale per tick.
    void tick(MovementSystem& movement, EntityStore& entities, IRng& rng,
              int tick_scale = 1);
    // S1: one slot's executor step, the body of tick()'s slot pass (the pass is
    // `for slot: step_slot`, order unchanged; retail runs it inside the man's own vt+0x4C).
    void step_slot(std::size_t slot_i, MovementSystem& movement, EntityStore& entities, IRng& rng);
    // (round 12): the person tick 0x4C3DD0's idle arm for a class 28 / 31 man
    // with no order (see the body).
    void idle_home_4c3dd0(std::size_t slot_i, MovementSystem& movement, EntityStore& entities, IRng& rng);
    // S2: tick() split: the frame work, then (per man, in his own update) his slot.
    void tick_prelude(MovementSystem& movement, EntityStore& entities, IRng& rng, int tick_scale = 1);
    void step_person(std::size_t entity_index, MovementSystem& movement, EntityStore& entities, IRng& rng);

    // The head of the F.B.I. detail's weekly 0x580360
    //Run by the F.B.I. weekly 0x4F4340 over its details before its custody
    // walk: every live F.B.I.-detail ArrestEscort (kOrderFbiDetail) still holding its captive
    // delivers him. The World calls it at the head of the weekly justice pass.
    void fbi_detail_weekly(MovementSystem& movement, EntityStore& entities);
    // C5: the police squads' delivery, 0x7425E0 @0x74260B-@0x74278B (see the .cpp).
    void police_squad_weekly(MovementSystem& movement, EntityStore& entities);
    // Lane gapmisc r10: the squad's order-book weekly, 0x7425E0 @L267-@L279 / @L338 and the five
    // 0x74AF90 calls at the end of 0x56D5E0 (see the .cpp). Collapse: a queued order brings back
    // the oldest one. Restart: the kept squad's phase and goals cleared (the done bit too for the
    // guard, kind 1). Drop escort: 0x74AF90's second arm.
    bool police_squad_collapse(std::size_t head, MovementSystem& movement);
    void police_squad_restart(std::size_t head, MovementSystem& movement);
    void police_squad_drop_escort(std::size_t head, MovementSystem& movement);

    // The second crew loop of the class 28 / 31 submit (0x4D9FB0 /
    // 0x49A530 LABEL_102, @0x4DA727-@0x4DA81E): each man of the captive's +0x114 list the
    // World has just held (Entity::arrested, his escort_officer unset) loses his order and
    // goals (0x5631B0), is taken by the escorting officer (`officer`, the recode's detail)
    // and walks to the detail's spot (0x564060 to 0x60BAB0 of the detail's group) over a
    // 12000-tick goal 12 on the detail (0x565790). Returns how many men it took.
    int hold_detail_crew(std::size_t officer, std::uint32_t head_index1,
                         MovementSystem& movement, EntityStore& entities, IRng& rng,
                         std::uint32_t record1 = 0);

    // Order feedback (refusal reasons / Msg_OrderFailed) accumulated since
    // the last drain — the UI/audio layer consumes and clears per frame.
    const std::vector<OrderFeedback>& feedback() const { return feedback_; }
    void clear_feedback() { feedback_.clear(); }

    // ---- order-bark audio lane -------------------
    // Audio-side copies of the feedback rows, ACCUMULATED across sim ticks
    // (a frame can run several ticks at fast speed / low fps; the per-tick
    // self-drain above would drop earlier ticks' refusals before the frame
    // consumer sees them) and drained by the SoundEventService each frame.
    // Transient, never serialized, bounded (64 rows; live sessions drain
    // every frame, headless hosts without a service just stop appending).
    std::vector<OrderFeedback> take_audio_feedback() {
        std::vector<OrderFeedback> out;
        out.swap(audio_feedback_);
        return out;
    }
    // The collect sweep's exchange outcome — ONE per sweep
    // (0x4CD730 voices a single line after its one-pass serve @0x4CDD07:
    // rand+52 OkWeak, rand+56 NotPaying when any till came up short),
    // voiced at the first counter served. Same transient consumer-drained
    // contract as take_audio_feedback().
    struct ExchangeOutcome {
        std::uint32_t entity_index = 0;
        OrderKind kind = OrderKind::Stand;
        bool refused = false;
        std::uint16_t fc = 0, fr = 0;   // the counter (master) cell
    };
    std::vector<ExchangeOutcome> take_exchanges() {
        std::vector<ExchangeOutcome> out;
        out.swap(exchanges_);
        return out;
    }
    // The released-shot feed (core/combat ShotRelease) — one row per
    // release_shot, the same transient consumer-drained contract (bounded
    // at 256 rows).
    std::vector<ShotRelease> take_released_shots() {
        std::vector<ShotRelease> out;
        out.swap(released_shots_);
        return out;
    }
    // The live bullet-impact puffs (0x6201F0,
    // the city effect list +0x164) — each lives 32 ticks; presentation
    // reads them, nothing in the sim does. Transient (never serialized).
    const std::vector<ImpactPuff>& impact_puffs() const { return impact_puffs_; }
    // 0x5DBF30 vt+0xF8 — `victim` flees from
    // `threat` (entity indices): not already running, not inside a
    // building, not already on the flee goal. False when it did not start.
    // Carry r12: the goal is retail's straight run (0x5D2740 case 5), no GoTo
    // under him; `rng` draws the start's vt+0x80 (0x5D7110 L86) when given.
    bool start_flee(std::size_t victim, std::size_t threat, EntityStore& entities,
                    MovementSystem& movement, IRng* rng = nullptr);

    // The Sound_PlayCombatOneShot 0x6ABCA0 feed (thunk 0x40577C)
    // — one cue per retail call: cat 3 at the 0x4DFCB0 grab, cat 6 at the
    // 0x4E0220 strike (+ its local-gang NoPlease bark), cats 3 / 4 / 5 from
    // the 0x6725A0 fight emitters. Same transient consumer-drained contract
    // as take_released_shots() (bounded at 256 rows).
    struct CombatSoundCue {
        std::uint8_t category = 0;        // 0x6ABCA0 a4
        // > 0x10 = a 0x6A89D0 anim-event row, not 0x6ABCA0:
        // kAnimStrike by the actor's anim set, kAnimThrow 48.
        static constexpr std::uint8_t kAnimStrike = 0x11, kAnimThrow = 0x12;
        static constexpr std::uint8_t kAnimCamera = 0x13;   // 0x19's row 62, ++ +123
        // goal 13's rows of 0x6A89D0: action 0xC kick, action 0xE coup.
        static constexpr std::uint8_t kAnimKick = 0x14, kAnimCoup = 0x15;
        // d.6: one 0x6AC6D0 pass of the hood arm (0x6F22D0 f.4002-f.4003,
        // @0x6F602D-@0x6F604E: ++person +0xC5), every update it passes; the row is
        // picked by 0x6A89D0 when the slot asks (game/sound_events.cpp).
        static constexpr std::uint8_t kAnimEvent = 0x16;
        std::uint8_t anim_set = 0;        // the actor's +0x58 at the event
        std::uint8_t action = 0;          // the actor's +0x11 at the event
        bool bark = false;                // 0x4E0220: + rand%3+45 (local gang)
        std::int8_t gang = -1;            // the actor's gang (bark gate)
        std::uint32_t actor_index1 = 0;   // 0 = an emitter (no actor)
        std::uint16_t col = 0, row = 0;   // world point (96*col + sub)
        std::int8_t sub_x = 48, sub_y = 48;
    };
    std::vector<CombatSoundCue> take_combat_cues() {
        std::vector<CombatSoundCue> out;
        out.swap(combat_cues_);
        return out;
    }
    // The Employ Police order's 0x401F32 barks at the
    // lawyer, pushed only for a lawyer of the human gang (+0x74 == city+0x210): the consent
    // accepted 13, refused 13 with 66 in the second slot (0x75E0E0), the enlist 49 + rand() % 3
    // (0x75FFF0 ph1; the CRT rand, which the consumer rolls). Same transient consumer-drained
    // contract as take_combat_cues() (bounded at 64 rows, never serialized).
    // The Audit's 0x401F32(x, y, 14, +0x28 & 1) at the accountant (0x4C0780
    // ph2) rides the same row (first 14, kind 0).
    struct EmployPoliceBark {
        std::uint32_t entity_index = 0;   // the lawyer
        std::uint8_t first = 0;           // 13, or 49 (the enlist base)
        std::uint8_t second = 0;          // 66 for the refusal, else 0
        // The kind-41 bribe's answer barks (0x75F940 @0x75FBB6-@0x75FC23 accept,
        // @0x75FA90-@0x75FB93 refuse): 0x401F32(13, lawyer +0x28 & 1, id2, target +0x28 & 1)
        // with id2 = (CRT rand() & 2) == 0 ? 65 : 70 (kind 1) or 49 + CRT rand() % 3 (kind 2),
        // rolled by the consumer. `target1` is the official's entity index + 1 (0 = the mayor /
        // chief, whose voice is `target_female`).
        // 3: the throw hold's bark, 2 + (CRT rand() & 1), rolled by the consumer.
        // 4 (teamsched r15): the Donate exec's 0x401F32(x, y, 19, man +0x28 & 1, 63, target +0x28
        // & 1) (0x4CE040 ph3); `target1` = the order's target entity index + 1 (0 = none: male).
        std::uint8_t kind = 0;            // 0 employ police, 1 bribe accepted, 2 bribe refused
        std::uint32_t target1 = 0;
        bool target_female = false;
    };
    // The answer's barks, pushed for the human gang's lawyer only (city+0x210 == +0x74).
    void push_bribe_bark(std::size_t lawyer, bool accepted, std::uint32_t target1,
                         bool target_female);
    std::vector<EmployPoliceBark> take_employ_police_barks() {
        std::vector<EmployPoliceBark> out;
        out.swap(employ_police_barks_);
        return out;
    }
    // The 0x672540 emitter list (city+0x184), stepped by tick(); transient.
    std::size_t fight_emitter_count() const { return fight_emitters_.size(); }
    void debug_step_fight_emitters() { step_fight_emitters(); }   // tests
    // / test hooks.
    bool debug_strike_gate(std::size_t perp_index, const Order& o, bool bomb,
                           EntityStore& entities, IRng& rng) {
        return strike_gate(perp_index, entities.all()[perp_index], o, bomb, entities, rng);
    }
    int debug_kill_search_ask(const Entity& e, int col, int row, const Entity& man,
                              const EntityStore& entities) const {
        return kill_search_ask(e, col, row, man, entities);
    }
    // Lane gapsquad test hook: the gangster's vt+0xC4 0x4E1D30 against `target`.
    bool debug_squad_strong_c4(std::size_t leader, std::size_t target,
                               const EntityStore& entities) const {
        return squad_strong_c4(entities.all()[leader], entities.all()[target], entities.all());
    }
    void add_fight_emitter(int count, std::uint16_t col, std::uint16_t row,
                           std::int8_t sub_x, std::int8_t sub_y);

    // The week's order-result log (order_results.h; the type-0
    // / type-7 nodes 0x437DC0 appends via 0x6D9CA0). World empties it at
    // Begin (clear_week_event_log, 0x5FDDB0) and saves it
    // (GOCS v45).
    const std::vector<OrderResult>& result_log() const { return result_log_; }
    void clear_result_log() { result_log_.clear(); }
    const std::vector<SeenRival>& seen_rival_log() const { return seen_rival_log_; }
    void clear_seen_rival_log() { seen_rival_log_.clear(); }
    // The type-1 log (0x438480 at a Die; 0x438580 at the walk-out and the Recruit
    // executor's taken man: `masked` stores -1 / -1 for a building of type 1..10 the local
    // gang does not know, 0x5256A0). 0x438480 skips a man with no gang (+0x84 & 0x1F == 15).
    const std::vector<DeadLogNode>& dead_log() const { return dead_log_; }
    void clear_dead_log() { dead_log_.clear(); }
    void restore_dead_log_node(const DeadLogNode& n) { dead_log_.push_back(n); }   // GOCS v151 load
    void log_dead(const Entity& e, std::uint32_t index1, bool masked);
    // 0x4386E0 with its a4: the sighting that carries what he was doing.
    void book_seen_rival(const SeenRival& r) {
        seen_rival_log_.push_back(r);   // 3.T: retail's list is unbounded (0x437D70 empties it)
    }
    std::vector<EndedOrder> take_ended_orders() {
        std::vector<EndedOrder> out;
        out.swap(ended_orders_);
        return out;
    }
    void book_seen_rival(std::uint32_t looker1, std::uint32_t seen1, std::uint16_t col,
                         std::uint16_t row) {
        SeenRival r;
        r.looker_index1 = looker1;
        r.seen_index1 = seen1;
        r.col = col;
        r.row = row;
        seen_rival_log_.push_back(r);
    }
    // An AI Buy settles at the rollover, from the head
    // weeklies' report walk (0x48E140 vt+0x160 = 0x49B700): first each member's report on
    // his current order (0x4C7DE0 case 6, @0x4C7EDB: phase 4 and treasury +0x514 >= the
    // order's +0x1C, else a failed report), then the lieutenant's +0x258 book (0x49B700
    // case 6, @0x49B8B5), where a vacant site's done record waits. The book is emptied
    // after the walk (0x48E140). The settled order then ends (0x4C3AA0 deletes it
    // after the report). Saved (GOCS v95).
    struct BuyBookEntry {
        std::uint32_t settler_index1 = 0;   // the record's lieutenant (crew head)
        std::uint32_t buyer_index1 = 0;     // the man whose done path booked it
        Order order;
    };
    const std::vector<BuyBookEntry>& buy_book() const { return buy_book_; }
    void settle_week_buys(EntityStore& entities, const std::vector<std::size_t>& visit);
    // Lane ORD7 (the suspected Adjust Protection timing, confirmed): the weekly team commit
    // 0x48FF60 applies a booked kind-5 order at once (0x401834 = 0x4C8BB0, whose
    // case 5 is 0x4015B9(order +0x24 area, +0x1C level) = 0x4C9820) and never schedules it
    // (the else arm builds the 0x74 schedule record for every other kind). The human's
    // week commit (World, before the muster) calls this for his Adjust entries, with the
    // man they were booked on standing for the team head.
    void commit_adjust_protection(std::size_t head_index, EntityStore& entities, Order o) {
        if (head_index >= entities.all().size()) return;
        seed_area(o);
        apply_protection_level(entities.all_mutable()[head_index], o);
    }
    // The 0x495770 OrderTarget handback at an order's end
    // (kinds 7 / 18 / 21 money moves; no-op for others). Public for tests.
    void order_target_handback(std::size_t person, OrderKind kind);
    // The order end's handback behind 0x4C5D70's flag gate (handback_at_order_end).
    void order_end_handback(std::size_t person, OrderKind kind, std::uint32_t flags);
    void order_end_handback(std::size_t person, const Order& o) {
        order_end_handback(person, o.kind, o.flags);
    }
    // The week's press event book (the dword_7C0038 list's types 8
    // raid closure / 12 donation / 13 bid / 14 set-up). The
    // paper 0x596640 reads the closed week's records; retail's 0x437D70
    // empties the live list at Begin, the recode's close at the
    // rollover (nothing reads it while parked). GOCS v53 tail (both lists).
    struct NewsEvent {
        std::uint8_t type = 0;
        std::uint16_t col = 0, row = 0;
        std::uint8_t gang = 0;      // 12 / 13: u8 gang
        std::int32_t amount = 0;    // 12: i32 $
        std::uint8_t flag = 0;      // 8: the inline "led away" byte
    };
    void book_news_event(const NewsEvent& ev) { news_events_.push_back(ev); }
    void close_news_week() {
        news_closed_events_ = std::move(news_events_);
        news_events_.clear();
    }
    const std::vector<NewsEvent>& news_events() const { return news_events_; }
    const std::vector<NewsEvent>& news_closed_events() const {
        return news_closed_events_;
    }
    // 0x6D9CA0 + 0x437DC0 for one report: the merge into a node for the
    // same order (reporter + kind + cell; retail matches the order copy's
    // first word) or a new node. Public for tests.
    // A press walker's camera at its event frame (0x702B40 L80, 0x6A89D0).
    void push_camera_cue(const Entity& actor, std::size_t actor_index) {
        push_combat_cue(CombatSoundCue::kAnimCamera, actor, actor_index, false);
    }
    // 0x6DE6D0's +0x40 nibble arms for one report (order_system.cpp).
    void gang_report_nibbles(int g, OrderKind kind, std::uint16_t dest_col,
                             std::uint16_t dest_row, std::uint8_t code,
                             const std::vector<std::uint32_t>& names_index1,
                             std::uint32_t target_index1 = 0);
    // 0x4D0F90 the area walk and 0x6DE6D0's Extort step for a reporter's
    // Extort order at the rollover (order_system.cpp).
    void report_extort_area_nibbles(std::size_t reporter_index, const Order& o);
    void log_order_result(std::size_t reporter_index, const Entity& reporter,
                          OrderKind kind, std::uint16_t dest_col,
                          std::uint16_t dest_row, std::uint8_t code,
                          const std::vector<std::uint32_t>& names_index1 = {},
                          std::uint32_t target_index1 = 0,
                          const OrderArea* area = nullptr, std::uint16_t serial = 0,
                          bool list = true, const OrderTerms& terms = {});
    // 0x4C7DE0 at the rollover: a page for the order a man still holds, by its kind, and one for
    // each order behind it (Extort's own report is report_extort_area_nibbles).
    void file_week_end_results(std::size_t entity_index);
    bool recruit_listed(int gang, std::uint32_t target_index1, std::uint8_t recruit_class) const;
    void settle_recruit_results(int gang);   // before file_week_end_results: the codes of the orders that ended in the week
    // 0x4CDDA0 the sweep over a Collect order's blocks, the cells of
    // the report's person list (order_system.cpp).
    std::vector<std::pair<std::uint16_t, std::uint16_t>> collect_report_cells(
        int gang, const OrderArea& area) const;
    // 0x4D2060, the report of an Intimidate order with no target (the
    // area's keepers left over); fills the list and its +0x28 bit 7 per entry, returns the
    // code (order_system.cpp).
    std::uint8_t intimidate_report_cells(
        const OrderArea& area, std::vector<std::pair<std::uint16_t, std::uint16_t>>& cells,
        std::vector<std::uint8_t>& late) const;
    // 0x4A6C60: what a prisoner could tell, drawn when custody registers. Public for tests.
    // `crew_record`: a record 0x4D45B0's LABEL_281 loop makes for a man of a class-28 / 31
    // victim's +0x114 (the same ctor, whatever the man's class).
    void draw_prisoner_told(Abduction& ab, EntityStore& entities, bool crew_record = false);

    // Active abductions (the city+0x2A8 escort-controller list analog).
    const std::vector<Abduction>& abductions() const { return abductions_; }
    // The prisoner-choice writers (World weekly pass + the UI's
    // action picks) mutate the records in place.
    std::vector<Abduction>& abductions_mutable() { return abductions_; }

    // The person message vt+0x5C(sender, code) a gunshot sends its victim (0x6F7490 /
    // 0x516860 / 0x425880 L22, code 4), before the roll. World::person_message dispatches by the
    // victim's class; this is the base person arm 0x5D6B70 (civilians 16, the officials, the
    // command 30, the accountant 26 / lawyer 27 forwarding 0 and 4) and the arm of a fixture with
    // no World. Codes 0 / 4 / 10: the victim alive, not the sender, not running
    // (+0x64 & 0x20000, `flee_from1`), not in goal 13 (vt+0xB0 = in_close_combat) -> vt+0xF8 =
    // 0x5DBF30, the flee from the sender. The flee walk starts at the tick tail
    // (tick_choreography), as before (named reduction: retail runs it inside the call).
    void base_person_message(const EntityStore& entities, std::size_t victim, std::size_t sender,
                             std::uint8_t code);
    // Msg_UnderAttack (0x401F3C = 0x480360) for a hood / head arm (0x6F1DD0,
    // 0x4C9A60 case 4); the telegram builder's own inbox gate stays.
    void telegram_under_attack(std::uint32_t reporter_index1) {
        telegram_event(TelegramKind::UnderAttack, reporter_index1);
    }

    // The defender classes of the two opposed rolls (public for the
    // pins). FireRoll 0x516860 (switch @0x5168B3): classes 17/19 (constable,
    // FBI junior) the ranged-dodge byte +0x72, 28/29/31 Stealth +0xB0, both
    // as (byte >> 3) + 1; everyone else (sergeants 18, FBI seniors 20,
    // accountants 26, lawyers 27, civilians...) rng & 3 + 1 (RNG tag 0x188).
    // Close combat 0x465150 (@0x4651EF): 17/19 (+0x70 >> 5) + 1, 28/29/31
    // (Stealth >> 3) + 1, everyone else rng & 3 + 1 (tag 0x155).
    // `command`: the target is his gang's command object, class 30, which both
    // jumptables (@0x5168B3, @0x4651D4) list under the default case.
    static int fire_defender_class(const Entity& target, IRng& rng, bool command = false);
    static int cc_defender_class(const Entity& target, IRng& rng, bool command = false);

    // ---- crew and group squad orders ----
    // The 0x48FF60 member loop + the 0x4D7B90 clone: `members1` (entity
    // index + 1) join the leader's squad and take a copy of his current
    // order, which they run goals-only. Members must be idle on-map persons
    // outside any squad (others are skipped — a short squad, never an abort).
    void form_squad(std::size_t leader_index,
                    const std::vector<std::uint32_t>& members1,
                    EntityStore& entities);
    // Gangster vt+0xD0 0x4C5F70: every member parked - no order, an order of kind 4 (the
    // parking Stop of), or a wait-byte Stop on top (step 1: the meeting
    // walker's, the posted Buy / Run / Set Up stands).
    bool squad_gathered(const Entity& leader) const;
    // Steps 2-4 (teamsched round 11): the kinds whose exec reads the gate
    // 0x4C5F70 itself at retail's sites (the walk-family arm: 0x4CB870 GoTo, 0x4CC070 Run,
    // 0x4CC470 Buy, 0x4CE040 Deliver, 0x4CCEF0 Set Up, 0x4CEB50 Work, 0x4CED60 Return): their men
    // run 0x6F22D0's goals (copy_walk, then the park), and hold_for_squad does not hold them.
    static bool exec_gate_kind(OrderKind k);
    // 0x4E2240 (the gather, the street dispatch's L1244): Stop(1, 0) on the leader (a walk to a
    // ring spot over it when he stands off a walkable quadrant); each +0x114 man within 96 px
    // of him stops (parks), the rest walk to the ring's next spots.
    void gather_4E2240(std::size_t leader_index, EntityStore& entities,
                       MovementSystem& movement, IRng& rng);
    // 0x4DE030 v24: the actor's intimidation +0xB2 plus each live member's.
    static int squad_intimidation(const Entity& actor,
                                  const EntityStore& entities);
    // The 0x4DD1B0 danger check at the goal cell; true = proceed.
    bool squad_proceeds(const Entity& actor, const Order& o, std::uint16_t col,
                        std::uint16_t row, const EntityStore& entities) const;
    // byte_79D538[kind]: the squad tier (1, 2; 0 = untabled).
    static int order_tier(OrderKind k);

    // ---- area bound-box orders ---------
    // 0x5B8DC0's block-mode / cell-mode kinds.
    static bool area_block_kind(OrderKind k);
    static bool area_cell_kind(const Order& o);
    // The one-point record of an order issued without a picked area: its
    // destination block (block kinds) or cell (cell kinds); no-op otherwise.
    void seed_area(Order& o) const;
    // 0x4D8EA0: the per-kind area candidate test at fine cell (x,y) (may set
    // the master's order_flags |= 4 for an Extort on our own racket).
    // With `probe` set, cases 7 / 0xC / 0xF / 0x12 /
    // 0x13 run the 0x609CF0 door probe in full (CivilianDirector::site_gate, one draw
    // on `rng` when the front gate passes); null leaves the probe out (unit probes).
    bool area_candidate(const Entity& e, Order& o, int x, int y,
                        const MovementSystem* probe = nullptr, IRng* rng = nullptr);
    // 0x4D8950: the nearest candidate ring around the actor; false = none.
    bool nearest_area_cell(const Entity& e, Order& o, std::uint16_t& oc,
                           std::uint16_t& orow, const MovementSystem* probe = nullptr,
                           IRng* rng = nullptr);
    // 0x4D9280 and 0x748830: retain the sub bytes of the accepted cell.
    bool random_area_point(const Order& o, MovementSystem& movement, IRng& rng,
                           int& oc, int& orow, MovementSystem::SpotRing* result = nullptr);

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): the
    // active order book — per-slot queues + executor scratch + the abduction
    // list — is part of the save. leg_active stays transient (movement legs
    // re-issue after the loader's rebind).
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    struct Slot {
        std::uint32_t entity_index = 0;
        OrderQueue q;
        std::uint16_t anchor_col = 0, anchor_row = 0;   // spawn cell
        bool leg_active = false;   // a movement goto is in flight
        // The gunfire sites: the shoot goal's +13 run count (SHOOT-ANIM: 10 at the phase-4
        // set after an out-of-reach shot, less the speed per update); the melee sites:
        // ticks until the next swing.
        std::uint8_t fire_cooldown = 0;
        // SHOOT-ANIM: the shoot goal pinned him in a stand phase (draw / aim /
        // fire / put away) and the put-away ends the order. Transient: the machine re-pins
        // at its next update after a load, and a loaded put-away re-runs the executor.
        bool shoot_pinned = false;
        bool holster_complete = false;
        // 3.A row 8 (carry r11): the Throw goal (0x5659F0) is the top goal from its push
        // (throw_start) to its pop (run_throw_goal's end); throw_gen is the queue generation it
        // belongs to (a new current order ends it). Transient, derived: not saved.
        bool throw_on = false;
        std::uint32_t throw_gen = 0;
        // 4f (GOCS v278): the shoot goal's phase byte (goal +12, 0..5). Phases 0 and 4 share
        // action 1, so it cannot be read off the man; it is the goal's own word. goal_gen is the
        // queue generation it belongs to (a new current order starts a fresh goal at 0); transient,
        // the loader sets it to the loaded queue's.
        std::uint8_t goal_phase = 0;
        std::uint32_t goal_gen = 0;
        // 0x5658B0: goal 3's +8 target (0 = pick again).
        // The host Kill's target remains on the order. No goal = ~0.
        std::uint32_t kill_shot1 = ~std::uint32_t{0};
        // 4g (carry r6b): a new goal's vt+0x80 has not run yet (transient, set when goal_phase() sees
        // a new current order; the executor's refresh clears it).
        bool goal_fresh = false;
        std::uint16_t chase_col = 0xFFFF, chase_row = 0xFFFF;   // last pursue goal
        // chase_target's leg gave up on this order (the queue generation it was
        // set under): the pump fails the order on its next visit. One tick of
        // life; not saved.
        bool chase_gave_up = false;
        std::uint32_t chase_gave_up_gen = 0;
        // A squad member whose walk to the leader ended short is parked
        // on a Stop (0x6F22D0's empty-goal-list arm) and stays there until the
        // leader's next order re-clones. Transient; cleared once his order is no
        // longer the parking Stand.
        bool squad_short_parked = false;
        // Transient (not saved): the flee that preempted a parked Stand has just
        // ended; the goal stack is empty for one update (see stand_hand_gap).
        bool restop_gap = false;
        // Carry r12 (transient): the order-queue generation the flee goal started under; a changed
        // generation (a new order replaced the record the goal lived on) ends the straight run.
        std::uint32_t flee_gen = 0;
        bool flee_gen_set = false;
        std::uint8_t phase = 0;    // multi-stage executors (arrest: 0 chase, 1 escort)
        // Phase-machine scratch: Stop-goal waits (fuse arm/safety/serve
        // pauses), the collect-sweep
        // served bitmask (25 block cells), and a re-scan counter.
        std::uint16_t wait_ticks = 0;
        // gapai: a Stop goal at the HEAD of his goal list (0x565C30(0, n), pushed by the turn's
        // meeting call 0x49C1A0): every goal under it, his order's included, waits until it has
        // counted down (the goal's +8 less the speed per person update). GOCS v207.
        std::uint16_t lead_stop = 0;
        // Transient (not saved): the last Kill exec ended on a null target, retail's
        // silent done (0x4D6E40); 0x4C5D70's completion message needs a target (0x568380
        // case 0x1A), so the in-tick end watch sends no OrderCompleted for it.
        bool kill_null_end = false;
        std::uint16_t hold_ticks = 0;
        std::uint32_t served_mask = 0;
        std::uint8_t scan_count = 0;
        // Round 9 (goal 12): the Stop goal of type 12 on his goal stack (ctor 0x565790,
        // thunk 0x402DB0(mode 0, count, target)): +8 the count (less the speed every person
        // update), +12 the man he faces. stop12_update is 0x5D2740 case 0xC. The goals live on
        // the order (+0x54), so reset_slot takes it with the order. GOCS v257 tail.
        bool stop12 = false;
        std::int16_t stop12_count = 0;
        std::uint32_t stop12_target1 = 0;
        // The queue generation at the push (transient; bind and the GOCS loader re-anchor it).
        std::uint32_t stop12_gen = 0;
        // Round 10: the Stop is a holder's (hold_stop12: 0x4616D0 / 0x462DB0 /
        // 0x4E13F0 / 0x4D9FB0 / 0x49A530), the only goal of the held man's emptied order; the
        // slot pass runs it while he is held. GOCS v274 saves it (older saves: the loader derives it
        // from the man's hold, arrested and not held standing).
        bool stop12_hold = false;
        // Lane squads r16 (0x4E13F0): the Stop of a victim's +0x114
        // man, pushed at the answer BEFORE the contest 0x4E1790 (kind byte 0, goals flushed,
        // Stop(0, 12000, holder), spot walk, vt+0x80). It is no hold of the recode's: retail
        // flushes it only with the goal list (a new order, the 0x4DCC30 release of a submitted
        // man) or when its count is spent, so a contest the captor loses leaves it standing and
        // the submit arm turns it into the hold (stop12_hold, his `arrested`). Saved (GOCS v274
        // tail, with stop12_hold).
        bool stop12_crew = false;
        // The leader's queue generation the squad was last cloned
        // for (a new current order re-clones + re-gathers). Transient —
        // bind() re-anchors it, and the GOCS loader anchors it again on the
        // queues it commits, so a loaded squad keeps its loaded
        // latch.
        std::uint32_t squad_gen = 0;
        // Steps 2-4 (teamsched round 11; GOCS v268 tail, placeholder).
        // The leader's walk-family exec phase as the gate reads it: 1 = past the phase-0 gate
        // (the walk / ride pushed: retail's phase 1), 2 / 3 = the walk spent (arrived / short)
        // and the phase-1 gate not passed yet (LABEL_39's Stop(1, 0)). Live for the queue
        // generation gate_gen only.
        std::uint8_t gate_state = 0;
        std::uint32_t gate_gen = 0;
        // A man's copied walk goal (0x4C5810 / 0x4E2240: the walk end the copy holds); his
        // goals spent, 0x6F22D0 parks him. Live for his queue generation copy_gen only.
        bool copy_walk = false;
        std::uint16_t copy_col = 0xFFFF, copy_row = 0xFFFF;
        std::int8_t copy_sx = 48, copy_sy = 48;   // 0x4E2240
        std::uint32_t copy_gen = 0;
        // Round 12 (GOCS v270 tail, placeholder): the copied goal is the pursuit goal 6
        // (0x401B77 -> 0x565B00, re-rooted at the man by 0x565F00) on this entity (index + 1):
        // the man pursues him to copy_range cells, then his goals are spent and he parks.
        // Live with copy_walk (copy_gen).
        std::uint32_t copy_target1 = 0;
        std::uint8_t copy_range = 0;
        // 0x4E2240's Stop(1, 0) on the leader (gather_col != 0xFFFF: the walk to his ring spot
        // over it). 0x4C3DD0's goal-1 arm ends it once his vt+0xD0 holds. Live for gather_gen.
        bool gather_stop = false;
        std::uint16_t gather_col = 0xFFFF, gather_row = 0xFFFF;
        std::int8_t gather_sx = 48, gather_sy = 48;   // 0x4E2240
        std::uint32_t gather_gen = 0;
        // (The cc_wounds melee kill accumulator is retired —
        // Retail assault 0x4D6060 and close combat 0x465C20 never
        // kill, and the field was never reset across orders.)
    };
    Slot* slot_for(std::size_t entity_index);
    const Slot* slot_for(std::size_t entity_index) const;
    // The queue and the executor scratch of one slot, emptied (what
    // clear() did before it took the squad links too; the squad's own code
    // empties a member's queue without taking him out of the squad).
    void reset_slot(Slot& s);
    static void interrupt_walk(Slot& s, MovementSystem& movement);
    static void resume_walk(Slot& s, MovementSystem& movement);
    // (lane DSP1): a squad member's scratch reset that keeps his own booked
    // orders: the current order goes only when it is a squad copy (kOrderAutoIssued, the
    // 0x4D7B90 clone or the parking Stop) and the next pending one becomes current.
    void drop_squad_copy(Slot& s);
    void park_squad_copy(Slot& s);   // lane squads r8: 0x516A70 (Stop(1, 0), kind 4)
    void police_squad_slot_reset(Slot& s, MovementSystem& movement);   // gapmisc r10
    // The entity store for the calls that get none (clear()). The
    // context's pointers are World's members: they are good while this
    // object stands where set_world() last saw it, and dangle after a World
    // has been moved (World::reanchor_systems sets them again at the next
    // tick). nullptr = no store to trust.
    EntityStore* live_store() const { return world_owner_ == this ? world_.store : nullptr; }
    // Take the man out of whatever squad he is in or leads.
    void dissolve_squad_links(std::size_t entity_index, EntityStore& entities);
    // Internals (order_system.cpp): the 0x4D7B90 clone, a member's
    // goals-only walk, the member tick (0x6F22D0) and the leader's
    // wait-forever Stop gate (0x4C3DD0 + the exec ph0/ph1 gate).
    void clone_to_squad(std::size_t leader_index, EntityStore& entities);
    // 0x4C5810's vt+0xC8 after the walk (0x568CF0 copies the goals, 0x565F00 re-roots the
    // route at each man): the copy, and each man's walk to the leader's walk end.
    void clone_walk_to_squad(std::size_t leader_index, int col, int row, EntityStore& entities,
                             std::uint32_t target1 = 0, int range = 0);
    // A man's park: 0x6F22D0 @0x6F6236-@0x6F624A (his goals spent: Stop(1, 0), kind byte 4).
    void squad_park(Slot& s, MovementSystem& movement);
    // The exec's gate (0x4C5F70 at the phase-0 / phase-1 sites). 0x4C5F70 reads the +0x114 list
    // whatever the crew byte (an empty list passes) and 0x4C8A70 L57 copies every order set; the
    // recode's goal-orders (auto-issued with no schedule bit 0x20: a flee walk, a look's shoot)
    // are goals in retail, which neither copy nor gate, so they keep the crew > 1 test. A way home
    // is an order (kind 16) whoever gives it: 0x4CED60 L58 / L67 waits for the men and 0x4C5810
    // hands them the walk, with no look at its flags.
    static bool retail_order(const Order& o) {
        return (o.flags & kOrderAutoIssued) == 0 || (o.flags & kOrderReport) != 0 ||
               o.kind == OrderKind::ReturnToBase;
    }
    bool exec_gate_applies(const Entity& e, const Order& o) const {
        return !e.squad.empty() && exec_gate_kind(o.kind) && (o.crew > 1 || retail_order(o));
    }
    // Round 12: the shared arm for the other execs (Guard 0x4CBD00, Collect 0x4CD730,
    // Explore 0x4CE760, Patrol 0x4CEF70, Recruit 0x4CF0A0, Extort 0x4D0B10, Raid 0x4D2250,
    // Ambush 0x4D2840, Assault 0x4D6060, Bomb 0x4D2950, Kill 0x4D6E40, Smash 0x4D3290, Torch
    // 0x4D3AB0, Tail 0x4D4460). Slot::gate_state on the leader: 1 = the walk pushed and copied
    // (0x4C5810's vt+0xC8), 2 = the walk spent with the phase-1 gate closed, 4 = a ride started
    // (0x4C3DD0 copies after the ride). gate_ph0 / gate_ph1: true = the gate
    // holds (or does not apply); false = LABEL's Stop(1, 0), the order kept in its phase.
    std::uint8_t rest_gate(const Slot& s) const {
        return s.gate_state != 0 && s.gate_gen == s.q.generation() ? s.gate_state : 0;
    }
    bool gate_ph0(Slot& s, const Entity& e, const Order& o) const;
    bool gate_ph1(Slot& s, const Entity& e, const Order& o);
    void gate_copy(Slot& s, const Entity& e, const Order& o, int col, int row, bool ride = false,
                   std::uint32_t target1 = 0, int range = 0);
    // 0x4CB0C0 phase 0 (GuardPos, kind 0x1E): target := his position; unless vt+0xF4 0x4E2550
    // holds (he and every +0x114 man on a walkable quadrant or in a building), a ring at it, his
    // walk and each man's to its next spots; phase 1.
    void guard_pos_phase0(Slot& s, Entity& e, Order& o, EntityStore& entities,
                          MovementSystem& movement, IRng& rng);
    bool squad_walk(Slot& s, const Entity& me, int tc, int tr,
                    MovementSystem& movement, int range);
    bool run_squad_member(Slot& s, Entity& e, MovementSystem& movement,
                          EntityStore& entities, IRng& rng);
    // Lane squads r13 (goal 12, the squad follows): 0x4D45B0 L618 / 0x4D0060 L552 / 0x4D1200 L739,
    // Stop(0, count, the order's victim) on each +0x114 man's own order (the leader's squad
    // here); run_squad_member runs it (0x5D2740 case 0xC). `cancel_walk`: the Stop sits on top
    // of whatever the man was walking (Bribe / Intimidate), so he halts; the Kidnap men's Stop
    // is pushed under their spot walk.
    void squad_men_stop12(const Entity& head, std::uint32_t head1, int count,
                          std::uint32_t target1, bool cancel_walk, MovementSystem& movement,
                          EntityStore& entities);
    bool hold_for_squad(Slot& s, Entity& e, const Order& o,
                        MovementSystem& movement, EntityStore& entities);
    // Lane gapsquad: the gangster's vt+0xC0 0x6F97A0 (can he shoot at a point) and his vt+0xC4
    // 0x4E1D30 (he can, and of his +0x114 men holding a gun more can than cannot), which the
    // tail goal 0x5DF4C0 / 0x5DE990 case 4 (bits & 7 == 3) reads before it pops.
    bool gang_can_shoot(const Entity& m, std::uint32_t m1, int col, int row, int sx,
                        int sy) const;
    bool squad_strong_c4(const Entity& e, const Entity& target,
                         const std::vector<Entity>& all) const;
    // Lane gapsquad: the release of a held gangster (0x4DA9D0's arrested arm, holder
    // +0xA4 gone or not alive; 0x4DCC30 the same release from his vt+0xA0): bit 0x80 off for
    // him and his +0x114 men, and for class 28 / 31 his order becomes a Return to base to
    // 0x6E1350's spot (vt+0xC8 copies it to his squad). `men_68`: 0x4DCC30's loops also zero
    // each +0x114 man's +0x68 (L64 / L149); 0x4DA9D0's do not.
    void release_held_gangster(std::size_t i, MovementSystem& movement, EntityStore& entities,
                               bool men_68 = false);
    // CrimeTime[kind] (Crime.xtx column 0, the order time the 0x4C8BB0
    // compiler loads into order+8); `stock` when no table is bound.
    int crime_time(OrderKind k, int stock) const {
        const auto row = static_cast<std::size_t>(k);
        if (crime_table_ && row < crime_table_->size())
            return (*crime_table_)[row].order_time;
        return stock;
    }
    // The whole week in the same units (city+0x86E8): 12000 in every game but a custom one. The holds and
    // the waits that push 2EE0h last this long.
    int week_time() const { return crime_table_ ? crime_table_->week() : data::CrimeTable::kWeek; }

    const data::CrimeTable* crime_table_ = nullptr;
    std::vector<Slot> slots_;
    std::vector<std::int32_t> slot_of_;   // entity index -> slots_ index (-1)
    // Order-report watch: last seen OrderQueue::generation() per
    // slot (parallel to slots_). Transient — rebuilt at bind, and by the
    // GOCS loader over the queues it commits: a loaded in-flight
    // order files no second "starting" report.
    std::vector<std::uint32_t> gen_shadow_;
    OrderWorldContext world_;
    const OrderSystem* world_owner_ = nullptr;    // `this` at set_world()
    std::vector<NewsEvent> news_events_;          // (GOCS v53)
    std::vector<NewsEvent> news_closed_events_;   // (GOCS v53)
    void book_lot_news(std::uint8_t type, const Cell& c, int gang);
    std::vector<OrderFeedback> feedback_;
    std::vector<OrderFeedback> audio_feedback_;   // (transient)
    std::vector<ExchangeOutcome> exchanges_;      // collect serve outcomes
    std::vector<ShotRelease> released_shots_;     // Feed (transient)
    std::vector<EmployPoliceBark> employ_police_barks_;   // V2.2 (transient)
    void push_employ_police_bark(std::size_t lawyer, const Entity& e, std::uint8_t first,
                                 std::uint8_t second);
    void push_throw_hold_bark(std::size_t man, const Entity& e);
    // r15: 0x4CE040 phase 3's bark 19 (+ 63 in the second slot, the target's voice).
    void push_donate_bark(std::size_t man, const Entity& e, std::uint32_t target1);
    std::vector<OrderResult> result_log_;         // (GOCS v45)
    std::uint16_t next_serial_ = 1;   // word_79D59C (GOCS v213)
    std::vector<SeenRival> seen_rival_log_;       // B24 (GOCS v58)
    std::vector<DeadLogNode> dead_log_;           // (GOCS v151)
    std::vector<BuyBookEntry> buy_book_;          // (GOCS v95)
    // 0x672540 records {done, count, phase, tick, thresh, x, y}.
    struct FightEmitter {
        bool done = false;
        int count = 0, phase = 0, tick = 0, thresh = 8;
        std::uint16_t col = 0, row = 0;
        std::int8_t sub_x = 48, sub_y = 48;
    };
    std::vector<FightEmitter> fight_emitters_;    // transient (presentation)
    std::vector<CombatSoundCue> combat_cues_;     // transient feed
    // Streams 0x181..0x183 of the emitter rolls: a dedicated generator so
    // the audio-only machine never draws on the sim stream.
    MovementSystem* copy_movement_ = nullptr;   // same lifetime as draw_rng_
    IRng* draw_rng_ = nullptr;   // gaps1to1 r14: the shared stream while step_person runs (clone_to_squad's vt+0x80 draws)
    Msvc1998Rng emitter_rng_{0x181u};
    std::vector<EndedOrder> ended_orders_;
    void push_combat_cue(std::uint8_t category, const Entity& actor,
                         std::size_t actor_index, bool bark) {
        if (combat_cues_.size() >= 256) return;
        CombatSoundCue c;
        c.category = category;
        c.anim_set = actor.anim_set;
        c.action = actor.action;
        c.bark = bark;
        c.gang = static_cast<std::int8_t>(actor.gang);
        c.actor_index1 = static_cast<std::uint32_t>(actor_index) + 1;
        c.col = actor.fine_col;
        c.row = actor.fine_row;
        c.sub_x = actor.sub_x;
        c.sub_y = actor.sub_y;
        combat_cues_.push_back(c);
    }
    void step_fight_emitters();

    // ---- goal 13, close combat (order_bout.cpp) ----------
    bool close_combat_ = true;
    // Without both tables a pick could never land: the one-roll path runs.
    bool bout_ready() const { return close_combat_ && world_.cart && world_.combat; }
    std::vector<BoutRecord> bouts_;              // sorted by self; GOCS v60
    std::vector<std::uint32_t> bout_order_scratch_;
    BoutRecord* bout_of(std::size_t i);
    const BoutRecord* bout_of(std::size_t i) const;
    BoutTables bout_tables(const MovementSystem& m) const;
    void bout_refresh(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_push(std::size_t i, std::uint32_t opp1, int word_facing, MovementSystem& movement,
                   IRng& rng);
    void bout_erase(std::size_t i, MovementSystem& movement);
    void bout_pop(std::size_t i, MovementSystem& movement, IRng& rng);
    // vt+0xB8: 0x4E1C90 for a class 28 / 31 (0x5DE580 on him, then each +0x114 man's vt+0xB8),
    // 0x5DE580 for everyone else (a.4).
    void bout_beaten_react(std::size_t i, MovementSystem& movement, IRng& rng, int depth = 0);
    void bout_react_5de580(std::size_t i, MovementSystem& movement, IRng& rng);
    // a: one update of the Stop goal on top (0x5D2740 case 1); true when it ended.
    void meeting_idle_step(Entity& e, MovementSystem& movement, IRng& rng);
    bool bout_stop_step(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_notify13(std::size_t rx, std::size_t tx);
    void bout_notify19(std::size_t rx, MovementSystem& movement, IRng& rng);
    void bout_self_end(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_sidestep(BoutRecord& r, Entity& e, MovementSystem& movement, IRng& rng);
    std::uint32_t bout_retarget(std::uint32_t leader1) const;
    void bout_brawl(std::size_t self, std::uint32_t head1, MovementSystem& movement, IRng& rng);
public:   // (also the pins' door)
    // Round 18 (the pins' door, 0x4C56E0 / vt+0x8C): the head's walk-in then his +0x114 men (a2
    // = how many only turn and draw, Donate passes 10), and the code-11 stimulus on the dest.
    bool walk_in_crew_for_pin(std::size_t entity_index, const Order& o, MovementSystem& movement,
                              EntityStore& entities, IRng& rng, int a2) {
        Slot* s = slot_for(entity_index);
        if (!s) return false;
        walk_in_crew_4C56E0(*s, o, movement, entities, rng, a2);
        return true;
    }
    bool stimulus_11_for_pin(std::size_t entity_index, const Order& o) {
        const Slot* s = slot_for(entity_index);
        if (!s) return false;
        stimulus_11_at_dest(*s, o);
        return true;
    }
    // Round 10: the live Stop is a holder's (hold_stop12).
    bool stop12_hold_of(std::size_t i) const {
        const Slot* s = slot_for(i);
        return s && s->stop12 && s->stop12_hold;
    }
    // Lane squads r16: the live Stop is a victim's +0x114 man's (0x4E13F0 L117, before the contest).
    bool stop12_crew_of(std::size_t i) const {
        const Slot* s = slot_for(i);
        return s && s->stop12 && s->stop12_crew;
    }
    // Round 10 (goal 12): the held man's Stop(0, 12000, holder) (see the .cpp).
    void hold_stop12(std::size_t entity_index, std::uint32_t holder1);
    // 3.A row 8: the Throw goal (type 8) is the top of `i`'s goal stack (see Slot::throw_on).
    bool throw_goal_of(std::size_t i) const {
        const Slot* s = slot_for(i);
        return s && s->throw_on && s->throw_gen == s->q.generation();
    }
    bool kill_shoot_goal(std::size_t i, std::uint32_t* target1 = nullptr) const {
        const Slot* s = slot_for(i);
        if (!s || s->goal_gen != s->q.generation() || s->kill_shot1 == ~std::uint32_t{0})
            return false;
        // An order changed in place (a hold, a trip home) keeps its generation but is no Kill any more,
        // and its goals went with the change (0x4616D0).
        const Order* o = s->q.current();
        if (!o || o->kind != OrderKind::KillPerson) return false;
        if (target1) *target1 = s->kill_shot1;
        return true;
    }
    // Round 9: the goal-12 Stop of `i`'s slot (count, target), false when none.
    bool stop12_of(std::size_t i, int& count, std::uint32_t& target1) const {
        const Slot* s = slot_for(i);
        if (!s || !s->stop12) return false;
        count = s->stop12_count;
        target1 = s->stop12_target1;
        return true;
    }
    // 0x4DCC30's no-holder arm, the release itself: run by World::run_street_looks on
    // a class 28 / 31's every 16th person update (4DCC30-UPKEEP, round 9) once the
    // arm's tests pass (bit 0x80, no +0xA4, no +0x68, on neither police list).
    void release_no_holder_4DCC30(std::size_t i, MovementSystem& movement, EntityStore& entities) {
        release_held_gangster(i, movement, entities, true);
    }
    // 0x4DCC30's held-object arm (+0x68 set; round 12, FG.22), run by
    // World::run_street_looks on a class 28 / 31's every 16th person update: not held and the
    // record done -> his order's goals flushed (+0x150 bits 2-3 clear) or the order deleted
    // (set); held with the record done, or not done and his holder (+0xA4) not on its lists
    // (vt+0x14 0x521F30) -> the release of release_no_holder_4DCC30 after the record's vt+4 (and
    // 0x521E00 on the not-done arm).
    void held_object_4DCC30(std::size_t i, MovementSystem& movement, EntityStore& entities);
    bool bout_side_matches(std::size_t self, std::size_t other) const;   // 0x4E02E0 (C)
    std::uint32_t bout_head_of(std::uint32_t index1) const;   // 0x4D6060
    // The man's own team link, retail +0xC0 (himself for a class-31
    // lieutenant, else the lieutenant whose team he is on, crew_leader_index1; 0 for a man on no
    // team, the command included). The order done path 0x4C5D70 books on it.
    std::uint32_t own_team_link(std::uint32_t index1) const;
    // 0x4C5D70 @0x4C5E74-@0x4C5E83: the done order's record goes to +0xC0's +0x258 book through
    // 0x402040 -> 0x495770 when he has one, else nowhere. Returns whether it was booked.
    bool book_on_team(std::uint32_t self1, const Order& o, const char* what);
    // book_on_team behind 0x4C5D70 the flag gate.
    bool book_at_order_end(std::uint32_t self1, const Order& o, const char* what);
    int bout_target_reacts(std::size_t target, std::size_t attacker, MovementSystem& movement,
                           IRng& rng);
    void hurry(std::size_t i, MovementSystem& movement);                       // 0x5DE4B0
    void hurry_team(std::size_t head, MovementSystem& movement, int depth = 0);   // 0x4E08B0
    bool team_shooting(std::size_t i, int depth = 0) const;                    // 0x4E0A20 != -1
    bool team_in_bout(std::size_t i, int depth = 0) const;                     // 0x4E0A60
    // 0x4E0AB0 (thunk 0x4010D7), the return to base of a class-28 / 31 head: his
    // current order ends in place (done bit; with retail bit 7 clear, Msg_OrderCompleted for a
    // gang man whose order carries bit 1, then the 0x495770 team handback when +0xC0 is set; no
    // 0x4C5D70 done path, the pending queue untouched); a new kind-16 order to the gang HQ
    // becomes current; the beaten crew (0x4E1AC0) gets vt+0xB8; SetWeapon(0) on him and on
    // every man of his +0x114 list, no life test.
    void return_to_base(std::size_t i, MovementSystem& movement, EntityStore& entities,
                        IRng& rng);
    // 0x4E1AC0, "the crew is down": he is in goal 13 with stamina <= 2 and his action
    // in {13, 18, 22..26, 28..31}, and every man of +0x114 is in goal 13 with stamina <= 2.
    bool crew_down(std::size_t i, const EntityStore& entities) const;
    // ("Fix original bugs"): who loses a fistfight goes home and is out for the week. note_beaten marks him
    // when his goal 13 ends, beaten_goes_home sends him off at his next step. True when he went.
    void note_beaten(std::size_t i);
    bool beaten_goes_home(std::size_t slot_i, MovementSystem& movement, EntityStore& entities, IRng& rng);
    // 4A / 0x4D6060 and 0x4D45B0, the shot-at answer of
    // an Assault / Kidnap executor: vt+0x148 (person_arms.h vt148_armed) ? (vt+0xB4 == -1 ->
    // vt+0x14C(target)) : 0x4010D7 = 0x4E0AB0 (return_to_base). True when he went home (the
    // current order is the new kind-16 one: the caller must not touch its old order).
    bool shoot_back_or_go_home(std::size_t i, std::uint32_t target_index1,
                               std::uint32_t target_id, MovementSystem& movement,
                               EntityStore& entities, IRng& rng);
private:
    void bout_update(std::size_t i, MovementSystem& movement, IRng& rng);
    void tick_bouts(MovementSystem& movement, IRng& rng);
    // Round 9 (goal 12): 0x402DB0 = 0x565790(mode 0, count, target) on the slot.
    void stop12_push(Slot& s, int count, std::uint32_t target1);
    // One person update of the goal-12 Stop (0x5D2740 case 0xC). True while the goal held the
    // update (its pop included); false when he has none.
    bool stop12_update(Slot& s, Entity& e, MovementSystem& movement, IRng& rng);
    bool execute_assault_bout(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                              EntityStore& entities, IRng& rng);
    std::vector<ImpactPuff> impact_puffs_;        // (transient)
    // (victim, shooter) flee notifies queued by release_shot.
    std::vector<std::pair<std::size_t, std::size_t>> flee_requests_;
    const data::ActionsTable* die_actions_ = nullptr;   // The Die's anim row (set per tick)
    bool choreo_heavy_ = false;   // The person-update alternator
    bool person_update_ = true;   // S32: the exec gate (set_person_update)
    // One person update of the flee (0x5D2740 case 5) and
    // burning (case 9) goals + the puff ageing.
    void tick_choreography(EntityStore& entities, MovementSystem& movement, IRng& rng);
    std::vector<Abduction> abductions_;
    int tick_scale_ = 1;   // current tick's fast-forward scale (cadence step)
    // Saturating cadence decrement: returns true while still cooling down.
    bool cooling(std::uint8_t& cd) const {
        if (cd == 0) return false;
        cd = static_cast<std::uint8_t>(cd > tick_scale_ ? cd - tick_scale_ : 0);
        return true;
    }
    // Stop-goal wait counter (goal type 4 pauses: fuse arm, safety, serve).
    bool waiting(std::uint16_t& w) const {
        if (w == 0) return false;
        w = static_cast<std::uint16_t>(w > tick_scale_ ? w - tick_scale_ : 0);
        return true;
    }

    // Extortion attempt at the order's dest cell (Person_ExtortBusinessAtTile
    // 0x4DD9C0 port over modeled inputs). Returns true when the racket flips.
    // Success shakes the till down into the extorter's carry; failure files
    // an extortion crime event.
    bool execute_extort(std::size_t perp_index, EntityStore& entities,
                        const Order& o, IRng& rng);
    // The Ambush exec 0x4D2840 (random area points; bit-8 wait).
    bool execute_ambush(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                        EntityStore& entities, IRng& rng);
    // The Extort exec 0x4D0B10 — the cell-area machine around the
    // 0x4DD9C0 roll above (nearest candidate, danger check, the
    // CrimeTime[0x12] dwell, next building; done when none is left).
    bool execute_extort_area(Slot& s, Entity& e, Order& o,
                             MovementSystem& movement, EntityStore& entities,
                             IRng& rng);
    // Kill order (0x1A): chase the target and fire via the combat resolver.
    // Returns true when the order is finished (target dead or unresolvable).
    bool execute_kill(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                      EntityStore& entities, IRng& rng);
    // The pursuit goal's search phase (0x5DF4C0, the twin of
    // 0x5DE990 a gang hunter runs) for a
    // Kill in kOrderPhaseKillSearch; true when the order is over.
    bool kill_search(Slot& s, Entity& e, Order& o, const Entity& target,
                     MovementSystem& movement, const EntityStore& entities);
    // The same goal's phases 0, 2 and 3 for a gang's hunter who runs it (a head, 28 / 31): Chase = his gang sees the man,
    // go after him; Wait = the walk of these phases goes on; Failed = he lost him under an order given on the street.
    enum class KillPursuit { Chase, Wait, Failed };
    KillPursuit kill_pursuit(Slot& s, Entity& e, Order& o, const Entity& target, std::uint32_t ti1,
                             MovementSystem& movement);
    // 0x60B2D0 + 0x608B00: from (pc, pr) toward `man` by at most `px`, then the nearest street cell.
    void step_toward_60B2D0(const Entity& man, int sub_x, int sub_y, int px, const MovementSystem& movement, int& pc,
                            int& pr) const;
    // 0x4E2130: the search's next walk point from (col, row, sub) toward `man` (null =
    // the nearest bar not yet picked, 0x60B950 on the order's bitmap).
    void kill_search_point(const Entity& e, int col, int row, int sub_x, int sub_y,
                           const Entity* man, Order& o, const MovementSystem& movement,
                           int& pc, int& pr) const;
    // 0x4E0AB0's trip point, 0x60B2D0(his Pos6, the HQ, 15) + 0x608B00.
    void rtb_trip_point_60B2D0(const Entity& e, const GangDef& hq,
                               const MovementSystem& movement, IRng& rng, int& pc, int& pr,
                               std::int8_t& sx, std::int8_t& sy) const;
    // 3.E: 0x4CB870's 0x100 phase-0 arm, the point the flee host walks to: his own
    // Pos6, moved 15 cells toward the gang's HQ (0x60B2D0) when it is 1440+ units off, else along the
    // heading byte rand(0x279) (0x60B470), then snapped (0x608B00).
    void flee_host_point_4CB870(const Entity& e, const EntityStore& entities, const MovementSystem& movement, IRng& rng,
                                int& pc, int& pr, std::int8_t& sx, std::int8_t& sy) const;
    // Carry r12: goal 5's straight run, 0x5D2740 case 5.
    enum class FleeRun { Moved, Blocked, Done };
    FleeRun flee_run_update(Entity& e, const Entity& threat, int tick_scale,
                            MovementSystem& movement) const;
    // 0x5D6EF0: the point a blocked run walks to (the scan along the sign bytes, 0x60B470(7)).
    void flee_point_5D6EF0(const Entity& e, const Entity& threat, const MovementSystem& movement,
                           IRng& rng, int& pc, int& pr, std::int8_t& sx, std::int8_t& sy) const;
    // 0x4E1F00: the ask at a bar (0, 1 a closer point, 2 his cell).
    int kill_search_ask(const Entity& e, int col, int row, const Entity& man,
                        const EntityStore& entities) const;
    // Enter-building ambush resolver (0x665A90): an intruder
    // with a violent order striking a target INSIDE a building, with his live
    // +0x114 party, fights the building's defending occupants (police +
    // hostile-stance rival gangsters) head against head until a side is
    // empty. A head who falls hands his order and team to
    // his first live man (hand_over_team). The order is at the strike phase
    // (kOrderPhaseKillStrike, retail's phase 4) when called; whoever holds it
    // at the end strikes on his next exec. True = the intruder fell (his order
    // is over); false = he stands and strikes next.
    bool resolve_enter_building(Slot& s, Entity& e, Order& o, Entity& target,
                                EntityStore& entities, IRng& rng);
    // The team arm of a head's vt+0x30 (class 31 0x496FF0,
    // class 28 0x4C7700): his first live +0x114 man takes a copy of his order
    // queue (0x4C8450) and the rest of the team. Returns the heir's entity
    // index (SIZE_MAX = none); `promoted` = a hood re-made a class-28 head.
    // Every death site that runs a person's vt+0x30 calls it
    // (the entry, the street fire, the strike, the burning run, the fire tick).
    std::size_t hand_over_team(std::size_t dead_index, EntityStore& entities,
                               bool* promoted);
    // 0x4D6E40 phase 4 (@0x4D7947): the strike 0x4E0220 on the
    // target, then phase 2's cascade at 200 and done. Always true.
    bool kill_strike(Slot& s, Entity& e, Order& o, Entity& target,
                     std::uint32_t target_index1, EntityStore& entities, IRng& rng);
    // Arrest escort (0x20): chase the wanted target, cuff on contact, walk
    // them back to the station (the officer's anchor), custody insert.
    bool execute_arrest(Slot& s, Entity& e, const Order& o,
                        MovementSystem& movement, EntityStore& entities, IRng& rng);
    // Shared pursuit leg: (re)path toward the target until within
    // `stop_range` cells. Returns true when in range.
    // The business execs' approach (raid 0x4D2250, smash 0x4D3290,
    // torch 0x4D3AB0, bomb 0x4D2950, intimidate-site 0x4D1200): phase 0 converts the dest
    // with 0x607530 and hands that point to 0x4C5810 (car or walk); phase 1, once the goals
    // are spent, tests 0x609F40 (the door scan again, its draws) && 0x40764E (0x4DD1B0, the
    // danger check at the dest). Returns 0 while travelling, 1 when the tests pass, -1 when
    // they fail (the caller reports and ends the order), -2 when the dest has no door (the
    // caller keeps its own approach).
    // `arm`: kLegRaid (no police test), kLegWalkIn (!0x4C6A10 at the dest), kLegThrow (the
    // throw arms: 0x60B5C0's street point; phase 1 waits Stop(0, 166) while 0x4C6A10 holds
    // at his own position, and tests nothing else).
    // kLegSite: the Audit's phase 1 (0x4C0780) tests 0x4046A6 =
    // 0x609F40 alone: no 0x40764E danger check, no police test, no Wait arm.
    // Area Recruit uses the same site check after its Wait arm. Its caller checks danger.
    enum : int { kLegRaid = 0, kLegWalkIn = 1, kLegThrow = 2, kLegSite = 3 };
    int business_door_leg(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                          EntityStore& entities, IRng& rng, int arm, bool depart_only = false);
    // 0x4C56E0 for the head (the walk onto the order's dest cell, vt+0x80).
    void push_door_walk(const Slot& s, MovementSystem& movement, IRng& rng);
    void walk_in_4C56E0(Slot& s, const Order& o, MovementSystem& movement, IRng& rng);
    // Round 18: 0x4C56E0's +0x114 men loop (a2 = the faced / drawn count), after the head's walk.
    void walk_in_crew_4C56E0(Slot& s, const Order& o, MovementSystem& movement,
                             EntityStore& entities, IRng& rng, int a2);
    void stimulus_11_at_dest(const Slot& s, const Order& o);
    // pursuit: the goal-6 person pursuit of Tail / Kidnap / Assault / Recruit
    // (0x5DF4C0) never gives up on a walk that ends short — it is ordered again.
    void reset_pursuit_walk(Slot& s, const Entity& me, MovementSystem& movement);
    bool chase_target(Slot& s, const Entity& me, const Entity& target,
                      MovementSystem& movement, int stop_range, bool pursuit = false,
                      bool assault_px = false);
    // 0x6F97A0 for an Assault (order kind 24): the line and 0x60ACF0 under 48 px, the pursuit
    // goal's pop (0x5DF4C0 case 4 via 0x4E1D30), measured to the target's point.
    bool assault_in_range(const Entity& me, const Entity& target) const;
    // Resolve an order's person target (index handle first, then id).
    Entity* find_target(const Order& o, EntityStore& entities,
                        std::uint32_t* index1 = nullptr);

    // ---- fire-path shared pieces (reactive-combat wave) --------------------
    static bool is_police_tag(const Entity& e) {
        return e.raw_tag >= 17 && e.raw_tag <= 20;
    }
    // Shooter resolution: weapon id + chase range + release cadence + attack
    // class. Police fire with their +0x73 stat weapon and +0x71 skill
    // (PoliceUnit_Update case 3); hoods draw from the gang armory (the
    // staged stand-in for the carried-weapon byte +0xC4).
    struct ShooterKit {
        int weapon = 9;
        int chase = 1;
        int cadence = 12;
        int atk_class = 1;
    };
    ShooterKit shooter_kit(const Entity& e) const;
    // Grid LOS between two entities (los_ClearLine 0x609200); clear when no
    // grid is bound (pure-logic tests).
    bool los_between(const Entity& a, const Entity& b) const;
    // 4A: the reactor gate of the staged 0x4C8520 ring (keeps the ring). Police
    // fire with their stat gun; a gang field rank (class 28 / 29 / 31) only with a gun in hand
    // (0x6F7360, +0xC4 in {1, 2, 3, 9, 10}: every gang engage, the hood's own vt+0x14C
    // and each man 0x4C8520 hands a candidate to, ends in it); every other class has no vt+0x14C.
    // One released shot through the ported fire formula: queues the
    // under-fire notify (spec §3.2 line 1), rolls defender class + shot,
    // books the kill (death action + murder crime). True when target dies.
    bool release_shot(Slot& s, Entity& e, const ShooterKit& kit,
                      Entity& target, std::uint32_t target_index1,
                      EntityStore& entities, IRng& rng);
    // SHOOT-ANIM: the shoot goal's anim phases (0x6F22D0 / 0x516A70 / 0x425A90
    // case 3). The phase is the shooter's action byte (SetPhase 0x6F63F0 / 0x5192D0 /
    // 0x427810 writes one action per phase): 6 draw (1), 8 aim (2), 7 fire (3), 10 put
    // away (5); any other action is the approach (phases 0 / 4). Busy: he stands in a
    // phase this update; Run: the approach (the caller walks or waits); Killed: the
    // cycle's roll killed the target.
    enum class ShootStep : std::uint8_t { Busy, Run, Killed, Popped };
    // The pre-v278 derivation (the save loader's migration only): the phase off the man's action.
    static int shoot_phase_from_action(const Entity& e);
    // The goal's phase byte of the slot's current order (a new current order starts at 0).
    int goal_phase(Slot& s);
    // 4b: vt+0xC0 (0x6F97A0 hood / 0x51B220 constable / 0x429930 F.B.I.): the line and
    // the weapon's hit-table band at the distance above 0; for a goal pushed over an Assault
    // (order kind 24) the line and under 48 px.
    bool shoot_reach(Slot& s, const Entity& e, const Entity& target);
    // `walks`: the goal steps the man itself in phases 0 / 4 (a Shoot order, 0x6F22D0 case 0 / 4);
    // false: the Kill order's tail walks him (the shoot goal under a Kill; reduction, named).
    ShootStep shoot_goal(Slot& s, Entity& e, Entity& target, std::uint32_t target_index1,
                         MovementSystem& movement, EntityStore& entities, IRng& rng,
                         bool kill_host = false);
    // 4g: the holder's vt+0x80 at a goal-3 entry (0x6F65C0 / 0x519470 / 0x4279C0 -> 0x5D7110):
    // the rng(0x296) draw, the action of the goal's phase, the row, frame 0, one aim step at the target.
    void shoot_refresh(Slot& s, Entity& e, const Entity* target, MovementSystem& movement,
                       IRng& rng);
    // The same vt+0x80 after a goal-3 pop with the host order's goals left (0x6F65C0: a hood
    // whose set holds his weapon goes back to 0; then 0x5D7110's draw).
    void shoot_goal_end(Slot& s, Entity& e, IRng& rng);
    void shoot_set_phase(Slot& s, Entity& e, int from, int to, int weapon,
                         const MovementSystem& movement);
    void shoot_pin(Slot& s, MovementSystem& movement, bool on);
    // Phase 5 from a stand phase (1..3) when the goal ends: true when it began (the
    // order waits for it). The step plays it; true once he stands.
    bool shoot_holster_begin(Slot& s, Entity& e, MovementSystem& movement);
    bool shoot_holster_step(Slot& s, Entity& e, MovementSystem& movement);
    // A class-28 / 29 / 31 man's Shoot order runs 0x6F22D0 goal 3's target
    // handling (the hooks above wired); the goal's target word +8 is the order's target.
    bool hood_shoot_goal(const Slot& s, const Entity& e, const Order& o) const;
    // The goal's target word := t1 (0 = none); the position words follow the man.
    void shoot_goal_target(Slot& s, Order& o, std::uint32_t t1, const EntityStore& entities) const;
    // 0x6F22D0: a new target's phase arms (3 / 4 -> 2, 5 -> 1, 0..2 keep).
    void shoot_new_target_phase(Slot& s, Entity& e, MovementSystem& movement);
public:
    // (lane gaps1to1 r3): 0x6F22D0 goal 3, the target test of the
    // update whose ++(+0x44) is a multiple of 8, for a gang man's Shoot goal (the look pass calls
    // it, World::street_shoot_retarget).
    void hood_shoot_retarget(std::size_t entity_index, MovementSystem& movement,
                             EntityStore& entities);
private:
    // Violence family (A3): person-directed.
    bool execute_shoot(Slot& s, Entity& e, const Order& o,
                       MovementSystem& movement, EntityStore& entities,
                       IRng& rng, bool chase);
    // Goal 3 for a gang man's Shoot or an officer's kOrderPoliceShoot.
    bool execute_person_shoot(Slot& s, Entity& e, MovementSystem& movement,
                              EntityStore& entities, IRng& rng);
    // Assault (0x18, non-lethal — 0x4D6060) — close-combat pursuit +
    // swing exchange; a landed beating cows the victim, never kills.
    bool execute_assault(Slot& s, Entity& e, const Order& o,
                         MovementSystem& movement, EntityStore& entities,
                         IRng& rng);
    // Intimidate (0x13, exec 0x4D1200) — the person-target and site-target
    // machines; both resolve through the 0x4DE030 roll.
    bool execute_intimidate(Slot& s, Entity& e, Order& o,
                            MovementSystem& movement, EntityStore& entities,
                            IRng& rng);
    // The 0x4DE030 roll + class outcome table against one victim: a person
    // (its entity index + 1) or, for the class-15 keeper, the shop's master
    // cell (`keeper`). `cls` is the victim class byte (+0x0A).
    // Returns the roll's result (true = 1: an effect landed, the
    // post-success CrimeTime[0x13] wait follows; false = resisted / no
    // effect class).
    bool resolve_intimidation(Slot& s, Entity& e, const Order& o, int cls,
                              std::uint32_t person_index1, Cell* keeper,
                              EntityStore& entities, IRng& rng);
    // Kidnap (0x14) — the six-phase escort-controller machine (12 §0x4D45B0).
    bool execute_kidnap(Slot& s, Entity& e, Order& o,
                        MovementSystem& movement, EntityStore& entities,
                        IRng& rng);
    bool execute_tail(Slot& s, Entity& e, const Order& o,
                      MovementSystem& movement, EntityStore& entities);
    bool execute_guard(Slot& s, Entity& e, const Order& o, MovementSystem& movement,
                       IRng& rng);
    // GUARD-01: 0x4CBD00 for a post in a building. 0 = the order runs on, 1 = it failed and ends,
    // -1 = no door to use (execute_guard's stand by the post).
    int guard_building_4CBD00(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                              EntityStore& entities, IRng& rng);
    // A police station post's squad order. The former
    // (World::police_form_details, 0x574DF0) gives the head a kind-0x1E order
    // at the door point and names him in target_index1 (head + 1); his men
    // hold copies naming him (kind 0x1E while a walk is handed to them, Stand
    // between). Gate: a police person (tags 17..20) whose order names a head.
    // Every other GuardPosition keeps execute_guard.
    static bool police_post_order(const Entity& e, const Order& o);
    // Lane squads r10: the investigation squad's kind-33 tick 0x747080.
    void execute_police_investigation(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                      IRng& rng);
    // The head runs the squad's guard tick 0x747290; a man runs the goals he
    // was handed (the walk), then stands (kind 4, C13 s3).
    void execute_police_post(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                             EntityStore& entities, IRng& rng);
    // The men of a post head: every slot whose current order is a police
    // post order naming him (built once per tick; not saved, derived).
    void police_post_men(std::size_t head, const EntityStore& entities,
                         std::vector<std::uint32_t>& out);
    // 0x744FE0 (squad vt+0xD0) for a post: every man has no order or a Stand.
    bool police_post_idle(std::size_t head, const EntityStore& entities);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> post_men_;   // (head, man)
    bool post_men_built_ = false;
    // The posted managers (+0x150 bit 0), built on first use each tick.
    std::vector<char> posted_men_;
    bool posted_men_built_ = false;
    // Business sabotage (raid/smash-up) at the destination cell.
    bool execute_sabotage(Slot& s, Entity& e, Order& o,
                          MovementSystem& movement, EntityStore& entities,
                          IRng& rng);
    // 0x4C5810 for the Ambush exec (0 = ride in hand, 1 = walking, 2 = route refused).
    int ambush_trip(Slot& s, std::uint16_t tc, std::uint16_t tr, MovementSystem& movement, EntityStore& entities);
    // Bomb (0x19): the two machines selected by flags bit2 bit2
    // SET walks in and plants a resting 166-tick kind-3 projectile, bit2
    // CLEAR pushes the person Throw goal (a flying bomb from outside).
    bool execute_bomb(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                      EntityStore& entities, IRng& rng);
    // Torch (0x1C): bit2 SET enters and plants the molotov (projectile kind
    // 0), bit2 CLEAR throws it (Throw goal mode 0).
    bool execute_torch(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                       EntityStore& entities, IRng& rng);
    // The person Throw goal (type 8: push 0x5659F0 via T:0x405C5E,
    // tick 0x6F22D0 case 8). The anim frame (+0x0F, kept in s.hold_ticks and mirrored into
    // e.frame) advances by the tickScale; at frame 8 the goal releases a TARGETED projectile
    // (0x721AC0 via spawn_thrown_projectile) from the thrower to the order's site when it lies
    // > 30 fine units off on an axis, then plays the row (action 11 / anim 81, 13 frames) out.
    // throw_start = the push's vt+0x80 (action 11, row 81, frame 0, one rand(0x296));
    // run_throw_goal = one 0x6F22D0 case 8 update, true when the row has played out (its end pops the
    // goal; the order's exec moves on at its NEXT update).
    void throw_start(Slot& s, Entity& e, const Order& o, MovementSystem& movement, IRng& rng);
    bool run_throw_goal(Slot& s, Entity& e, const Order& o, int kind, bool armed,
                        MovementSystem& movement);
    // The Bomb / Torch success gate 0x4DFB70 / 0x4E03F0 (true = the strike takes; a
    // fail books the 0x4C64C0 tip-off), the fail arm's shared writes (0x4DE430(50, occupier),
    // Msg_OrderFailed when gang != 15 and flags & 0xA0) and the pass arm's crime filing (vt+0x144
    // on the occupier, unless the struck cell's type is 2).
    bool strike_gate(std::size_t perp_index, const Entity& perp, const Order& o, bool bomb,
                     EntityStore& entities, IRng& rng);
    void strike_fail(std::size_t perp_index, const Entity& perp, const Order& o,
                     EntityStore& entities);
    void strike_file_crime(std::size_t perp_index, const Order& o, EntityStore& entities,
                           IRng& rng);
    // (lane squads r6): the crime execs' vt+0x88(r, 2, 0xA, 1) (0x5DD630:
    // the street cells around the perp, at once): the raid 0x4D2250 L192 (r 3), the bomb
    // 0x4D2950 L174 / L343 (r 15), the smash 0x4D3290 L320 (r 3), the torch 0x4D3AB0 L251 /
    // L392 (r 10).
    void crime_broadcast(std::size_t perp_index, int r) const {
        if (world_.area_broadcast) world_.area_broadcast(perp_index, r, 2u, 0xA, true);
    }
    // Bribe person (0x11) phase machine with the resolved favour-sum roll.
    bool execute_bribe(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                       EntityStore& entities, IRng& rng);
    // Stage 2: the class-16 target arm of Bribe / Intimidate (the 0x68 record; see
    // order_system.cpp). `roll` is the order's roll; `report_fail` its Msg_OrderFailed on a
    // record that failed. 0 = go on, 1 = the order ends.
    // Round 2: Kidnap's answer 1 on the grab record (order_system.cpp).
    void kidnap_surround(Slot& s, Entity& e, Entity& target, std::uint32_t ti1, bool hood_victim,
                         MovementSystem& movement, EntityStore& entities, IRng& rng);
    int street_record_arm(Slot& s, Entity& e, Order& o, Entity& target, std::uint32_t ti1,
                          bool report_fail, MovementSystem& movement, EntityStore& entities,
                          IRng& rng, const std::function<bool()>& roll);
    // (2) / 0x4D0060's class 0x0F / 0x23 arms and 0x4DD6A0's roll
    // on a keeper or newspaper-org target (Order::target_place); lane econ2's squealer rows:
    // the class-0x0F arms of Intimidate 0x4D1200, Assault 0x4D6060 and Kill 0x4D6E40.
    bool execute_place_target(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                              EntityStore& entities, IRng& rng);
    // The accountant's Audit order 0x24, exec 0x4C0780 (thunk 0x40425F, the
    // class-26 executor 0x4BF5D0). True = the order is over.
    bool execute_audit(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                       EntityStore& entities, IRng& rng);
    // 0x4DFCB0 on a class-15 keeper (the Assault roll's keeper arm); true = accepted.
    bool assault_keeper_roll(Slot& s, Entity& e, const Order& o, Cell& keeper,
                             EntityStore& entities, IRng& rng);
    // The lawyer's Employ Police order on a block area
    // (0x75FFF0 with 0x75E0E0's officer search, 0x7607C0 / 0x760690, and the
    // squad's consent 0x74A090). Never completes by itself (retail sets no
    // done bit); false only when the area has no set block.
    bool execute_employ_police_area(Slot& s, Entity& e, Order& o,
                                    MovementSystem& movement,
                                    EntityStore& entities, IRng& rng);
    // 0x760560: a random block of the area, then a random cell of it that
    // passes 0x606700(1) (the pavement). false = no such cell.
    bool employ_police_point(const Order& o, IRng& rng, int& oc, int& orow) const;
    // (lane police2, round 2): 0x74A090's goals for one enlisted man: the walk
    // from his Pos to the spiral point, the 12000 wait (0x565790(0, 12000, lawyer), goal 12 mode 0)
    // and the walk back, on top of whatever he was doing (the goal stack runs its tail first).
    // (round 11): `goal12` makes the wait a goal 12 of the Slot
    // (kOrderStop12Stand, case 0xC: faces the target and draws) with `count` as its +8: 0x462B10's
    // Stop(0, 300, a4).
    void push_employ_stand(std::size_t man, int col, int row, int sx, int sy,
                           std::uint32_t lawyer1, EntityStore& entities, MovementSystem& movement,
                           int count, bool goal12 = false);
    // 0x4CF0A0 (the accepted Recruit offer): 0x4DD3A0 / 0x462B10 on the recruiter, each
    // of his +0x114 men (class 28 / 31 heads), then the recruit and his: a spiral spot beside the
    // recruit each, the walk there, Stop(0, 300, the recruit) and the walk back.
    void recruit_offer_stands(Slot& s, const Entity& e, std::uint32_t ti1, MovementSystem& movement,
                              EntityStore& entities, IRng& rng);
    // The recruiter's own stand: pushed after his done order completes (the dispatcher).
    struct RecruitSelfStand {
        bool on = false;
        int col = 0, row = 0, sx = 0, sy = 0;
        std::uint32_t target1 = 0;
    } recruit_self_stand_;
    // 0x7607C0 over 0x760690: the officer the lawyer `e` of gang g asks, the
    // ring search from his cell out to radius 9. SIZE_MAX = none.
    std::size_t employ_police_search(const Entity& e, int g,
                                     const EntityStore& entities) const;
    // / S16: an AI lawyer's kind-41 bribe of the police chief (0x75F940).
    bool execute_chief_bribe(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                             EntityStore& entities, IRng& rng);
    // Collect protection (0x07) phase machine: walk the block, serve cells.
    bool execute_collect(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                         EntityStore& entities, IRng& rng);
    // Watch/scout (0x0C kind 12 — PersonGoal_WatchScoutStep 0x4CE760 case 3):
    // walk the destination block through the per-order visited plane
    // (order+0x38 BitGrid; recode: Slot::served_mask over the 25 block
    // cells), watch-step waits, the reveal pair per step (own cell +
    // the 0x4C63E0 block-centre prominence/skill check).
    bool execute_explore(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                         EntityStore& entities, IRng& rng);
    // The HQ doors the current scout has stood at (the order+0x38 plane),
    // read by the Explore arm of area_candidate during his candidate search.
    std::uint32_t explore_skip_ = 0;
    // Writer 1 — the reveal's occupier-identity rider: a
    // building revealed to gang g names its INSTALLED occupier (the
    // recode's tag-28 runner binding; retail marks types 28/30 inside the
    // cell-reveal vt+0x94). Own-gang knowledge is implied by
    // Entity::identity_known_to, so this only matters on rival reveals.
    void mark_occupier_identity(const Cell* c, int gang) {
        if (!world_.store || !c || gang < 0 || gang >= kMaxGangs ||
            c->runner_entity == 0)
            return;
        auto& all = world_.store->all_mutable();
        const std::size_t ri = static_cast<std::size_t>(c->runner_entity - 1);
        if (ri >= all.size()) return;
        Entity& r = all[ri];
        if (r.kind == EntityKind::Person && r.gang != gang)
            r.identity_known_mask |= static_cast<std::uint8_t>(
                1u << static_cast<unsigned>(gang));
    }
    // Arrival writer (Person_RevealCellOnArrival 0x4DD1B0, thunked
    // from all 17 goal/arrival handlers): a gang person completing a
    // movement leg into a building/business cell reveals it to HIS gang
    // (+ the occupier-identity rider above).
    void reveal_arrival(const Entity& e, std::uint32_t fc, std::uint32_t fr) {
        if (world_.grid && e.gang >= 0 && e.gang < kMaxGangs)
            mark_occupier_identity(
                reveal_cell_to_gang(*world_.grid, fc, fr, e.gang), e.gang);
    }
    // Recruit (0x0F, exec 0x4CF0A0 — the / adjudication): walk
    // to the destination and hire against the local pool (offer roll + wage
    // gate), or poach a targeted person into the gang.
    bool execute_recruit(Slot& s, Entity& e, Order& o,
                         MovementSystem& movement, EntityStore& entities,
                         IRng& rng);
    // Export goods (0x1F, exec 0x4CB340): drive the goods ledger's truck waiting at the
    // warehouse tile to its station / docks and unload it there (0x41FBD0 / 0x41FD70).
    bool execute_export(Slot& s, Entity& e, Order& o,
                        MovementSystem& movement, EntityStore& entities,
                        IRng& rng);
    // Shared executor travel leg toward a (possibly sealed) building cell:
    // step-out + driving hook + walk. True = standing within 1 cell.
    bool travel_leg(Slot& s, Entity& e, std::uint16_t dc, std::uint16_t dr,
                    MovementSystem& movement, EntityStore& entities, IRng& rng);
    // `fc`/`fr` (optional) = the exchange counter cell for the audio lane's
    // counterpart-voiced refusal barks (OrderFeedback doc). The audio copy
    // rides every push so the frame consumer misses no row.
    void push_feedback(std::uint32_t entity_index, OrderKind kind, int reason,
                       std::uint16_t fc = 0xFFFF, std::uint16_t fr = 0xFFFF) {
        if (feedback_.size() < 256)
            feedback_.push_back({entity_index, kind, reason, fc, fr});
        if (audio_feedback_.size() < 64)
            audio_feedback_.push_back({entity_index, kind, reason, fc, fr});
    }
    void push_exchange(std::uint32_t entity_index, OrderKind kind, bool refused,
                       std::uint16_t fc, std::uint16_t fr) {
        if (exchanges_.size() < 64)
            exchanges_.push_back({entity_index, kind, refused, fc, fr});
    }
    // ---- telegram producers ----------------------------------
    // Producer sites push bare raw events; World::run_telegram_builders
    // resolves the reporter entity (gang / position / identity) and applies
    // the human-inbox + generation-mute gates at build time.
    void telegram_event(TelegramKind kind, std::uint32_t reporter_index1,
                        std::uint8_t order_kind = 0) {
        if (!world_.telegrams) return;
        TelegramRawEvent ev;
        ev.kind = kind;
        ev.reporter_index1 = reporter_index1;
        ev.order_kind = order_kind;
        world_.telegrams->push_raw(ev);
    }
    // The starting/completed/failed/waiting family skips auto-issued hosts
    // (retail reactions ride the current order's GOAL stack — no new order,
    // no report; police escorts are auto too).
    static bool telegram_order_reportable(const Order& o) {
        return (o.flags & kOrderAutoIssued) == 0;
    }
    // Business-acquisition family: settle-at-
    // arrival ports of the exec + scheduler-sweep pairs.
    void settle_buy(std::size_t buyer_index, EntityStore& entities, const Order& o);
    void settle_run(std::size_t runner_index, EntityStore& entities, const Order& o);
    void settle_deliver(Entity& e, EntityStore& entities, const Order& o);
    void settle_setup(std::size_t builder_index, EntityStore& entities,
                      const Order& o);
    void apply_protection_level(Entity& e, const Order& o);
};

}  // namespace goc::core
