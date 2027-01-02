// Justice pipeline — deep-RE parity port:
// crime events (0x48 objects, police +0xF8 / FBI +0x138 dockets) -> witness
// sweep -> investigation details -> the COURT-CASE machine (0xC records keyed
// by crime SERIAL at city+0x6F20: interrogation -> adjourn -> trial -> verdict
// over ~9-13 weeks) -> the exact verdict inequality (04 §6.4) -> convicts
// removed from gang, then PERMANENTLY world-removed two court passes later
// (0x485030 stage 3; 04 §6.5:
// there is no sentence-length countdown in the original; the Crime.xtx
// `sentence` column is only a raid/AI weight).
//
// Also here: the FBI department state (op records fbi+0x170 armed by
// low-loyalty convictions and consumed as pre-solved leader-arrest raids,
// per-gang pressure dwords +0x190, street wanted threshold suspicion >
// 200+rng%64, arrest-on-sight at >10 cop-kills), the prisoner hold/release
// pass, tax-evasion filings from held accountants (row 37), and the
// chief-bribe corruption channel (04 §9: no favour words).
//
// Staging notes (documented deviations from the original):
// - Squad/detail OBJECTS are not modeled; investigation assignment is a
//   per-crime {investigator skill, weeks} pair fed by the world's weekly
//   former pass (04 §4.1) and the "out of time" drop lives in the docket
//   pass (0x580360 Detail_WeeklyWork shape).
// - Officials: tag-22 attorneys carry the retail +0x70 PROSECUTOR-SKILL
//   byte in Entity::stealth (authored s22 values 140..253; minted
//   replenish attorneys roll 128+rng%128 = the retail 0x4FBDC0 tail) —
//   the verdict roll reads it (the old
//   "judge.skill" transcription was the ATTORNEY read). Judges (tag 21)
//   and jurors (tag 16) carry no skill byte (the judge's authored +0x80
//   u8 has no recovered reader); official_skill() remains the id-derived
//   64..191 stand-in for legacy-save officials with stealth 0. (lane
//   LAW2): the verdict's per-gang channel is the person +0x18 hostility
//   (Entity::attitude_hostility, 0x5A2AB0) of the jurors and the D.A.; the
//   old recode-only Entity::official_favor is gone.
// - The FBI heat bytes (+0x15E/+0x162/+0x166) are not modeled
//   settled them INERT in retail: their pass 0x4F4C60 runs
//   weekly (the post-rollover driver 0x7669D0 phase 0, not daily; +0x15E :=
//   +0x162, +0x162 := 0, streak +0x166 = 5 while both >= 2 else -1), and
//   +0x162 has no writer besides the ctor zero 0x4F36C0 / the section-10
//   load 0x4467F0 / that shift, nor +0x166 a reader. The op/pressure
//   tables are the live FBI state.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "data/gangs.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/police/fbi_pool.h"
#include "core/rng/rng.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"

