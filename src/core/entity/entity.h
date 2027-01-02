// Neutral entity model for the simulation. Mirrors the original's placed objects
// (buildings from section 5, mobile units/vehicles from section 15) but flattened to
// what the P2 skeleton needs: kind, owning gang, fine-grid position, and a type index
// (economics kind for buildings, unit-type for people/vehicles). Behaviour/AI is P4.
#pragma once
#include <algorithm>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "data/gangs.h"
#include "core/entity/vehicle_mover_state.h"

namespace goc::core {

// 9d: the per-vehicle animated part slots kept (stock types
// carry at most a handful; vehicle_aux.h clamps the type count here).
inline constexpr std::size_t kAuxParts = 8;

enum class EntityKind : std::uint8_t {
    Building,   // section-5 tag 24 (0x8C building anchor)
    Person,     // section-15 person tags (civilian/police/hood/gangster)
    Vehicle,    // section-15 vehicle tags
    Prop,       // street furniture / misc
    Unknown,
};

struct Entity {
    std::uint32_t id = 0;         // global id (dword_79D000 space) or 0 if none
    EntityKind kind = EntityKind::Unknown;
    std::uint8_t raw_tag = 0;     // original section tag (for round-trip / debugging)
    std::uint8_t source_section = 0;  // container section the record came from (5/15), roster_section() for a gang's men
    int gang = -1;                // owning gang 0..N-1, or -1 (neutral/civilian)
    std::uint16_t fine_col = 0;
    std::uint16_t fine_row = 0;
    std::uint16_t type_index = 0; // economics kind (buildings) / unit subtype (people)
    // Person sprite state: appearance row (PLACE13
    // w0 -> +0xC), facing (+0x0E), frame (+0x0F), anim row id (+89).
    std::int8_t sub_x = 0;        // signed sub-cell offset, world px (PLACE13 +8)
    std::int8_t sub_y = 0;
    std::uint16_t sprite_row = 0; // person: appearance row; vehicle: furniture type rec
    std::uint8_t facing = 0;
    std::uint8_t frame = 0;
    std::uint8_t detail = 0;      // furniture detail index (+0x11; vehicles)
    std::uint8_t anim_id = 0;     // row into the 101-entry anim bank
    // flags96 bit 7 as placed (the PCORE stream bit, or the
    // 0x610F50 roll on a spawned car). TrafficSystem::bind takes it; the live
    // value is TrafficSystem::Car::stop_bit.
    bool pcore_suppressed = false;
    // The base ctor 0x60FCA0's rand(0x2EB) as it lands in +0x54 (
    // `+0x54 ^= (+0x54 ^ 8 * r) & 0x78`, bits 3-6, the stop-short gap 0x617540 reads). Set by the
    // creator that drew it, consumed once by the fresh seat (TrafficSystem::bind /
    // TrafficMoverWorld::seat_614E10); the saved mover image carries the bits, this since v304. 0 for a
    // Authored list cars take the replacement nibble from their stream (0x610430).
    std::uint8_t ctor_gap54 = 0;
    // The PCORE's persistent trip target +0x12C (col, row; 0xFFFF = none). TrafficSystem::bind
    // copies it into Car::dest_*; 0x615B90 (the weekly re-seat) sets the vehicle down at it.
    std::uint16_t target_col = 0xFFFF;
    std::uint16_t target_row = 0xFFFF;
    // S2: the tag-12 / tag-13 PCORE's mover image as the stream carried it (0x610430);
    // TrafficSystem::bind seeds the car's VehicleMoverState from it. Null on every other record.
    std::shared_ptr<const VehicleMoverState> pcore_mover;
    // A: the +0x4B heading offset (signed; the VehicleScript player 0x613DC0 writes it, the
    // spawn / re-seat zero it, every stock vehicle loads 0). The facing +0x0E is
    // (heading +0x4A + heading_off) mod n (0x606050 / 0x5FA320 after the step, 0x605FE0 / 0x606100 /
    // 0x5FA3D0 at init / re-seat). The recode's movers write `facing` directly, so the heading +0x4A
    // of a road vehicle is derived: vehicle_heading() = (facing - heading_off) mod n.
    std::int8_t heading_off = 0;
    std::uint8_t anim_set = 0;    // Actions.xtx row (+88; 0 = standard)
    std::uint8_t action = 2;      // Actions.xtx column (+17; 2 = stand)
    // HOODREC skills (+0xAC array; gang persons): extortion/combat inputs.
    std::uint8_t stealth = 128;
    std::uint8_t intimidation = 128;
    std::uint8_t firearms = 128;
    // The Business (+0xAF, skill slot 3) and Organisation (+0xB5,
    // slot 9) bytes — the pair 0x627A20 prices the legal runner with
    // (20*(org+bus)/126+80), 0x6ED5C0 the front-hosted premises
    // (50*(org+bus)/126+80) and 0x4F6220 / 0x4F5AE0 bar the FBI with.
    // Section-15 HOODREC walks and the CharGen / Hoods.xtx hire rolls carry
    // them (0xAF = Business, +0xB5 = Organisation).
    // GOCS v34 tail (a).
    std::uint8_t business = 128;
    std::uint8_t organisation = 128;
    // The five HOODREC skill bytes the named channels
    // above do not carry — +0xAC Arson, +0xAD Fists, +0xAE Driving, +0xB1
    // Explosives, +0xB4 Knives (in that order). The 0x460A20 quote reads all
    // ten (hood_skills()). Section-15 HOODREC walks, the CharGen / Hoods.xtx
    // hire rolls. GOCS v38 tail (b), sparse.
    std::array<std::uint8_t, 5> skills_aux{128, 128, 128, 128, 128};
    // The ten skills in HOODREC order +0xAC..+0xB5 (0 Arson, 1 Fists, 2
    // Driving, 3 Business, 4 Stealth, 5 Explosives, 6 Intimidation, 7
    // Firearms, 8 Knives, 9 Organisation).
    std::array<std::uint8_t, 10> hood_skills() const {
        return {skills_aux[0], skills_aux[1], skills_aux[2], business, stealth,
                skills_aux[3], intimidation, firearms, skills_aux[4], organisation};
    }
    // The exact inverse of hood_skills() (0x4F2730 stores file column i, unpermuted, in
    // HOODREC byte +0xAC + i).
    void set_hood_skills(const std::array<std::uint8_t, 10>& s) {
        skills_aux[0] = s[0];
        skills_aux[1] = s[1];
        skills_aux[2] = s[2];
        business = s[3];
        stealth = s[4];
        skills_aux[3] = s[5];
        intimidation = s[6];
        firearms = s[7];
        skills_aux[4] = s[8];
        organisation = s[9];
    }
    // Law-enforcement stat quartet (+0x70..+0x73; tags 17-20 — the
    // section-15 tag-17/19 walk bytes):
    // [0] melee (>>5 CC defence) / interrogation (>>3), [1] firearm skill,
    // [2] ranged dodge (fire-formula defender class for tags 17/19),
    // [3] weapon id (1 rifle / 2 shotgun / 9 pistol in the stock scenes).
    // All-zero on non-police persons.
    std::array<std::uint8_t, 4> police_stats{};
    // Weekly wage $ (person word +0x7E), authored or hired; the weekly payroll
    // charges it. Section-15 records without an AO2 body carry 0.
    std::uint16_t wage = 0;
    // Carried money $ (person till +0x134): collections/runner profits bank
    // here and reach the gang treasury when the person returns to base.
    std::int32_t till = 0;
    // The crew head's illegal team box (person +0x180).
    // The order-result reports move a Collect / Extort member's till here
    // (0x4CDDA0 / 0x4D0F90 on the member's head +0xC0; the head's own till
    // via 0x49B0F0 / 0x49AE90), as does the kind 7/18/21 OrderTarget
    // handback 0x495770; the head's weekly remit 0x48E140 banks
    // it into the illegal lane +0x4F4 (minus the underpaid-greed cut) and
    // zeroes it. Nonzero across a rollover only for an arrested / dead
    // head (the remit gate). GOCS v51 tail, sparse.
    std::int32_t team_box = 0;
    // 9d (core/move/vehicle_aux.h): a road vehicle's animated
    // part state - count +0x18 (0xFF = not yet initialised from the type
    // record), phase bytes *(+0x1C), direction bytes *(+0x20).
    std::uint8_t aux_n = 0xFF;
    std::array<std::int8_t, 8> aux_phase{};
    std::array<std::int8_t, 8> aux_dir{};
    std::uint8_t aux_cursor = 0;   // +0x24: the next door 0x615410 tries
    // Lifetime pocketed skim $ (person +0x13C): an underpaid member's cut of
    // the remit (0x48E140/0x4C3AA0 greed rule) writes THIS WEEK'S pocketed
    // skim here — money that LEAVES the gang economy. Week-scoped, not a
    // lifetime sum: retail's remit prolog zeroes the +0x13C box every weekly
    // call (addendum). Stat only (no gameplay
    // consumer in the original); serialized in GOCS v14 (the
    // rider — retail carries the field in its save entity record).
    std::int32_t skim_kept = 0;
    // Gross receipts for the accountant (+0x138). Old saves kept only the cut.
    std::optional<std::int32_t> audit_takings = 0;
    void add_audit_takings(std::int32_t amount) {
        // The original adds the cash boxes as 32-bit words (0x48F6E7, 0x48F740).
        audit_takings = static_cast<std::int32_t>(
            static_cast<std::uint32_t>(audit_takings.value_or(0)) + static_cast<std::uint32_t>(amount));
    }
    // The accountant's 16-week evasion ring (person +0xB0 i32[16] + the
    // +0xF0 slot byte, accountant class): the accountant
    // weekly 0x4BEF30 advances slot = (slot+1)&15 and zeroes it ahead of
    // the levy, the levy skim 0x4BF180 writes the week's saved cut there.
    // 0x4BF160 counts the positive slots (the FBI's "evasion weeks"),
    // 0x4BF140 tests for any. Zero on every non-accountant; serialized
    // sparsely (GOCS v29 tail b).
    std::array<std::int32_t, 16> evasion_ring{};
    std::uint8_t evasion_slot = 0;
    // The accountant's Evade Tax toggle (person +0xF8, class 26: zeroed by the ctor
    // 0x4BED80 L25, written only by the Evade Tax button's 0x680530, read by the levy
    // 0x6CFB30).
    // It belongs to the man, not to the gang: a sacked accountant keeps it
    // (nothing in his own functions touches +0xF8) and a fresh one starts off. Saved sparsely
    // (GOCS v123).
    bool evade_tax = false;
    // The accountant's audited man (person +0xF4, class 26: zeroed by the
    // ctor 0x4BED80 L24) as entity index + 1 (0 = none). Written only by the Audit exec
    // 0x4C0780 ph2 (this[61] = the target); his weekly 0x4BEF30 clears it when the man
    // is no longer class 28 / 31 or not alive; read by report 723 (0x6004C0) and Panel D
    // (0x51F620). Saved as the man (0x4BF4E0, by id; GOCS v236 tail).
    std::uint32_t audit_target1 = 0;
    // Identity gender (the original's person identity bit0
    // bark gender = `entity flags & 1`, OnPersonDied `person+0x28 & 1`):
    // 0 = unauthored (voice consumers derive a deterministic stand-in, see
    // game/sound_events person_female), 1 = male, 2 = female. Additive;
    // loaders/citygen/editor author it; a run-time mint rolls it (Mobile_init2
    // 0x5A2CD0). Saved with the face tail (every person with a face).
    std::uint8_t gender = 0;
    // The person +0x24 face word written by the 0x666CC0
    // appearance pick (bits 0-5 HEAD id, 6-7 hair, 8-10 eyes, 11 nose, 12-14
    // mouth; core/entity/appearance.h). 0 = never rolled. GOCS v38 tail (d).
    std::uint32_t face_bits = 0;
    // The person-stream bytes (GOCS v37 tail, sparse):
    // +0xC4 carried weapon (0 unarmed; 1 rifle / 2 shotgun / 3 tommy
    // / 9 pistol / 10 twin pistols; writers Hood_SetWeapon 0x6F9970 via the
    // AI dispatch 0x6DBFE0, the hire 0x6D8D10 / death 0x6F84B0 /
    // return-to-base 0x4E0AB0 / 0x6F9950 zeroings). +0x9A wage
    // demanded (0x460A20 hire quote, 0x460300 weekly ratchet). +0x80
    // Intelligence (0x460640 roll, Hoods.xtx rec+0x01). The name
    // identity +0x28 bits 1-4 ethnic / +0x3C first / +0x3D surname index.
    // +0x3E/+0x3F the home cell (fine col/row) 0x4C3AA0 banks on.
    std::uint8_t weapon = 0;
    // A crew head's (tag 28/31) armory, the dwords
    // +0x184 twin pistols / +0x188 pistol / +0x18C shotgun / +0x190 rifle /
    // +0x194 tommy / +0x198 the non-gun type 5. Filled from the gang stock
    // by Give Weapon 0x683270 (Take 0x683530 the inverse); 0x494410 arms
    // the human gang's men from it; Person_DropWeapon 0x6F8D70 consumes it
    // ahead of the gang stock. Zero on everyone else. GOCS v38 tail.
    std::array<std::int32_t, 6> lt_armory{};
    // Team +0x19C, the Bomb count the team's last 0x4917D0 run left (0x5B9C00 /
    // 0x5BA630 read it for the book's stick move and the cancel's hand-back). GOCS v130.
    std::int32_t lt_bombs_counted = 0;
    // A team record's (tag 28) name, retail +352 (+0x160).
    // Promotion writes "<forename>'s Team" (0x499F80; "' Team" after a final 's'),
    // scenarios author it (the section-15 tag-31 +352 blob), the gang card edits it
    // (0x687170 / 0x687030, at most 50 chars). Empty = none (the card shows "No name").
    // GOCS v70.
    std::string team_name;
    std::uint16_t wage_demand = 0;
    std::uint8_t intelligence = 128;
    std::uint8_t ethnic = 0;
    std::uint8_t first_name = 0;
    std::uint8_t second_name = 0;
    // T1: +0x70 the nickname index, nicks[+0x70] (vt+0x78 0x461AF0 on the
    // person classes; the AO2 stream's byte 1, 0x44A350; a hire's Hoods.xtx nick). GOCS v75.
    // kNoNick (past the 216-name pool) = none: a non-AO2 class, a generated hire.
    static constexpr std::uint8_t kNoNick = 0xFF;
    std::uint8_t nick_name = kNoNick;
    // G2B (GOCS v88): a gang command's own name strings, +2036 / +2064 / +2050
    // (forename / nickname / surname), which his vt+0x70 / vt+0x12C / vt+0x74 (0x6DE960 /
    // 0x6DE980 / 0x6DE970) return. 0x6CBE10 copies them from the New Game blob for a named
    // slot (the human's), with +0x3C = +0x3D = +0x70 = 0; an unnamed slot's are the getters
    // of his rolled bytes, so the recode leaves them empty and reads the bytes. Set: the
    // name surfaces (person_name_parts) read them first.
    std::string name_first, name_nick, name_last;
    std::uint8_t home_col = 0;
    std::uint8_t home_row = 0;
    bool has_home = false;        // home authored (M-family person records)
    // The posted bit (person +0x150 bit 0) is stored as its CLEAR: Cell::runner_entity (retail's
    // occupier pointer) names the man, and this flag is set when retail clears the bit while the cell
    // still names him (0x4C3AA0 L67 at the weekly gate, 0x4CC360 L68 a refused Run, 0x525710 L162 a
    // man displaced) and cleared again by an install (0x525710 L649). Posted = named and not cleared
    // (World's posted_managers). GOCS v190 tail, sparse.
    bool post_cleared = false;
    bool buy_posted = false;   // 0x4CC470: +0x150 before the cell names him
    // 1 + the week he joined a gang (hire / Recruit; 0 = authored
    // or never). Legacy service fallback, GOCS v37 tail. The paper checks
    // actual +0x27C membership (0x59BAF0).
    std::uint32_t joined_week = 0;
    // +0x9D, weeks of service, the live byte. A
    // scenario person starts on his authored byte; the hire register 0x6D8D10 sets 100
    // (L33, @0x6D8D8B) on every hire path; the person ctors 0x460120 / 0x460640 zero
    // it, so a runtime-minted man starts at 0. 0x460300 (@0x4603FC..0x460408) adds
    // one, cap 255, for every person whose weekly reaches it (World::run_weekly_crew_morale):
    // a posted class-28 / 31 man (0x4C3AA0 L45, 0x48E140 L1263) and the command person
    // stand still. The prisoner record 0x4A6C60 reads it (>> 3 men, >> 4 buildings).
    // GOCS v59 tail; the live byte from v69 (before v69 the field held the authored or
    // hire byte and legacy_age() derived the rest).
    std::uint8_t age_base = 0;
    int age_weeks(std::uint32_t week) const {
        (void)week;   // R10: the byte is kept live; the week no longer adds to it
        return age_base;
    }
    // The pre-v69 derivation (every rollover counted from the authored byte, or from the
    // hire week), which the pre-v69 load turns into the live byte.
    int legacy_age(std::uint32_t week) const {
        const std::uint32_t served =
            joined_week == 0 ? week : (week + 1 > joined_week ? week + 1 - joined_week : 0);
        return static_cast<int>(served + age_base > 255 ? 255 : served + age_base);
    }
    // The +0x7E of a man off the lists: as authored, or as his last employer left it
    // (a release keeps the word). A unit of the city's mobile list keeps it here
    // (its live `wage` is 0, so the bill never sums it: no employer, no list).
    std::uint16_t baked_wage = 0;
    // The +0x7E the book shows and the underpaid gate reads. (lane PAY1): an
    // employed member's is his live wage, 0 included (retail prints +0x7E as it is,
    // 0x5FF5E0 L321); the authored word stands in only for a man with no employer
    // (the mobile-list units, whose live wage is held at 0) or no gang. The
    // command person (raw_tag 31) reads his live word too: it is 0 for a successor (the new
    // 0x844's ctor 0x6CAB20 L57 -> 0x460120 L34 / 0x460640, and 0x6D1410 @0x6D1F47-@0x6D208B
    // assigns the heir into a temporary that is destroyed, never into the command) and the
    // authored word for a scenario command (GangCommand_Load 0x4474A0). PAY1's CHOICE that
    // kept the baked-word fallback for him is retired.
    int paid_wage() const {
        if (raw_tag == 31 || (gang >= 0 && !no_employer)) return wage;
        return wage > 0 ? wage : baked_wage;
    }
    // 0x4C3AA0 `+0x7E < +0x9A` — paid below his demand.
    bool underpaid() const { return paid_wage() < wage_demand; }
    // Person-identity knownness (the retail person +0x84
    // bits 8-11, setter Person_SetIdentityKnownToGang 0x4615A0): bit g =
    // gang g knows WHO this person is (name/face/gang mark). Writers:
    // reveal-on-occupier (a building reveal marks its tag-28/30 occupier,
    // the / / rider), the interrogation roster dump, the racket
    // passer-spot 1-in-7 (0x5A3E4D), the info-purchase family (staged —
    // no lawyer page yet), and the weekly top-six tail (0x5C4C20:
    // every ranked man is made known to all four gangs; the own-gang bit is implied, not
    // stored). Serialized sparsely in the GOCS v20 tail.
    std::uint8_t identity_known_mask = 0;
    // The tester (Person_IsIdentityKnownToGang 0x461600 — the 0x503A90
    // undercover/name-gate filter): a gang always knows its OWN members;
    // civilians/law carry no bits (their consumers gate on tag classes).
    bool identity_known_to(int g) const {
        return g >= 0 && g < kMaxGangs &&
               (g == gang ||
                (identity_known_mask & (1u << static_cast<unsigned>(g))) != 0);
    }
    // Life state (death via the combat resolver: wound class 3/4).
    bool alive = true;
    // Justice state (§5.6): heat
    // accumulates from crime filings (person +0x7C i16); wanted = flags84
    // bit6 (squeals/court/FBI thresholds); arrested = bit7 (escorted to
    // custody). loyalty (+0x9C) gates squeals and the informant test.
    std::int16_t suspicion = 0;
    std::uint8_t loyalty = 128;
    bool wanted = false;
    bool arrested = false;
    // Delivered to the station (prisoners bank): off the map until the
    // weekly prisoner pass releases them — or for ever once convicted.
    bool custody = false;
    // Guilty verdict latch: a conviction is permanent —
    // the convict leaves the gang at the verdict and is world-removed when
    // the court case closes. There is NO sentence countdown in the
    // original (no bail, no jail_weeks).
    bool convicted = false;
    // The person's +0xA0 low byte: bits 0-4 = the
    // cop-killer counter (+2 per police/FBI murder filing on the perp and
    // his team, wrapping; -1 when the police docket deletes the murder;
    // count > 10 makes the FBI flag arrest-on-sight, person flag 0x20),
    // bits 5-7 = the 0x460300 week sub-counter (every 8th week the count
    // steps down by one). Readers mask with 0x1F.
    std::uint8_t cop_kills = 0;
    // The person byte +0xA8, a 2-bit field per gang (gang g at bits 2g,
    // 2g + 1). Stepped by 0x462C60 (person_tier_step) from 0x6DE6D0 cases 0x18 / 0x1A; read only
    // by 0x462C00 (person_tier_bits) in task 28's 0x73B3A0, which retail never plants. The hood
    // writer 0x6BDCD0 saves it (@0x6BDE05): GOCS v245 tail, sparse.
    std::uint8_t person_tier = 0;
    bool arrest_on_sight = false;
    // The recode-only per-gang "favor" word of officials is gone (retail has no
    // such field: the verdict 0x484670 and the bribes 0x75F940 read +0x18, below).
    // The person attitude pair +0x18 hostility[4] / +0x1C fear[4]
    // (0x5A2AB0 / 0x5A42B0 getters, vt+0x6C / 0x5A42E0 writers; the 0x5A4400
    // resistance (h - f + 256) >> 1). Seeded from the stream's M base
    // (stream +14 / +18) for every scenario person, and from the 0x5D1FB0
    // hire roll for hires, and for the civilian / official / hood top-ups from
    // the init chains (core/sim/person_init.h). The police mint rolls them in
    // 0x516240 (police_roll.h) and the site supply's hood in 0x460640
    // (hood_init2_6F1BE0); closed. Writers: the police
    // payroll (0x75D3B0 / 0x75DA90, core/police/payroll.h); readers: the
    // 0x7496F0 sighting gate and the 0x5A4400 resistance users. GOCS v34
    // tail (c), sparse.
    PerGang<std::uint8_t> attitude_hostility = per_gang<std::uint8_t>(128);
    PerGang<std::uint8_t> attitude_fear = per_gang<std::uint8_t>(128);
    // The third per-gang channel +0x20 (0x5A4380 getter; stream
    // +22..25) - the intimidate resist arm files the crime only when it runs
    // over 200 toward the gang (0x4DE2FE). The M ctor 0x5A1580 zeroes it.
    // GOCS v35 tail, sparse.
    PerGang<std::uint8_t> attitude_crime{};
    // S36: a class-24 record's +0x70/+0x72 cell (Pos6; the section-5 L1 load
    // 0x468BE0 -> 0x6062F0), the centre of the weekly 0x4692D0 opinion spread.
    // -1 / -1 when not authored (the Pos6 ctor 0x606340's default). GOCS v76
    // tail, sparse (retail's class-24 save 0x468C30 writes it).
    std::int16_t anchor_col = -1;
    std::int16_t anchor_row = -1;
    // Police +0x90 bits 0-3 = flag A — on gang g's payroll (0x51B2C0
    // get / 0x51B320 set / 0x51B390 clear). GOCS v34 tail (c).
    std::uint16_t payroll_flags = 0;   // gangs 0-3: bits 0-7 as in the original, gangs 4-7: bits 8-15 (payroll_bit)
    // Constable +0x94 (0x5160D0 L37, 0x51B030 L14), distinct from payroll.
    std::uint8_t police_offer_mask = 0;
    // The D.A. bribe's marks, gang index + 1 (0 none). A witness's is
    // the 3-bit field at person +100 bits 13-15 (setter 0x5DDCD0, test 0x5DDC60), a
    // juror's the one at +0x24 bits 24-26 (setter 0x5A4870, test 0x5A47E0). The only
    // writer is 0x75F940 case 0x16; the readers are the Clipboard's lists 28 / 25
    // (0x501970, 0x500B50), its mode-3 row mark (0x50E000) and the map's person
    // click gate (0x70C6D0). The witness mark is cleared when he is struck off a crime
    // (0x723BB0 -> 0x403139 = 0x5DDD50 `+0x64 &= ~0xE000`, strike_witness_723BB0); nothing
    // clears the juror's. GOCS v58.
    std::uint8_t case_witness_mark = 0;
    // (GOCS v281): dead - the juror mark is the keeper's, Cell::occ_juror_mark; the v58
    // tail still carries the byte (read and dropped).
    std::uint8_t case_juror_mark = 0;
    // (3): an official's per-gang caseload dwords (judge +0x70..+0x7C, D.A. +0x74..+0x80),
    // indexed by the crime's +0x40 gang byte. Bumped by the court picks 0x723FC0 (judge L246 / L461,
    // D.A. L301 / L525) and the verdict roll's D.A. pick 0x484670 L52; read as a sum by the same
    // picks (least first, the walk stops at 0); zeroed by the official's own weekly (judge
    // 0x487310, D.A. 0x4FC010) when neither docket holds a case naming him. GOCS v216.
    PerGang<std::uint32_t> caseload{};
    // S40: the person +0x24 bits 20..23, bit g = "he tipped the police
    // off about gang g" (reader 0x5A4720, setter 0x5A4780; no writer clears them, only
    // the record ctors). Every setter call follows a victim's refusal whose +0x20
    // channel toward g runs over 200, after the crime it files (vt+0x144 / 0x40183E,
    // +0x24 += 5, 0x43AED0): 0x4DD6A0 (Bribe), 0x4DE030 (Intimidate), 0x4DFCB0,
    // 0x75E0E0 and 0x75F940 mark the victim person; 0x4CD730 / 0x4DD9C0 / 0x4C64C0
    // and Intimidate's keeper arm the occupier (Cell::occ_tip_marks). Readers: the
    // Bribe page plane +0x2AC (0x5AB500, the strip's +0x37C cover), the Clipboard's
    // person lists (0x500B50 / 0x500F00 / 0x501970 / 0x502C40) and the map's tag-16
    // click gate (0x70C6D0 L26). GOCS v79.
    std::uint8_t tip_marks = 0;
    // The person +0x24 bits 16..19, bit g = "bribed by gang g" (vt+0x34 = 0x5A3B50 on
    // every person class the kind-41 order can target: constable, squad, judge, D.A.; setter
    // 0x5A3B50, clear 0x5A3BB0, test 0x5A3C10). Writers: the lawyer's accepted bribe (0x75F940
    // @0x75FEC9-@0x75FF11) and Bribe Person's success (0x4DD6A0 L51, @0x4DD72A); nothing
    // clears it. Readers (the Clipboard's Bribed mode and row ticks, 0x4FE990 / 0x500B50 /
    // 0x50E000) are the Clipboard cluster's. GOCS v125 (sparse tail).
    std::uint8_t bribed_mask = 0;
    // The gang a walk-out left (0x460300 logs him to the event
    // book's type 1), which the Deaths report shows as "(DESERTED)". -1 none. GOCS v58.
    std::int8_t deserted_gang = -1;
    // Two person +0x84 bits. `settled` is 0x200000, "has
    // had a reset with this employer": the weekly reset sets it for an employed person
    // ahead of its loyalty step (0x460300 L106), an accepted Recruit offer clears it
    // (0x4CF0A0 L350) and so does the ctor (0x460120); no hire path writes it. The
    // release 0x6D87A0 reads it: a settled leaver costs every list person of
    // his gang 2 loyalty (0x6D40A0). `leaving` is 0x100000: an accepted Recruit sets it
    // (0x4CF0A0 L348) and the man walks out at his next reset (0x460300 L201), which
    // clears it at its end (L209). A scenario person takes both from his authored +0x84
    // dword (0x44A350 reads it whole). GOCS v67.
    bool settled = false;
    bool leaving = false;
    // (lane PAY1): the person carries a gang code (+0x84 bits 0..4) but no employer
    // (+0x74 == 0). In retail the employer, not the wage, decides who is on the gang's
    // lists: the weekly reset 0x460300 L104 gates its ratchet / loyalty step / walk-out on
    // `if (+0x74)`, and the bill 0x6D3B20 and the hits 0x6D3E70 / 0x6D40A0 walk the lists
    // a hire (0x6D8D10 L26) puts him on. Scenario load: the units of the city's mobile
    // list (section 15) have no employer (0x42FC50; Scene1 44 of 44), and the
    // generator's pre-v80 front host (on no list). The register 0x6D8D10 clears it. A
    // wage of 0 is NOT unemployment: a man paid $0 stays employed, loses loyalty
    // (0x460300: ratio <= 1 -> -64) and walks out. GOCS v110.
    bool no_employer = false;
    // Person +0x84 bit 0x800000. The watch window's SetTarget
    // 0x4A91C0 sets it on a rival 27..31 of an AI gang in single player; the
    // window's 0x4A8C90 and the weekly reset 0x460300 (step 1, L49) clear it. Read by
    // the ReturnToBase execs (0x4CED60 L74, 0x4BF5D0 L457, 0x75E0E0 L526): the walk's
    // target is scattered by 0x60B040(25). GOCS v81.
    bool watch_scatter = false;
    // Person +0x84 bit 22 (0x400000), set only by the Hoods.txt factory 0x6A24C0
    // (@0x6A265A), cleared by the person ctor 0x460120 (@0x4601F0), copied whole by 0x461300; it
    // sends a class 28 / 29 man's outfit to class 3 in 0x53D690 (@0x53D7A1). GOCS v169.
    bool hoods_txt = false;
    // On his gang's +0x15C list. A class-31 lieutenant record held
    // (+0x84 bit 7) at his weekly 0x48E140 is re-made there as a class-29 hood (the tail's
    // held arm, @0x48F39E-@0x48F40F); each rollover 0x6CFB30 deletes his
    // order and, once he is no longer held, moves him to the pool +0x13C and resets him; a
    // held one stays there with no reset. GOCS v84.
    bool parked = false;
    // (GOCS v133): on his lieutenant's +0x1E0 list (the men his own weekly 0x48E140 found
    // held while routing his +0x114 staff and his +0x1C0 heads' staff back to the team, S3
    // steps 4 / 6 @0x48EA3E / @0x48EEF8 / @0x48F05A, and a held head re-made a 0xCC hood
    // @0x48EFBD). The crew link crew_leader_index1 names the lieutenant (the list's owner). Walk A
    // of the next weekly resets a freed man and puts him back on the team; Walk B parks a man
    // still held (+0x15C, no reset); the lieutenant's release 0x48D8F0 parks every one
    // (@0x48DA12-@0x48DA3E), where the team's other men go to the pool.
    bool held_list = false;
    // A (GOCS v181): a class-17 constable's +0x88, the squad head he serves (entity index
    // + 1; 0 = a free man in the pool, or a head). `detached`: the record retail leaves behind when
    // a head is made or retired (0x748A60 builds a new object); on no police list, not ticked, not on
    // the map. Minted only where a lawyer's payroll node still names the old record.
    std::uint32_t squad_index1 = 0;
    bool detached = false;
    // The LAWYER's +0xCC payroll node list {fee, officer,
    // half-paid} (0x75D3B0 appends, 0x75DA90 pays weekly, 0x4F6750 culls).
    // Empty on everyone else. GOCS v34 tail (d), sparse.
    struct PayrollNode {
        std::uint32_t officer_index1 = 0;   // entity index + 1
        std::int32_t fee = 0;               // node dword[0]
        bool half_paid = false;             // node dword[2]
    };
    std::vector<PayrollNode> payroll;
    // While arrested: the escorting officer's entity index + 1 (0 = none).
    std::uint32_t escort_officer = 0;
    // Stage 3 (O4): a gang command (class 30) the raid
    // holds standing. 0x585CB0's tag-30 arm runs his vt+0x104 0x4616D0, which sets +0x84 bit
    // 0x80 (`arrested`) and his holder +0xA4 := the detail, and, for a class 30, nothing else:
    // no goal flush, no follow, no escort. held_standing marks that state (arrested with no
    // escort: he is set down at the F.B.I. post on the map, never custody); held_by1
    // is +0xA4, the recode's detail (the raid squad's leader, entity index + 1). Nothing
    // watches it: 0x462F30 is never run for a command (world.cpp, A).
    bool held_standing = false;
    std::uint32_t held_by1 = 0;
    // Week-order/meeting mode (person +0x150 bits 2-3):
    // 0 Normal / 1 InWeekOrder / 2 GoingToMeeting / 3 AtMeeting.
    std::uint8_t week_order_mode = 0;
    // (M5a): retail keeps two roster links per man.
    // crew_leader_index1 is +0xC0, his TEAM: the class-31 0x284 lieutenant whose pool list
    // +0x1A0 he is on. The team join 0x48DE90 writes it (@0x48DEBF, with +0xBC := 0); the
    // team readers (the +0x1A0 / +0x1AC walks, the gang page) read it. Entity index + 1;
    // 0 = the gang's pool (a lieutenant's own +0xC0 names himself; the recode keeps 0).
    std::uint32_t crew_leader_index1 = 0;
    // 0x4BD310: off the bench permanently. Keep the index for existing
    // cases, the mayor's identity and the result-week dangling slots.
    bool retired_judge = false;
    std::uint32_t team_head_seq = 0;   // 0x45C970: +0x1C0 append order
    bool accountant_posted = false;    // 0x4C0390 L102: +0x10C remains set after completion
    // head_index1 is +0xBC, his crew HEAD: the meeting check-in 0x5226D0 writes the host
    // (@0x522A11 / A7A / B07 / B84 / C46) and only reads +0xC0; the assembly 0x48FF60 writes
    // the squad leader (@0x491362; squad_leader1 below is the live squad); the copy into a
    // new class-28 head (0x4D9C20) and the team join clear it. Its readers are the +0x114
    // staff walks (the street look 0x4C8520 / 0x4E0950 / 0x4E0A20, the death notify 0x6F84B0
    // L279, the suspicion and team list of 0x4DB700) and the raid's vt+0x104 (0x585CB0
    // -> 0x6F8F90). Entity index + 1; 0 = none. GOCS v97.
    std::uint32_t head_index1 = 0;
    // GOCS v285: place on the head's +0x114. link_head appends (0x40385F).
    // The Fists sort rewrites the list (0x4DFCB0). Zero means
    // unstamped, including every link loaded from a pre-v285 file.
    std::uint32_t head_seq = 0;
    // Stage 2: a class-31 lieutenant on his gang's
    // second list +0x11C, appended at run time (0x6F8F90's +0x74 arm, 0x68BE60 @0x6F9239),
    // so not one of the gang page's +0xFC tabs. GOCS v98.
    bool second_list = false;
    // Teamsched round 10 (the muster listing): a 0x284 the AI weekly's 0x6D5870 made from a pool
    // man this week, appended to the gang's +0xFC (0x68BE60 @0x6D5B62, ecx = gang + 0xFC). He is a
    // fresh record, so an authored owner / second-list id he carried as an earlier record no
    // longer keeps him off the lists (command_tabs). Cleared by 0x6D6DA0's release. GOCS v265
    // (placeholder).
    bool fc_listed = false;
    // (PT4): a dead man taken off his gang's lists. Retail's
    // Die writes no gang list, so a dead class-31 lieutenant stays on +0xFC (a page tab: the
    // tab builder 0x5FF5E0 has no life test) until his weekly's dead arm (0x48E140 L1247) or
    // Gang_PurgeDeadMembers 0x6DF710 unlists and deletes him at the rollover
    // (World::release_dead_heads sets this). The recode keeps the body, so the mark ends the
    // tab. GOCS v106.
    bool delisted = false;
    // (lane trucks r2, GOCS v271): the weekly purge 0x6DF710 (thunk
    // 0x403B70; 0x6CFB30 L669 / L1338) has unlinked and deleted this dead man. The recode keeps the
    // body (a recode device, not a retail field): until the purge a dead man named on a gang list
    // (+0xFC / +0x11C with his team, +0x13C, +0x15C, +0x1BC) is still on it, and the Clipboard's
    // colour lists (0x501C80, members: the known test alone) show him. Set by
    // World::purge_dead_members_6DF710 for a man who died (`died`); never cleared.
    bool purged = false;
    // The squad of a crew order. The
    // leader's member list (+0x114 CList; entity index + 1 per member) and
    // the member's squad-leader backref (+0xBC as the 0x48FF60 assembly
    // writes it @0x491362; the assembly writes head_index1 too, and
    // squad_leader1 is the recode's live squad, cleared when the squad
    // dissolves). squad_released = the gangster
    // tick's release of the leader's wait-forever Stop (0x4C3DD0 case 1:
    // goal+8 := 1 once vt+0xD0 0x4C5F70 reports the squad gathered).
    // GOCS v40 tail (a), sparse.
    std::vector<std::uint32_t> squad;
    std::uint32_t squad_leader1 = 0;
    bool squad_released = false;
    // Life state 4 Burning — the goal-9 run of
    // 0x5DC080 / 0x5D2740 case 9 (core/combat/choreo.h). `alive` is false
    // while burning (the retail alive mask); the run ends in the body.
    // timer = goal+14, dir = goal+12/+13. GOCS v44 tail, sparse.
    bool burning = false;
    // p+0x64 bits 20-21, the outcome goal 13 left him with (0 up, 1 knees,
    // 2 down; 3 once 0x5DE580 has run). GOCS v60 tail, sparse.
    std::uint8_t beaten = 0;
    // (a recode mark, set with "Fix original bugs" only): he lost a fistfight this week. kBeatenLeaves until he
    // is off home, then kBeatenOut until the week ends. Saved in the high half of the byte above (the v60 tail).
    static constexpr std::uint8_t kBeatenLeaves = 1, kBeatenOut = 2;
    std::uint8_t beaten_week = 0;
    // Carry r16: p+0x64 bits 0 and 1 (retail keeps them on the person, not on a goal): bit 0 (value 1) the kerb
    // wait, set by 0x5D2740 L754 when a walker parks at a kerb (Stop(0, 16) over his walk) and cleared on the
    // next committed step (L827); read by the walk's head (L573), 0x5D7110 case 2 (L127) and the idle pick
    // 0x5E0560 (L31). Bit 1 (value 2) the boulevard / median run, set at L789 and 0x5D7110 L115, cleared at L799 and
    // 0x5D7110 L125. Written by the bout walk only (the generic walker keeps State::zone_run). GOCS v290 tail, sparse.
    static constexpr std::uint8_t kWalkKerb = 1;
    static constexpr std::uint8_t kWalkRun = 2;
    std::uint8_t walk_bits = 0;
    // +0xB8 bit 1. 0x4C5D70 sets it on a person and each of his men
    // when an order of his ends; Assault ph0 clears it for a leader out with his
    // men; 0x5D7110 case 0xD reads it to pick the fighting set. GOCS v61 tail, sparse.
    bool order_ended = false;
    std::uint8_t burn_timer = 0;
    std::int8_t burn_dx = 0, burn_dy = 0;
    // A Die (vt+0x30, 0x5DB940) fall in progress: goal 4's anim row, then
    // the body (action 13). 0 = none (1.4).
    bool falling = false;
    // GH-BATCH3 #2 (player report): the body stays on the street until it is deleted.
    // B (lane civilians r3): 0x660B70 (rollover step 22) only unlinks a state-2
    // person from the banks (0x407DCE -> 0x523E30, a list remove); the delete is
    // World_cleanup_week 0x663A00 (step 34) on the dead list: a body whose +0x50 reference count
    // is 0 (0x405BFF -> 0x5A4710; held by a crime record's +0x44, 0x722F80 / 0x724D90) ages
    // +0x24 bits 30-31 0 -> 1 -> 2 and goes at the third rollover (0x40204A unlink, 0x405FD3 ->
    // 0x712810 off both cell chains). 0x61F290 can unlink the body earlier
    // while limbo keeps its identity. Only a body still on the tile is drawn. GOCS v234 (pre-v234 loads: every
    // dead person swept, the old CHOICE, as a migration).
    bool corpse_swept = false;
    // +0x24 bits 30-31: the body's age in rollovers (0..2), 0x663A00 @0x663B53-@0x663B8D.
    std::uint8_t body_age = 0;
    // (lane bodies, GOCS v266): the city's limbo bank +0x24 (0x663A00's list, the bank the
    // Die ends append to: 0x6F22D0 L3506, 0x4C3DD0 L1081, 0x5D2740 L1015 / L1916,
    // 0x516A70 L1640, 0x425A90 L1117): this man is on it. World::limbo_list() holds the order; the
    // age is body_age above (+0x24 bits 30-31). Cleared when the drain deletes him.
    bool limbo = false;
    // The "died" mark (a recode device, not a retail field). The recode keeps a man's slot
    // after retail's delete (a tombstone, World::destroy_person: EntityKind::Unknown), so the readers
    // of "this man died" (the news digest's deaths, its casualty photo ids) read this mark and not
    // `!alive`, which a tombstone has lost. Set the moment he lies dead (World::track_limbo), kept
    // for good. A copy that is minted (a corpse walker) starts without it.
    bool died = false;
    // The cell's body list +0x24 (0x61F1B0 head-prepend via the cell vt+0x38 thunk 0x4094EE, at
    // every death fall end: 0x5D2740 L895 / L1712, 0x6F22D0, 0x516A70, 0x425A90): 0 = not on a
    // list, else the order of the add (the head of a cell is its largest). GOCS v234.
    std::uint32_t body_seq = 0;
    // +0x68: the 0x68 record (0x5212C0, MovementSystem::records_ position + 1) this person holds,
    // 0 = none. Set at a 0x5D2740 death fall end (L1540), by the join 0x5DD910 and by the street
    // orders' record (Bribe 0x4D0060 / Intimidate 0x4D1200 put it on the man and,
    // by 0x5DD870, on the class-16 target); cleared by LABEL_495 (L1510), 0x5D1EC0 (the civ16
    // weekly) and the CHOICE at the record delete (World_cleanup_week). A muster's man holds his
    // meeting there in retail (0x6DA6D0); the recode's meetings keep their own lists and leave
    // it 0 (MovementSystem::Record68). GOCS v234.
    std::uint32_t marker1 = 0;
    // +0x64 bits 8-10: the street-tile entries left before the body search runs again (7 after
    // a join, 0x5D2740 L812; one off per entry). GOCS v234.
    std::uint8_t body_cool = 0;
    // The fall's direction, the goal 4 bytes +8 / +9 (0x5DB940); the slide
    // of every update steps tickSpeed x the anim row's rate byte along it (0x5D2740 case 4).
    // GOCS v127 tail.
    std::int8_t fall_dx = 0, fall_dy = 0;
    // The flee goal (type 5, 0x5DBF30): the
    // threat (entity index + 1; goal+8); 0 = not fleeing. GOCS v44 tail.
    std::uint32_t flee_from1 = 0;
    // Carry r12: goal 5's +0xE flag is 0 once a blocked step pushed the walk
    // goal (0x5D2740: the walk runs over the flee goal, which pops when it ends); 1 is
    // the straight run. This is the "walk" state, saved in bit 31 of the v44 tail's flee word.
    bool flee_walk = false;
    // Driver-based vehicle model (core/move/driving.{h,cpp}):
    // persons bind to a car and ride HIDDEN inside it. `aboard` mirrors the
    // original's Vehicle-goal phase 1 — Person_Update 0x460AE0 detaches the
    // rider from the cell chain ("invisible while riding", sub_712810) and
    // phase 3 setPos(vehicle->pos) restores it at the parked car. Bindings
    // are transient (rebuilt at load, like the meeting mode bits).
    std::uint32_t vehicle_index1 = 0;  // person: bound car (entity index+1)
    std::uint32_t driver_index1 = 0;   // vehicle: person at the wheel (+1)
    bool aboard = false;               // person: riding (off-map, not drawn)
    // (cmds 31-34): the per-Resources-row count of the vehicles a
    // person held (0 sedan, 1 van, 2 roadster) as a pre-v109 save wrote them (GOCS v39
    // tail). KIT1 (GOCS v109) retired it as a source of truth: the held cars are the car
    // entities whose car_holder1 names the person (below). The loader reads it only to
    // migrate a pre-v109 save; nothing in the sim reads or writes it.
    std::array<std::int32_t, 3> lt_vehicles{};
    // KIT1 (GOCS v109): the list a gang vehicle (tag 13 car / tag 12 van with gang >= 0) is
    // on, as retail links the car objects. 0 = the gang command's garage +0x19C; else the
    // entity index + 1 of the person whose list holds it (a lieutenant's +0x220, the
    // accountant's +0xAC, the lawyer's +0xEC: 0x683F10 / 0x6842B0 / 0x684660 / 0x685CC0);
    // kCarNoList = on no list (a held accountant's / lawyer's list head is zeroed, 04 §4
    // step 6). car_seq orders a list: retail appends at the tail (0x42C4B0) and takes the
    // first of a class from the head (0x531880), so a list is its cars by (car_seq, index).
    static constexpr std::uint32_t kCarNoList = 0xFFFFFFFFu;
    std::uint32_t car_holder1 = 0;
    std::uint32_t car_seq = 0;
    // (lane teamsched, GOCS v249): the person's car slot +0x154 (a 0x160 team-class
    // field: class 28 / 31), the only car the gangster's travel 0x4C5810 boards.
    // Writers: the commit's deal 0x49C530 (the lieutenant L111, his +0x1C0 heads L153), the
    // group head's copy in 0x495C00 (L150 / L354, 0 included), the clears 0x48DC70 L108 /
    // 0x49A530 L411 / 0x496FF0 L593 (the heir takes it first). Car entity index + 1.
    std::uint32_t car_slot1 = 0;
    // The el-train head's +0x54 bit 0 (the iso draw bob, +1 px;
    // RailSystem writes it each tick). Cosmetic, not serialized.
    std::uint8_t bob = 0;
    // A: the small-family +0x4A heading byte of an el tram (0x621020 writes it at
    // each end-of-line switch: N 0, E 1, S 2, W 3; the ctor chain 0x60FCA0 L39 zeroes it, the
    // s14 record authors it). The Rooftop / mini-map draw nudges the blip by it (0x4A9F60).
    // RailSystem mirrors Tram::heading here each tick; serialized with the rail
    // state (GOCS v156), not through the entity.
    std::uint8_t heading = 0;
    // (core/sim/street_look.cpp): the
    // street-look state. look_tick = the +0x44 tick byte the look cadence
    // gates read; retail's Mobile_init2 gives it a random phase (RNG call
    // tag 0x1B9) or the scenario's M base gives it its value; carry r10 (3.B)
    // reads the byte itself (the per-id phase hash is gone; saved since v43).
    // seen_cooldown = +0x5C..+0x5F, per gang: 166 when one of gang g's men
    // slots this person (civ16 vt+0x98 0x5D24F0, reached through 0x462720
    // for the gang classes), -1 per person tick (0x5D2740; the
    // hood Attack arm 0x6F22D0). A tip / bark fires only at 0.
    // threat = the +0x2C..+0x38 slot dwords (entity index + 1) and
    // threat_count = +0x28 bits 5-6 (0..3, wraps — 0x6F66E0 never bounds
    // it). GOCS v43 tail, sparse.
    std::uint8_t look_tick = 0;
    PerGang<std::uint8_t> seen_cooldown{};
    std::array<std::uint32_t, 4> threat{};
    std::uint8_t threat_count = 0;
    // +0x98, the gangster's territory gang
    // (0x462820 every 64 ticks: the LAST g in 0..3 whose +0x54C turf
    // bitmap holds his block; unchanged when none does; 0xFF = never
    // set). The keepers' vt+0x98 record writes seen_cooldown above.
    // GOCS v47, sparse.
    std::uint8_t territory_gang = 0xFF;
    // On the city map (rendered, simulated)?
    bool on_map() const { return alive && !custody && !aboard && !detached; }

    // Patrol beat area (police sergeants; section-15 OTGT blob A — 1 bit per
    // block MSB-first). Shared so entity copies are cheap; null = no beat.
    struct PatrolArea {
        std::uint32_t w = 0, h = 0;
        std::vector<std::uint8_t> bits;
        bool has(int bc, int br) const {
            if (bits.empty() || bc < 0 || br < 0 ||
                static_cast<std::uint32_t>(bc) >= w ||
                static_cast<std::uint32_t>(br) >= h)
                return false;
            const std::size_t i = static_cast<std::size_t>(br) * w + bc;
            return (i >> 3) < bits.size() &&
                   (bits[i >> 3] & (0x80u >> (i & 7))) != 0;
        }
    };
    std::shared_ptr<PatrolArea> patrol_area;
};

class EntityStore {
public:
    void add(const Entity& e) { entities_.push_back(e); }
    void clear() {
        entities_.clear();
        press_cohort_ = 0;
        press_first_ = 0;
        chain_key_.clear();
        chain_seq_.clear();
        chain_counter_ = 0;
    }
    std::size_t size() const { return entities_.size(); }
    // The runtime id formula's count and the hash rolls' index. The press walkers
    // aren't in either: their cohort must not renumber anyone the sim's rolls key on.
    std::size_t id_size() const { return entities_.size() - press_cohort_; }
    std::uint32_t seed_index(std::size_t i) const {
        return static_cast<std::uint32_t>(press_cohort_ != 0 && i >= press_first_ + press_cohort_
                                              ? i - press_cohort_
                                              : i);
    }
    void set_press_cohort(std::size_t first, std::size_t n) {
        press_first_ = first;
        press_cohort_ = n;
    }
    const std::vector<Entity>& all() const { return entities_; }
    std::vector<Entity>& all_mutable() { return entities_; }  // sim systems (movement)