namespace goc::core {

// Crime state bits0-4 of +0x14 (04 §1.5). 7 = post-court hold: the case
// record closed, the crime waits one week for the delete pass.
enum class CrimeState : std::uint8_t {
    Pending = 1, Investigating = 2, Dropped = 3, Solved = 4, InCourt = 5,
    Deleting = 6, Concluded = 7,
};

struct CrimeEvent {
    std::uint32_t serial = 0;
    std::uint8_t order_type = 0;    // Crime-table row (order kind id, +0x06)
    CrimeState state = CrimeState::Pending;
    std::uint8_t owner = 0;         // +0x20: 0 = police docket, 1 = FBI docket
    int suspicion = 0;              // +0x24 case VALUE (grows 25%/witness;
                                    // feeds the verdict + dispatch rolls)
    int grace = 0;                  // +0x28: steps down once a pass (0x723FC0 LABEL_143, a drop
                                    // inside the pass included); the docket deletes a Dropped
                                    // crime found at 0
    int gang = 15;                  // lead-suspect gang (+0x40; 15 = none)
    std::uint16_t col = 0, row = 0;
    std::vector<std::uint32_t> suspects;    // entity index + 1 (cap 10)
    std::vector<std::uint32_t> witnesses;   // entity index + 1 (cap 6)
    int court_weeks = 0;            // legacy v4-save field (machine unused)
    bool cop_victim = false;        // murder of a police/FBI victim: the
                                    // suspects' cop-killer +2/-1 bookkeeping
    // ---- case-phase fields (04 §1.5 raw +0x2C..+0x3C) ----------------------
    int investigator_skill = -1;    // assigned detail's interrogation skill
                                    // (+0x2C; -1 = none, state 2 reverts to 1)
    int investigation_weeks = 0;    // detail work countdown ("out of time")
    // ACB1: +0x2C's detail as a person. Retail's is the investigation squad (police +0x158
    // list, class 0x12; its +0xC0 names this crime, 0x576B30); the recode's detail is the
    // officer the former drafts (entity idx+1; 0 = none). Task 34 bribes him and 0x75F940's
    // class-0x12 arm drops this crime (0x406276). GOCS v116 tail.
    std::uint32_t investigator_index1 = 0;
    // The order the details were formed in (0x576B30 tail-appends each squad to the
    // police list +0x158, 0x435B60). Task 34 (a) walks that list; the docket's order is not it
    // when an earlier-filed crime gets its detail in a later pass. 0 = no detail. GOCS v167.
    std::uint32_t detail_seq = 0;
    std::uint32_t judge_index1 = 0;     // +0x30 assigned judge (entity idx+1)
    std::uint32_t attorney_index1 = 0;  // +0x34 prosecuting attorney
    // +0x3C {keeper} pairs, target 12. (lane gapmisc r3, GOCS v281): retail's
    // jurors are the class-15 keepers of city+0x27C (0x723FC0 case 4, the +0x288 count), not civilians:
    // an entry is the keeper's CELL, grid cell index + 1 (JusticeSystem::juror_pool), 0 none; a test
    // rig's pool (rig_juror_pool) has kJurorRigBase + k + 1. A pre-v281 save held tag-16 entity indices
    // (re-seated at load, save_state.cpp).
    std::vector<std::uint32_t> jurors;
    // (GOCS v55). +0x14 bits 5-6: the ctor 0x722DF0 sets 2 and the
    // weekly 0x723DA0 steps it down, so a crime prints in exactly the paper
    // of the week that filed it (the 0x598140 / 0x599520 gate `& 0x60`).
    std::uint8_t decay = 2;
    std::uint32_t victim_index1 = 0;   // +0x44 retained target (entity idx+1)
    // The event log's tip list (stats+0, 0x43AED0 add, 0x43B130 age, freed at
    // age 8): 0 = not listed, else age + 1 (0x43B2E0 tests membership).
    std::uint8_t tip_age = 0;
};

// 0x724D50 (thunk 0x405FE7): the crime has a suspect of faction g (+0x84 & 0x1F; the recode's
// kept faction of a convict: `convicted && crime.gang == g`).
inline bool crime_has_suspect_of(const CrimeEvent& c, int g, const std::vector<Entity>& all) {
    for (const std::uint32_t s1 : c.suspects)
        if (s1 > 0 && s1 <= all.size() &&
            (all[s1 - 1].gang == g || (all[s1 - 1].convicted && c.gang == g)))
            return true;
    return false;
}

// 0x723BB0 (thunk 0x402DAB) on crime c: witness w1's slot removed (the later ones shift down;
// the first match only), the case value cut by a fifth (+0x24 += +0x24 / -5), his +0x64 bit
// 0x10000 cleared (the recode reads that bit as "listed in some crime") and 0x403139 =
// 0x5DDD50 on him (@0x723C27): +0x64 &= ~0xE000, the D.A. bribe's witness mark
// (Entity::case_witness_mark). False when he is not listed. `all` may be null (no store).
inline bool strike_witness_723BB0(CrimeEvent& c, std::uint32_t w1, std::vector<Entity>* all) {
    for (std::size_t j = 0; j < c.witnesses.size(); ++j) {
        if (c.witnesses[j] != w1) continue;
        c.witnesses.erase(c.witnesses.begin() + static_cast<std::ptrdiff_t>(j));
        c.suspicion += c.suspicion / -5;
        if (all && w1 > 0 && w1 <= all->size()) (*all)[w1 - 1].case_witness_mark = 0;
        return true;
    }
    return false;
}

// Court-case record (0xC, ctor 0x484500; city+0x6F20 list — 04 §1.6).
struct CourtCase {
    std::uint8_t state = 0;    // 0 interrogation, 1 trial, 2 adjourned,
                               // 3 verdict/closing (dbg page 0x61D160)
    std::uint8_t timer = 4;    // week timer (ctor 4)
    std::uint8_t docket = 1;   // 1 = crime lives in the police list, 0 = FBI
    std::uint8_t verdict = 0;  // 1 acquitted, 2 guilty, 3 void/no-case
    std::uint32_t crime_serial = 0;
    // ACB1: +8, "a gang AI's 40 A Case holds this record" (ctor 0x484500 zeroes it; task 34
    // 0x4B2E90 sets it when it adopts the 40 @0x4B31B6 / @0x4B329E, the 40 0x4B2150 clears
    // it when it ends @0x4B2E5A). GOCS v116 tail.
    std::uint8_t ai_taken = 0;
};

// FBI per-gang operation record (fbi+0x170 {u8 kind, u32 value} — the
// biggest financial crime the FBI can pin on the gang; armed by court
// convictions (04 §6.3), consumed by the weekly leader-raid (04 §8.4)).
struct FbiOpRecord {
    std::uint8_t kind = 0;
    std::int32_t value = 0;
};

// FBI department state (game[168], 04 §1.2): the op records and the
// per-gang pressure dwords (+0x190) added to investigation success rolls.
// +0x190 is written ONLY by the weekly 0x4F5860 engine — it holds
// THIS week's gang-suspicion rise (0 when the illegal lane is negative),
// read by next week's racket-branch investigation roll.
struct FbiState {
    PerGang<FbiOpRecord> ops{};        // fbi+0x170
    PerGang<std::int32_t> pressure{};  // fbi+0x190
    // The department's ZEAL byte fbi+0x04 — the addend of the
    // street-crime investigation roll, the accountant flag, the racket
    // roll, 0x4F6220's manager bar and the 0x4F6750 crackdown (0x4F5AE0
    // `*(u8*)(this+4)`). A scenario/save load takes the authored first byte
    // of the section-10 tag-34 walk (0x4467F0 -> 0x44AB30 reads 1 byte into
    // dept+4); a replaced chief rolls 128 + rand%80 (0x4F80D0 -> 0x4F3CE0).
    // 0x4F80D0 is the chief's vt+0x30: it news a fresh 0x1A8
    // dept, swaps game[168] and re-parents the four agent lists.
    // reached through his vt+0x90 by a strike on his building, seen live.
    // 156 = the modal stock value (Scene1/4/7/8/9), the World-less default.
    std::uint8_t zeal = 156;
    // fbi+0x16C — the 0x4F6750 payroll crackdown latch: a week that
    // counts more than 100 police officers on any gang's payroll arms it,
    // the next week's pass disarms it and culls the lawyers' lists. GOCS
    // v34 tail (e).
    bool payroll_crackdown = false;
    // The agent pool +0xD8 (count +0xE4 = pool.size(), list order; draws take one with
    // rand(0x158) % count, disbands append at the tail) and the live investigation details
    // +0xB8 in list order. GOCS v196 tail.
    std::vector<FbiAgent> pool;
    std::vector<FbiDetailRec> details;
    std::uint32_t next_detail_id = 0x80000001u;   // FbiDetailRec::id fountain
    std::uint32_t mint_detail_id() { return next_detail_id++; }
};

// One investigation squad of the department's +0x158 list as the weekly arm of 0x7425E0
// sees it (the head is the squad's +0x70 officer; `crime_serial` its +0xC0, 0 = none).
struct InvestigationSquadRef {
    std::uint32_t head_index1 = 0;
    std::uint32_t crime_serial = 0;
};

struct JusticeWeekly {
    int dropped = 0;
    int squealed = 0;          // interrogation-stage squeals (adjournments)
    int to_court = 0;          // crimes promoted to state 5 this pass
    int convictions = 0;       // guilty verdicts applied to suspects
    int acquittals = 0;        // cases closed with verdict 1
    int releases = 0;          // prisoners released home by the dept pass
    int removed = 0;           // convicts world-removed (CourtCase_Delete)
    int fbi_ops_armed = 0;     // informant convictions arming +0x170 records
    int fbi_ops_consumed = 0;  // leader-arrest raids filed from op records
    int tax_filings = 0;       // row-37 crimes filed from held accountants
    int street_wanted = 0;     // FBI street-flagging wanted writes
    int squad_solved = 0;      // Police crimes solved by their squad (0x7425E0)
    int fbi_solved = 0;        // F.B.I. crimes solved by their detail (0x580360)
    std::uint8_t human_bosses_convicted = 0;   // Bit per gang
    bool human_boss_convicted = false;   // human tag-31 guilty verdict
    int human_boss_sentence = 0;   // sentence/10 clamp 1..52 (outcome pick
                                   // only — no jail term exists, 04 §11.1)
    // Pipeline instrumentation: filings since the last
    // weekly + the end-of-pass docket/custody snapshot, so the always-on
    // `justice:` digest line can expose stage starvation at a glance.
    int filed = 0;             // crimes filed since the last weekly tick
    int witnessed = 0;         // ...of which carried >= 1 witness
    int dk_pending = 0;        // docket snapshot AFTER the pass, by state
    int dk_investigating = 0;
    int dk_solved = 0;
    int dk_in_court = 0;
    int cases_open = 0;        // live court-case records after the pass
    int in_custody = 0;        // persons banked at the stations right now
    int judges = 0;            // live bench (tag 21 / tag 22) — court opens
    int attorneys = 0;         // need one of each (04 §5 state 4)
    // Stage 3: the F.B.I. custody walk 0x4F4340 (prisoner_pass).
    // fbi_walked: every man it took, whose current goal +0x54 it deleted (the World drops
    // his current order); fbi_sent_home: the ones it moved to their +720 (vt+4 = 0x5D1E50,
    // a setPos), which the World re-seats on the map.
    std::vector<std::uint32_t> fbi_walked;
    // The heads of the investigation squads whose weekly ended (their +0xC0 := 0 or the
    // crime in state 3): the World disbands them (0x7425E0 LABEL_178).
    std::vector<std::uint32_t> investigation_disband;
    std::vector<std::uint32_t> fbi_sent_home;
    // The on-map men the walk set down at the F.B.I. station point (a named gang
    // command): the World cancels his walk leg so the executor re-plans his order from there.
    std::vector<std::uint32_t> fbi_stationed;
    // (lane LAW2): with set_defer_release(true) (the World), the guilty verdict
    // leaves each convict's gang to the World, which runs the gang release 0x6D87A0
    // (0x485030 @0x485317 `call sub_40819D`; World::release_gang_member) for every index here
    // (entity index + 1), in verdict order.
    std::vector<std::uint32_t> convicted_index1;
    // (lane LAW2): convicts 0x4849C0 removed who were not at a station (vt+8 on
    // every jailed-list suspect, held or not); the World drops their orders and walk.
    std::vector<std::uint32_t> removed_at_large;
};

// A queued constable response; the World drains it per tick and sends the
// nearest idle constable at the man. S22: no live producer.
// The filing and the fire event queued one, citing 0x7224D0 and 0x40466F;
// those are the molotov's street burst (vt+0x90 setOnFire) and
// Sound_PlaySample46At. Retail's police take a man through their own stimulus
// (vt+0x5C 0x516450 codes 0 / 0x0A); its senders are not read.
struct CrimeAlert {
    std::uint16_t col = 0, row = 0;
    std::uint32_t perp_index1 = 0;   // entity index + 1
};

// The 0x576B30 detective draw — the index (into
// `pool`, searched from `from`) of the officer minimising the 0x578500
// comparator |R - res_o(g)| + |R - o+0x70|, the first minimum in pool order;
// res_o = (hostility[g] - fear[g] + 256) >> 1 (0x5A4400), o+0x70 =
// police_stats[0]. R is the department's own 0x5A4400 toward the crime
// gang (the caller passes the chief sub-object's res(g), 128 for a gang
// outside 0..3). pool.size() when nothing is left.
std::size_t pick_detective(const std::vector<std::size_t>& pool, std::size_t from,
                           const std::vector<Entity>& all, int gang, int R);

class JusticeSystem {
public:
    // (3): the court pick of a judge (tag 21, list city+0xE4) or a D.A. (tag 22, list
    // city+0x104): 0x723FC0 (and), the verdict
    // roll's 0x7252A0. Returns the entity index + 1 (0: none) and bumps his caseload word for
    // `gang` (the crime's +0x40).
    static std::uint32_t pick_official(EntityStore& entities, std::uint8_t tag, int gang);
    // Test hook: the 0x4849C0 delete.
    void debug_case_delete(CourtCase& cc, EntityStore& entities, JusticeWeekly& out) {
        case_delete(cc, entities, out);
    }
    void set_crime_table(const data::CrimeTable* t) { crimes_table_ = t; }
    void set_constants(const data::GameConstants* c) { constants_ = c; }
    // One agent's weekly 0x5D1EC0 (the 0x609CF0 gate on his home and the 0x606FF0(9)
    // re-pick), which needs the grid and the movement system: the World installs it. It runs on
    // each detail at the head of 0x580360 (@0x580380) and on every pool agent (0x4F4340
    // @0x4F464F-@0x4F46CE). Without one (a bare JusticeSystem) nobody takes a draw.
    using FbiAgentWeekly = std::function<void(FbiAgent&, IRng&)>;
    void set_fbi_agent_weekly(FbiAgentWeekly f) { fbi_agent_weekly_ = std::move(f); }
    // 0x4F5AE0's state-4 arm (a docket crime in state 4 -> 0x4F6ED0, the raid
    // dispatch, on the crime and nothing else). The World binds it: the pool draw, the occupant
    // flagging and the visible muster are its.
    using FbiRaidDispatch = std::function<void(const CrimeEvent&, IRng&)>;
    void set_fbi_raid_dispatch(FbiRaidDispatch f) { fbi_raid_dispatch_ = std::move(f); }
    // The World's half of 0x4F4340's details walk (the held captive's delivery,
    // 0x580360), run between the police weekly's pass (0x56D5E0 incl. its docket) and the details'
    // own weeklies, where retail has it.
    using FbiDetailDelivery = std::function<void()>;
    void set_fbi_detail_delivery(FbiDetailDelivery f) { fbi_detail_delivery_ = std::move(f); }
    // (a, b): a raid detail disbands at every F.B.I. weekly (0x580360 @L455: its
    // goal is not the investigation's), and the agents on the street, its visible squad, go with it
    // (their records go back to the pool). 0x580360 releases the car too.
    using FbiRaidRelease = std::function<void(const FbiDetailRec&)>;
    void set_fbi_raid_release(FbiRaidRelease f) { fbi_raid_release_ = std::move(f); }
    // 0x6071E0 on the witness sweep's centre (a copy of the criminal's
    // Pos6, 0x4DB700 @0x4DBB25) when he stands in a building (types 1, 3..11), which needs the
    // movement system's door tables: the World installs it. Without one (a bare JusticeSystem)
    // the centre stays on the criminal and no draw is taken.
    using WitnessDoor = std::function<void(int& col, int& row, int& sub_x, int& sub_y, IRng&)>;
    void set_witness_door(WitnessDoor f) { witness_door_ = std::move(f); }
    // The city grid the FBI docket dispatch reads for the kind >= 44
    // racket branch (0x4F5AE0: the crime cell's GetType and its
    // vt+0xA8 occupier). The World re-binds it before each weekly pass.
    void set_grid(const CityGrid* g) { grid_ = g; }
    // The jury pool city+0x27C (0x723FC0 LABEL_31-LABEL_51, count +0x288): every
    // class-15 keeper's cell, as World::keeper_crime_drift walks them (a business master with a keeper
    // and no gang host, or a soup kitchen), in grid order (REDUCTION: retail's list order is the keepers'
    // creation order). Entries are `grid cell index + 1`. A rig (tests, no grid keepers) replaces it.
    static constexpr std::uint32_t kJurorRigBase = 0x40000000u;
    std::vector<std::uint32_t> juror_pool() const;
    // 0x5A2AB0(g) on the juror: the keeper's +0x18[g] hostility toward the gang (0 for g >= 4, and for
    // an entry whose cell no longer holds a keeper).
    int juror_hostility(std::uint32_t ref, int g) const;
    // The entry's cell holds a class-15 keeper now (0x724770's per-juror life-state test; a rig entry
    // always does).
    bool juror_seated_ok(std::uint32_t ref) const;
    // Test rigs: a pool of `n` jurors of hostility 128 toward every gang (a live city holds its keepers).
    void rig_juror_pool(std::size_t n);
    // Pre-v281 saves: a jury of tag-16 entity indices becomes the same count of keepers (no draw).
    void reseat_legacy_jurors();
    void rig_juror_hostility(std::uint32_t ref, int g, std::uint8_t v);
    // (lane LAW2): the World releases convicts itself (JusticeWeekly::
    // convicted_index1); standalone, the verdict applies the release's loyalty toll and
    // clears the gang as before.
    void set_defer_release(bool on) { defer_release_ = on; }
    // Each gang's command object (entity index + 1; the World's
    // boss latches), retail's class 30, which the recode spawns as raw_tag 31.
    void set_gang_commands(const PerGang<std::uint32_t>& c) { commands_ = c; }
    const PerGang<std::uint32_t>* gang_commands() const { return &commands_; }
    // Each gang's list snapshot (0x6D93B0's walk order, entity indices;
    // World::gang_snapshot_6d93b0), set before the weekly. A man it lacks is walked after it in
    // store order.
    void set_gang_walk_order(PerGang<std::vector<std::uint32_t>> w, GangSlots slots) {
        walk_order_ = std::move(w);
        walk_slots_ = slots;
    }
    const std::vector<CrimeEvent>& crimes() const { return crimes_; }
    std::vector<CrimeEvent>& crimes_mutable() { return crimes_; }
    // The next formation stamp (never 0); the clock is saved (GOCS v167).
    std::uint32_t next_detail_seq() { return ++detail_clock_; }
    std::uint32_t detail_clock() const { return detail_clock_; }
    void set_detail_clock(std::uint32_t v) { detail_clock_ = v; }
    // The Crime.xtx row of a kind (the case price reads its +0x0D).
    data::CrimeRow crime_row(int order_type) const { return row_for(order_type); }
    const std::vector<CourtCase>& court_cases() const { return court_cases_; }
    // ACB1: 0x484670 (thunk 0x404DA9) as the gang AI calls it from tasks 34 / 40: the
    // verdict roll itself, RNG draws and the missing judge / D.A. pick included.
    int verdict_roll(CourtCase& cc, CrimeEvent& crime, EntityStore& entities,
                     std::vector<struct GangDef>* gangs, IRng& rng);
    // The type-9 press records (0x438C80, deduped by person): who
    // the custody insert took this week and the crime that named him.
    struct NewsArrest {
        std::uint32_t person_index1 = 0;
        std::uint32_t crime_serial = 0;
    };
    std::vector<NewsArrest>& news_arrests() { return news_arrests_; }
    const std::vector<NewsArrest>& news_arrests() const { return news_arrests_; }
    // Stage 3: the F.B.I.'s custody list (+0xB0, the detail's
    // +0x8C + 0xF8), entity index + 1 in list order. 0x585CB0's tag-30 arm appends the held
    // command (unless he is on it); the F.B.I. weekly 0x4F4340 walks it (prisoner_pass).
    // GOCS v100.
    std::vector<std::uint32_t>& fbi_custody() { return fbi_custody_; }
    const std::vector<std::uint32_t>& fbi_custody() const { return fbi_custody_; }
    // Lane squads r4 (5): the gang commands on the police station list
    // (the force's +0xF8, 0x434960). The squad weekly 0x7425E0 appends a held command (its goal-32
    // captive) when a police docket crime names him and sets him down ON THE MAP at the station
    // (vt+4 = 0x5D1E50: no custody, held_standing stays); the police walk 0x56D5E0 then judges
    // him with the other prisoners (prisoner_pass). Entity index + 1, list order. GOCS v252.
    std::vector<std::uint32_t>& police_commands() { return police_commands_; }
    const std::vector<std::uint32_t>& police_commands() const { return police_commands_; }
    // The 0x407BBC > 200 sites: the victim tips the police off. Files the
    // crime, then +5 case value and the tip list (0x4C64C0, 0x4DD6A0,
    // 0x4CD730, 0x4DD9C0, 0x4DE030: `+0x24 += 5; 0x43AED0(serial)`).
    std::uint32_t file_tipped_crime(int order_type, EntityStore& entities,
                                    std::size_t perp_index,
                                    std::uint32_t victim_index1,
                                    std::uint16_t col, std::uint16_t row,
                                    const CityGrid* grid, IRng& rng);
    // 0x43B130 at the head of the paper: every listed crime ages one week.
    void age_news_tips();
    std::vector<CourtCase>& court_cases_mutable() { return court_cases_; }
    void clear();