    std::size_t count(EntityKind k) const {
        std::size_t n = 0;
        for (const Entity& e : entities_) if (e.kind == k) ++n;
        return n;
    }

    // ---- retail's per-cell occupant chain (cell +0x20 head, object +0x14 link) ----
    // Retail keeps ONE intrusive chain per cell: setPos 0x7125C0 detaches the object from the
    // old cell (vt+0x34 -> 0x61EEF0) and attaches it to the new one (vt+0x30 -> 0x61EEA0), a
    // deduplicated PUSH-FRONT, so a walk (0x61EF40 head, 0x61EF60 link) reads the objects of a
    // cell in reverse order of their latest placement. The recode keeps that order as a
    // placement stamp per person (chain_seq): a person's stamp is renewed whenever the cell he
    // is on the map at changes (sync_chains), and a cell's chain is its persons by stamp,
    // newest first (chain_sort). Persons off the map (dead, in custody, aboard) hold the
    // "off" key, so coming back on the map is a new placement.
    // Deviation (named): the stamp is taken at the next sync (every tick end, and before every
    // consumer), so men that change cell inside one tick are ordered by store index, and a
    // same-cell re-placement (retail re-heads him through setPos) is not seen.
    static constexpr std::uint32_t kChainNone = 0xFFFFFFFFu;
    static constexpr std::uint32_t kChainOff = 0xFFFFFFFEu;
    static std::uint32_t chain_key(const Entity& e) {
        return e.on_map() ? (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col : kChainOff;
    }
    void sync_chains() const {
        if (chain_key_.size() < entities_.size()) {
            chain_key_.resize(entities_.size(), kChainNone);
            chain_seq_.resize(entities_.size(), 0);
        }
        for (std::size_t i = 0; i < entities_.size(); ++i) {
            const Entity& e = entities_[i];
            if (e.kind != EntityKind::Person) continue;
            const std::uint32_t key = chain_key(e);
            if (key != chain_key_[i]) {
                chain_key_[i] = key;
                chain_seq_[i] = ++chain_counter_;
            }
        }
    }
    // Orders `v` (entity indices) as a cell chain walk: newest placement first.
    void chain_sort(std::vector<std::size_t>& v) const {
        sync_chains();
        std::sort(v.begin(), v.end(), [&](std::size_t a, std::size_t b) {
            const std::uint32_t sa = a < chain_seq_.size() ? chain_seq_[a] : 0;
            const std::uint32_t sb = b < chain_seq_.size() ? chain_seq_[b] : 0;
            return sa != sb ? sa > sb : a > b;
        });
    }
    std::uint32_t chain_stamp(std::size_t i) const {
        return i < chain_seq_.size() ? chain_seq_[i] : 0;
    }
    // Save / load (GOCS v161): the stamps and the counter. restore_chains re-derives the keys
    // from the loaded positions, so the next sync sees no change.
    // B67: a save syncs nothing (it must not change the city it is made of), so what the next sync would still
    // stamp goes along: {index, the cell he was stamped for}.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> chain_unsynced() const {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
        for (std::size_t i = 0; i < entities_.size(); ++i) {
            const std::uint32_t had = i < chain_key_.size() ? chain_key_[i] : kChainNone;
            if (entities_[i].kind == EntityKind::Person && had != chain_key(entities_[i]))
                out.emplace_back(static_cast<std::uint32_t>(i), had);
        }
        return out;
    }
    void set_chain_unsynced(std::uint32_t i, std::uint32_t had) {
        if (i < chain_key_.size()) chain_key_[i] = had;
    }
    std::uint32_t chain_counter() const { return chain_counter_; }
    const std::vector<std::uint32_t>& chain_stamps() const { return chain_seq_; }
    void restore_chains(std::uint32_t counter, std::vector<std::uint32_t> stamps) {
        chain_counter_ = counter;
        chain_seq_ = std::move(stamps);
        chain_seq_.resize(entities_.size(), 0);
        chain_key_.assign(entities_.size(), kChainNone);
        for (std::size_t i = 0; i < entities_.size(); ++i) {
            const Entity& e = entities_[i];
            if (e.kind != EntityKind::Person) continue;
            chain_key_[i] = chain_key(e);
        }
    }

private:
    std::vector<Entity> entities_;
    std::size_t press_cohort_ = 0, press_first_ = 0;
    // mutable: the stamps are a lazily-synced view of the positions (sync_chains is const).
    mutable std::vector<std::uint32_t> chain_key_;   // the cell (row << 16 | col), kChainOff, kChainNone
    mutable std::vector<std::uint32_t> chain_seq_;   // the placement stamp
    mutable std::uint32_t chain_counter_ = 0;
};

// The top crew head (+0xC0) of a person: the last live tag-28/31 up his
// crew-leader chain (entity index + 1; 0 = none). A head is his own head.
// (World::top_crew_head forwards here;  uses it from the
// order system for the 0x495770 handback.)
inline std::uint32_t crew_head_of(const std::vector<Entity>& all,
                                  std::uint32_t index1) {
    std::uint32_t head = 0;
    std::uint32_t cur = index1;
    for (int hop = 0; hop < 8 && cur != 0 && cur <= all.size(); ++hop) {
        const Entity& p = all[cur - 1];
        if (p.kind != EntityKind::Person || !p.alive) break;
        if (p.raw_tag == 28 || p.raw_tag == 31) head = cur;
        cur = p.crew_leader_index1;
        if (cur == index1) break;
    }
    return head;
}

// The retail +0xC0 a money report credits (0x4CDDA0, 0x4D0F90 @0x4D101D,
// 0x495770): the 0x284 (class 31: the recode's rank 28, type_index 31) the man is
// listed under, himself when he is one (0x499F80 @0x499F92); set by 0x6DF710 L112 / L155 /
// L211 (@0x6DF7A6 / @0x6DF878 / @0x6DF987 / @0x6DFA0B). A death does not clear it (the
// report 0x48E140 L214 runs before the dead arm L1247), so a dead head is still the head. Only a
// 0x284 has a +0x180 box: the 0x160 class-28 object and the 0xCC hood end before it, and the
// command's +0x180 is a word of its +0x17C list header (0x6CAB20), so a class-28 /
// 29 man with no lieutenant above him and the command (raw_tag 31) have no head (0).
inline std::uint32_t box_head_of(const std::vector<Entity>& all, std::uint32_t index1) {
    std::uint32_t cur = index1;
    for (int hop = 0; hop < 8 && cur != 0 && cur <= all.size(); ++hop) {
        const Entity& p = all[cur - 1];
        if (p.kind != EntityKind::Person) return 0;
        if (p.raw_tag == 28 && p.type_index == 31) return cur;
        if (p.raw_tag == 31) return 0;
        cur = p.crew_leader_index1;
        if (cur == index1) break;
    }
    return 0;
}

// KIT1 (GOCS v109): the gang vehicles (alive tag-13 cars / tag-12 vans) on a person's own
// list (Entity::car_holder1 == his index + 1).
inline int held_car_count(const std::vector<Entity>& all, std::uint32_t holder1) {
    int n = 0;
    if (holder1 == 0) return 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle && e.alive && e.gang >= 0 &&
            (e.raw_tag == 12 || e.raw_tag == 13) && e.car_holder1 == holder1)
            ++n;
    return n;
}
// The list head zeroed (a held accountant's +0xAC / lawyer's +0xEC, 04 §4 step 6): his cars
// are on no list.
inline void unlink_held_cars(std::vector<Entity>& all, std::uint32_t holder1) {
    if (holder1 == 0) return;
    for (Entity& e : all)
        if (e.kind == EntityKind::Vehicle && e.car_holder1 == holder1)
            e.car_holder1 = Entity::kCarNoList;
}

// A person's own vt+0x110 (top) and vt+0x10C (mean) stat getters.
// Tags 26 / 27 (0x461B30 / 0x461B20): Intelligence / 4 both. Tags 28 / 29 / 31 (0x6F9620 /
// 0x6F95C0): top = max(I / 4, max skill), mean = (I / 4 + the ten skills) / 11. The wage
// quote 0x460A20 and the Recruit sweep's skill tests (0x4CF0A0 ph3) read them.
inline int person_stat_top(const Entity& e) {
    int top = e.intelligence >> 2;
    if (e.raw_tag == 26 || e.raw_tag == 27) return top;
    for (const std::uint8_t s : e.hood_skills())
        if (s > top) top = s;
    return top;
}
inline int person_stat_mean(const Entity& e) {
    const int i4 = e.intelligence >> 2;
    if (e.raw_tag == 26 || e.raw_tag == 27) return i4;
    int sum = i4;
    for (const std::uint8_t s : e.hood_skills()) sum += s;
    return sum / 11;
}

// 0x6D8B80 (gang_list_strength): the gang's men on its lists, the live and unconvicted
// persons with its code less the section-15 tag-28 owners, who stand on none.
inline int gang_list_strength_of(const std::vector<Entity>& all, int g) {
    int members = 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Person && e.alive && !e.convicted && e.gang == g &&
            !(e.source_section == 15 && e.raw_tag == 28))
            ++members;
    return members;
}