    // fileCrime port (0x4DB700, p4 spec §6): victim-suppression rules,
    // suspect heat (only Crime rows above 59 heat anyone — the
    // perpetrator and his +0x114 team, i.e. the persons whose
    // head_index1 names him), witness sweep with the stealth
    // shedding, cap 4.
    // `victim_index1` 0 = no victim entity. Returns the serial (0 =
    // suppressed). Murder (kind 26) of a police victim adds +2 to every
    // suspect's cop-killer counter (person +0xA0 low 5 bits, 04 §1.7).
    // NOTE (04 §11.4): filing never sets the wanted flag — wanted comes from
    // squeals, going-to-court, FBI thresholds, raids and op-arrests.
    std::uint32_t file_crime(int order_type, EntityStore& entities,
                             std::size_t perp_index, std::uint32_t victim_index1,
                             std::uint16_t col, std::uint16_t row,
                             const CityGrid* grid, IRng& rng);

    // THE weekly justice pass, in the original's order (02 §6 steps 25-26):
    //   PoliceForce_Weekly 0x56D5E0: the force blend (World::police_force_toward_chief) -> the squads' weeklies (0x7425E0) ->
    //   prisoner walk -> docket pass (dedupe / grace / court pipeline 0x723FC0) ->
    //   FBI_Weekly 0x4F4340: custody walk + docket pass -> raid planner 0x4F5AE0
    //   (op consumption, accountant flags, street wanted/arrest-on-sight) ->
    //   court-case sync 0x484CF0 + state machine 0x485030 + verdicts.
    // `gangs` supplies HQ positions, human flags, ledgers (accountant
    // evidence) and the retained attorney/accountant member slots.
    // 0x654C50 L1413. No docket, cases or investigations yet.
    void begin_generated_city(EntityStore& entities, std::vector<GangDef>& gangs, IRng& rng) {
        JusticeWeekly out{};
        fbi_pool_weekly(rng);
        fbi_weekly_plan(entities, &gangs, out, rng);
    }
    JusticeWeekly weekly_tick(EntityStore& entities,
                              std::vector<struct GangDef>* gangs, IRng& rng);

    // The FBI gang-suspicion engine 0x4F5860, once per gang 0..3 —
    // retail runs it after the four finance cores (0x65FA00, i.e.
    // after the FBI weekly), so the World calls it after the justice weekly:
    // the op it arms is consumed by NEXT week's leader-raid step and the
    // pressure it writes feeds next week's investigation roll. `week` = the
    // finance pass's closed ledgers (+0x4F0 legal / +0x4F4 illegal);
    // `opponents` = the city+0x25BD AI-difficulty byte.
    void fbi_gang_suspicion_weekly(std::vector<struct GangDef>& gangs,
                                   const std::vector<struct GangLedger>& week,
                                   const EntityStore& entities, int opponents, int ignored_percent = 100);

    // The number of live (pending/investigating/solved/court) crimes
    // charging `gang`.
    int open_crimes_against(int gang) const;

    // Custody insert (0x580360 / 0x40829C): solve open crimes naming this
    // suspect — including duplicates naming the same person (0x578A30
    // cross-match, 04 §11.6).
    // No executor calls it any more. Retail's cuffs and
    // station banks solve nothing (0x746950 case 3, 0x583DC0 case 3); a police crime is
    // solved only by its investigation squad's weekly roll (police_investigation_weekly,
    // 0x7425E0). It stays as the fixtures' solve, and like both retail solves it refills
    // the crime's +0x28 window (0x724750).
    void mark_suspect_captured(std::uint32_t suspect_index1);
    // the half of the custody insert alone: the type-9 press record 0x438C80 on the
    // person's lowest-state crime, police docket (0x578A30) first, then the F.B.I.'s
    // (0x4F7FC0), deduped by person. Returns that crime's serial (0 = none names him). The
    // raid's tag-30 arm (0x585CB0) books it with no crime solved.
    std::uint32_t book_press_arrest(std::uint32_t suspect_index1);
    // The three pieces of the F.B.I. detail's weekly
    // delivery 0x580360. police_docket_crime is 0x578A30 alone (thunk 0x40466A,
    // ecx = the police, city +0x29C): the police docket's crime naming the person, the lowest
    // state first, no state filter; its serial, 0 = none. add_case_suspect is 0x723A10 (thunk
    // 0x402815) on the crime with that serial: below 10 suspects the person is appended (no
    // duplicate check) and the crime's +0x40 takes his faction (+0x84 & 0x1F: his gang, or 15);
    // a serial no record holds any more adds nothing. book_press_record is 0x438C80 (thunk
    // 0x40486D) on a given crime, deduped by person like book_press_arrest.
    std::uint32_t police_docket_crime(std::uint32_t person_index1) const;
    // 0x4F7FC0 (thunk 0x402DA6, ecx = the F.B.I., its docket
    // +0x138), the F.B.I. docket's twin of 0x578A30: the crime naming the person, the lowest
    // state first (strict <, so the first of that state in list order), no state filter; its
    // serial, 0 = none. The detail's station bank 0x583DC0 case 3 books its press record.
    std::uint32_t fbi_docket_crime(std::uint32_t person_index1) const;
    void add_case_suspect(std::uint32_t serial, std::uint32_t person_index1, int faction);
    void book_press_record(std::uint32_t person_index1, std::uint32_t serial);