// 0x462C00 (thunk 0x4083B9), gang g's bits of +0xA8 UNSHIFTED
// (& 3 / & 0xC / & 0x30 / & 0xC0), 0 for any other g.
inline std::uint8_t person_tier_bits(const Entity& e, int g) {
    switch (g) {
        case 0: return static_cast<std::uint8_t>(e.person_tier & 0x03);
        case 1: return static_cast<std::uint8_t>(e.person_tier & 0x0C);
        case 2: return static_cast<std::uint8_t>(e.person_tier & 0x30);
        case 3: return static_cast<std::uint8_t>(e.person_tier & 0xC0);
        default: return 0;
    }
}
// 0x462C60 (thunk 0x403701): x = the unshifted bits + 1 as a byte, x > 3 -> 3, then
// +0xA8 |= x << 2g with no clear (so every gang steps 0 -> 1 -> 3).
inline void person_tier_step(Entity& e, int g) {
    if (g < 0 || g >= kMaxGangs) return;
    auto x = static_cast<std::uint8_t>(person_tier_bits(e, g) + 1);
    if (x > 3) x = 3;
    e.person_tier = static_cast<std::uint8_t>(e.person_tier | (x << (2 * g)));
}

// (lane PAY1): on gang g's lists, the set the bill 0x6D3B20 and the hits 0x6D3E70 /
// 0x6D40A0 walk: the two specialists, both lieutenant lists with each one's three lists
// and their crews, and the lists +0x13C / +0x15C / +0x1BC. A person of the gang's code
// with an employer (+0x74, Entity::no_employer clear); not the command person (raw_tag
// 31), who stands on none of them. The proxy was a wage over 0, which let a man paid $0
// off every list.
inline bool on_gang_lists(const Entity& e, int g) {
    if (e.kind != EntityKind::Person || e.gang != g || e.no_employer || e.raw_tag == 31)
        return false;
    return (e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF;
}

// / (GW10): the man's list is owned by a
// retired record (Entity::detached), so no walk from the command reaches him. Retail's lists
// hang off their owners: a +0x1A0 / +0x1E0 / +0x1C0 man on his lieutenant's lists, a +0x114
// man on his head's, and a head's +0x114 through the head on his lieutenant's +0x1C0. A record
// taken off +0xFC by 0x6D80A0 (0x406EC4, no vt+0x158) or re-made by the +0x1BC arm of
// 0x6CFB30 (no vt+0x158) keeps those lists, and every list walk (the bill
// 0x6D3B20, the hits 0x6D3E70 / 0x6D40A0, the weekly 0x6CFB30, the planner's +0x13C) misses
// them. The recode's lists are its links: the crew link (+0xBC), the head link (+0x114 owner)
// or the live squad naming a retired record, or a head link naming a head whose crew link does.
inline bool on_retired_record(const Entity& e, const std::vector<Entity>& all) {
    const auto retired = [&](std::uint32_t i1) {
        return i1 != 0 && i1 <= all.size() && all[i1 - 1].detached;
    };
    if (retired(e.crew_leader_index1) || retired(e.head_index1) || retired(e.squad_leader1))
        return true;
    return e.head_index1 != 0 && e.head_index1 <= all.size() &&
           retired(all[e.head_index1 - 1].crew_leader_index1);
}

// on_gang_lists with the lists' owners: a man stranded on a retired record is on none.
inline bool on_gang_lists(const Entity& e, int g, const std::vector<Entity>& all) {
    return on_gang_lists(e, g) && !on_retired_record(e, all);
}

// The men whose weekly banks a +0x180 box. 0x48E140 (the 0x284 weekly, vt+0x50
// 0x4053E4) is run by 0x6CFB30 only for the lieutenants on the command's +0xFC / +0x11C lists
// and is the only reader of the box into a ledger lane: a class-31 man (rank 28, type_index
// 31) on gang g's lists. The retired CHOICEs banked every box holder alike.
inline bool box_banker(const Entity& e, int g) {
    return on_gang_lists(e, g) && e.raw_tag == 28 && e.type_index == 31;
}

// 0x48E140 on the +0x180 box: the cut is box * (u8)0x5A4400(g) >> 8 when
// Block = hostility(g) - fear(g) > 64 and +0x7E < +0x9A (`underpaid`, `block` as the weekly
// reads them); the rest goes to the illegal lane +0x4F4. Zeroes the box, sets skim_kept to the
// cut (the prolog zero @0x48E276, then the cut) and returns what is banked. The caller adds
// it to cash, the illegal lane and the week's gang_net.
inline std::int32_t bank_team_box(Entity& e, bool underpaid, int block) {
    std::int32_t cut = 0;
    if (underpaid && block > 64) {
        const auto f = static_cast<std::uint8_t>((block + 256) >> 1);
        cut = static_cast<std::int32_t>((static_cast<std::int64_t>(e.team_box) * f) >> 8);
    }
    e.add_audit_takings(e.team_box);
    e.skim_kept = cut;
    const std::int32_t banked = e.team_box - cut;
    e.team_box = 0;
    return banked;
}

// 0x6D40A0, a loyalty add to every person on gang g's lists
// (on_gang_lists), each through the saturating 0x463400 (0..255). The release 0x6D87A0
// calls it with -2 for a settled leaver while he is still on his list.
inline void gang_lists_loyalty_add(std::vector<Entity>& all, int g, int delta) {
    for (Entity& e : all) {
        if (!e.alive || !on_gang_lists(e, g, all)) continue;
        const int v = static_cast<int>(e.loyalty) + delta;
        e.loyalty = static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}

// 0x6D3B20 (thunk 0x407423), the gang wage bill: the sum of
// (i16)+0x7E over the gang's lists (accountant, lawyer, lieutenants' lists, +0x13C, +0x15C,
// +0x1BC). No position or custody test; the command person is on none of them.
inline long long gang_list_wage_bill(const std::vector<Entity>& all, int g) {
    long long bill = 0;
    for (const Entity& e : all)
        if (e.alive && on_gang_lists(e, g, all)) bill += static_cast<std::int16_t>(e.wage);
    return bill;
}

}  // namespace goc::core