    // 0x668AD0 (thunk 0x405CEA), run by a held man's release
    // callback (person +0x84 bit 7 set) once his gang has let him go. `man_index1` is
    // the released man, `faction` his +0x84 low five bits at the call (15 after the
    // hood callback 0x6F9300, his old gang after the accountant's 0x4C0A20 / lawyer's
    // 0x760170). It walks the police then the F.B.I. docket: the first event that
    // lists him loses him, and a state 1-4 event is split (a state-7 copy naming him,
    // with a guilty court record at the closing stage) while a state-5 event's court
    // record is closed guilty; suspects of his faction are made wanted. Returns the
    // employed suspects (index + 1, list order) of the event it ended on; the caller
    // releases each from his gang with bit 7 cleared.
    std::vector<std::uint32_t> held_man_released(std::uint32_t man_index1, int faction,
                                                 EntityStore& entities);

    // Investigation-former hook (04 §4.1 0x576B30): assign a detail to a
    // pending crime -> state 2 with the detail's interrogation skill and the
    // Crime.xtx investigation-week budget. Returns false if the crime is
    // not pending.
    bool assign_investigator(std::uint32_t serial, int skill);

    // The crime's +0x28 byte as the ctor 0x722DF0 seeds it
    // and 0x724750 (thunk 0x401C8A) refills it: the Crime row's investigation column
    // (game + 5880 + 32 * kind + 0x0F). CrimeEvent::grace carries +0x28 in every state; 4
    // when no Crime table is installed (the World-less default file_crime already uses).
    int crime_window(int order_type) const;

    // The crime weekly 0x723DA0's kind switch (+0x06; the
    // jumptable @0x723DC3-@0x723DEF). True for the kinds it hands 0x723FC0 (the case pipeline
    // and the +0x28 countdown): 0, 3-29, 31-37, 41 and 44-60. The others (1 guard business,
    // 2 own business, 30 wait, 38 employ police, 39 go straight, 40 run for office, 42 go back
    // to crime, 43 drop out, and anything above 60) return after the head: the decay step and
    // the 0x724770 prune. Kinds 44-57 run 0x723E50 first (racket_crime_weekly).
    static bool crime_kind_weekly(int order_type);

    // Pending alert queue (drained by the World's response pass).
    std::vector<CrimeAlert>& alerts() { return alerts_; }

    // The recode-only dept / per-crime "favor" words and the weekly favor_blend are
    // gone (retail has no such field; 0x56D5E0's "blend" is the force walk, World::
    // police_force_toward_chief).
    // ACB1: the gang AI's court bribe is retail's task chain now (31 -> 34 Court Cases
    // 0x4B2E90 -> 36 Bribe 0x4B3970 -> the lawyer's kind-41 order 0x75F940, World); the
    // staged bribe_court (judge / most hostile juror) is gone.
    // Stable official skill byte (64..191) derived from the entity id
    // (stand-in for the +0x70 skill of judge/attorney persons).
    static int official_skill(std::uint32_t entity_id);

    // The chiefs stand on their building cell (POI city+9200
    // police, +9206 F.B.I.), registered as its occupier by 0x56CE80 / 0x4F3EA0. A blast
    // over a person in the cell runs vt+0x90, which on a chief is `jmp [eax+30h]`
    // (0x57A250 / 0x4F89D0): the replace-and-retire 0x578B40 / 0x4F80D0, which books
    // press types 10 / 11. Index 0 police, 1 F.B.I.; col -1 = no post.
    struct ChiefPost {
        int col = -1, row = -1;
        int sub_x = 48, sub_y = 48;   // The Pos6's sub bytes (section 2 +4 / +5)
    };
    void set_chief_post(int which, int col, int row, int sub_x = 48, int sub_y = 48) {
        chief_posts_[static_cast<std::size_t>(which & 1)] = {col, row, sub_x, sub_y};
    }
    const ChiefPost& chief_post(int which) const {
        return chief_posts_[static_cast<std::size_t>(which & 1)];
    }
    // The strike on a cell of the post's block and building class (0x6FD910 forwards a
    // type-8 event to the block's other parts). Queued for World's tick boundary.
    void chief_struck(int which) { chief_hits_ |= 1u << (which & 1); }
    unsigned take_chief_hits() {
        const unsigned h = chief_hits_;
        chief_hits_ = 0;
        return h;
    }

    // ---- FBI department state (04 §1.2) ------------------------------------
    FbiState& fbi() { return fbi_; }
    const FbiState& fbi() const { return fbi_; }

    std::uint32_t next_serial() const { return next_serial_; }
    void set_next_serial(std::uint32_t s) { next_serial_ = s; }

    // GOCS v14 (save lane): the weekly digest's filed/witnessed counters
    // are WEEK-SCOPED state — a mid-week load restarting them at zero was
    // the last deterministic digest echo after the hostility window landed
    // in the save (QA4 A/B: "justice: filed 1" vs "filed 0").
    int filed_since_weekly() const { return filed_since_tick_; }
    int witnessed_since_weekly() const { return witnessed_since_tick_; }
    void set_filed_witnessed(int filed, int witnessed) {
        filed_since_tick_ = filed;
        witnessed_since_tick_ = witnessed;
    }
    // FU1 (Graphs Crimes): gang g's +0x834, the week's filings of kinds 21 / 23..28 by
    // its employed men (0x4DB700 @0x4DB884). The stats sample reads it and the gang's
    // weekly process zeroes it (0x6D6070 @0x6D607E / 0x6D6860 @0x6D687F: World::run_ai_think /
    // run_human_turn_head, at Begin). Retail keeps it on the gang command and does not save it:
    // every load leaves it 0 (GOCS v118).
    std::int32_t gang_crimes_week(int g) const {
        return g >= 0 && g < kMaxGangs ? gang_crimes_week_[static_cast<std::size_t>(g)] : 0;
    }
    void set_gang_crimes_week(int g, std::int32_t v) {
        if (g >= 0 && g < kMaxGangs) gang_crimes_week_[static_cast<std::size_t>(g)] = v;
    }

    // The squads the police weekly's goal-33 arm walks (set by the World before the
    // weekly pass, list order), and the docket sort the investigation former opens with (0x576B30
    // L38: 0x57E890 over the police docket with 0x57A1E0's priority table).
    void set_fix_original_bugs(bool enabled) { fix_original_bugs_ = enabled; }
    void set_investigation_squads(std::vector<InvestigationSquadRef> v) {
        inv_squads_ = std::move(v);
    }
    void sort_police_docket(IRng& rng);
    // 0x723FC0 case 2: the state-2 crime whose investigator (+0x2C) is null or dying
    // goes back to state 1. A police crime's link is the squad head; an F.B.I. crime's the
    // recode's investigator_skill.
    bool investigator_lost(const CrimeEvent& c, const EntityStore& entities) const;

private:
    const data::CrimeTable* crimes_table_ = nullptr;
    const data::GameConstants* constants_ = nullptr;
    const CityGrid* grid_ = nullptr;   // Racket branch (set_grid)
    std::vector<PerGang<std::uint8_t>> rig_jurors_;   // rig_juror_pool
    PerGang<std::vector<std::uint32_t>> walk_order_{};   // set_gang_walk_order
    GangSlots walk_slots_{};                             // the game's gangs, with it
    PerGang<std::uint32_t> commands_{};   // set_gang_commands (a copy: a moved World keeps it)
    bool defer_release_ = false;                 // set_defer_release
    std::vector<CrimeEvent> crimes_;
    std::uint32_t detail_clock_ = 0;
    std::vector<CourtCase> court_cases_;
    std::vector<NewsArrest> news_arrests_;   // (GOCS v55)
    std::vector<std::uint32_t> fbi_custody_;   // Stage 3 (GOCS v100)
    std::vector<std::uint32_t> police_commands_;   // lane squads r4 (GOCS v252)
    std::vector<CrimeAlert> alerts_;
    std::uint32_t next_serial_ = 1;
    // Digest inputs: filings between weekly ticks (consumed + reset
    // by weekly_tick into JusticeWeekly.filed/witnessed).
    int filed_since_tick_ = 0;
    int witnessed_since_tick_ = 0;
    PerGang<std::int32_t> gang_crimes_week_{};   // FU1: gang +0x834 (not saved since v118)
    std::array<ChiefPost, 2> chief_posts_{};
    unsigned chief_hits_ = 0;
    FbiState fbi_;                                  // ops + pressure

    CrimeEvent* find_by_serial(std::uint32_t serial);

    data::CrimeRow row_for(int order_type) const;
    // Weekly sub-passes (04 §4 / §6 / §8).
    void prisoner_pass(EntityStore& entities, std::vector<GangDef>* gangs,
                       JusticeWeekly& out);
    // Stage 3: the F.B.I. weekly 0x4F4340's custody walk (+0xB0).
    void fbi_custody_walk(EntityStore& entities, std::vector<GangDef>* gangs,
                          JusticeWeekly& out);
    // 0x80 and 0x40 cleared on a suspect (0x485030 verdict 1, 0x724DD0): his cell opens at once and
    // the gang weekly that follows (0x6CFB30, 0x460300) takes him in at the headquarters.
    void free_suspect(EntityStore& entities, std::uint32_t idx1, const std::vector<GangDef>* gangs,
                      JusticeWeekly& out);
    void docket_pass(EntityStore& entities, const std::vector<GangDef>* gangs, std::uint8_t owner,
                     JusticeWeekly& out, IRng& rng);
    // 0x724DD0's arm for a crime deleted in state 3 (thunk 0x40381E,
    // both dockets' "Crime deleted"): its suspects' wanted bit 0x40 cleared.
    void release_dropped_suspects(const CrimeEvent& c, EntityStore& entities,
                                  const std::vector<GangDef>* gangs, JusticeWeekly& out);
    // The police investigation squad's weekly 0x7425E0, its
    // goal-33 arm (@0x742FE4-@0x74325F), over the police docket's Investigating crimes.
    void police_investigation_weekly(EntityStore& entities, JusticeWeekly& out, IRng& rng);
    std::vector<InvestigationSquadRef> inv_squads_;
    bool fix_original_bugs_ = false;
    // The F.B.I. detail's weekly 0x580360, its crime arm (LABEL_154,
    // @0x580DC4-@0x581002), over the F.B.I. docket's Investigating crimes.
    void fbi_investigation_weekly(EntityStore& entities, JusticeWeekly& out, IRng& rng);
    FbiAgentWeekly fbi_agent_weekly_;
    FbiRaidDispatch fbi_raid_dispatch_;
    FbiDetailDelivery fbi_detail_delivery_;
    FbiRaidRelease fbi_raid_release_;
    WitnessDoor witness_door_;
    void fbi_pool_weekly(IRng& rng);
    // 0x4DB700's witness sweep (@0x4DBA6B-@0x4DBB67: the 0x60AD60 ring
    // walk with the visitor 0x4DBD10) over the crime `ev` the criminal `perp` just filed.
    // False when no cell lies under him (the filer then skips its shed and trim).
    bool witness_sweep(CrimeEvent& ev, EntityStore& entities, const Entity& perp,
                       const CityGrid* grid, IRng& rng) const;
    // 0x723E50, the racket crimes' (kinds 44..57) own weekly arm, run by
    // 0x723DA0 @0x723DE0 ahead of 0x723FC0.
    void racket_crime_weekly(CrimeEvent& c, const EntityStore& entities, JusticeWeekly& out) const;
    void court_pipeline(CrimeEvent& c, EntityStore& entities, IRng& rng,
                        JusticeWeekly& out);
    void fbi_weekly_plan(EntityStore& entities, std::vector<GangDef>* gangs,
                         JusticeWeekly& out, IRng& rng);
    void court_case_sync(EntityStore& entities, std::vector<GangDef>* gangs,
                         JusticeWeekly& out, IRng& rng);
    void case_delete(CourtCase& cc, EntityStore& entities, JusticeWeekly& out);
    friend struct JusticeTestAccess;
    bool squeal_check(CrimeEvent& c, EntityStore& entities);
};

}  // namespace goc::core
