// Section 15 — mobile-entity list (all walks
// byte-exact; tag 15 = plain 48-byte M base and tag 31 = ScheduledOrg with
// schedule tail were resolved from the pristine exe's vtables this session).
// Cursor-exact on all 30 installed scenario files (oracle).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "data/codec/dat_codec.h"

namespace goc::data {

// One top-level section-15 record, flattened for the sim/render layers.
struct MobileRecord {
    std::uint8_t tag = 0;        // section tag (== class type byte)
    std::uint8_t kind = 0;       // tag-13: typeIdx (0/1/2 = cars); else == tag
    std::uint8_t line = 0;       // tag-8 el-train: line index (trailing u8)
    std::uint8_t heading = 0;    // tag-8 el-train: the +0x4A heading byte (A)
    bool city_reserve = false;   // S26: section 5 L6, the city+0x124 reserve (0x453BC8)
    std::uint16_t fine_col = 0;
    std::uint16_t fine_row = 0;
    std::int8_t sub_x = 0;       // 0..95 world px within the cell
    std::int8_t sub_y = 0;
    int gang = -1;               // AO2 family: flags84 & 0x1F (0-3; 15 = none)
    std::uint32_t id = 0;        // global entity id (0 for descriptors)
    // Person sprite bytes: PLACE13 w0 (appearance
    // row for persons / furniture type record for vehicles), b0 (facing +0x0E),
    // b2 (frame +0x0F), b3 (detail +0x11), and animId (+89: CO family = 2nd
    // byte after M; PCORE family = hi byte of the first +88 word).
    std::uint16_t sprite_row = 0;
    std::uint8_t facing = 0;
    std::uint8_t frame = 0;
    std::uint8_t detail = 0;
    std::uint8_t anim_id = 0;
    // The CO family's +88 byte, the anim set +0x58
    // (Actions.xtx row). Read for the police / F.B.I. walks (tags 17-20); every stock
    // scene authors a constable's set as his weapon +0x73 (rifle 1 / shotgun 2 / pistol 9).
    std::uint8_t anim_set = 0;
    // / (I19/K21): the PCORE (small family,
    // tags 8/9/11/12/13) flag bits the per-tick mover 0x611300 reads
    // (@0x6113B6: suppressed and not mounted -> return before movement).
    // The loader 0x610430 unpacks the stream's +96 byte bit 0 into flags96
    // bit 7 (suppressed / inside) and the +84 byte bit 5 into flags84 bit 2
    // (mounted). Live stock data (101 s14 civilians + 119 s14 cars over
    // Scene1-10). The runtime writers are settled: the
    // weekly rollover re-rolls it 1-in-7 on every car, so TrafficSystem applies
    // the stop to the ambient cars it binds. False for every non-PCORE record.
    bool suppressed = false;
    bool mounted = false;
    // The PCORE +0x54 flicker bits (0 and 7) from the +84 packed
    // byte (0x610430). Only the train head / carriages read them.
    std::uint8_t flags54 = 0;
    std::int8_t heading_off = 0;   // A: +0x4B (PCORE vehicles)
    // C: the PCORE part block, every vehicle kind (0x610430).
    bool has_aux = false;
    std::uint8_t aux_n = 0, aux_cursor = 0;
    std::array<std::int8_t, 8> aux_phase{}, aux_dir{};
    // +0x12C, the persistent trip target (0xFFFF = none).
    std::uint16_t target_col = 0xFFFF, target_row = 0xFFFF;
    // S2: the PCORE mover image (tags 12 / 13 are applied to Entity::pcore_mover).
    std::shared_ptr<const goc::core::VehicleMoverState> mover;
    // Lane GAPMISC: PCORE vehicles' +0x48 stride byte and the packed +0x158 byte (bit 5 -> bit 2),
    // what the tram weekly 0x622790 rebuilds the stride from. Data only.
    std::uint8_t speed48 = 0;
    std::uint8_t pk158 = 0;
    // Tag-15 occupier extras: per-gang attitude bytes
    // (stream +14/+18) and the racket-owner bits (stream byte 40; 0 = none,
    // 1..4 = gang+1).
    std::uint8_t hostility[4] = {128, 128, 128, 128};
    std::uint8_t fear[4] = {128, 128, 128, 128};
    // The +0x20 per-gang channel (stream +22..25; 0x5A4380 getter).
    std::uint8_t crime[4] = {0, 0, 0, 0};
    std::uint8_t racket_owner = 0;
    // HOODREC skill bytes (+0xAC..+0xB5; tags 28/29/31): stealth = idx 4,
    // intimidation = idx 6 (combat/extortion inputs).
    std::uint8_t stealth = 128;
    std::uint8_t intimidation = 128;
    std::uint8_t firearms = 128;
    // Business = idx 3 (+0xAF), Organisation = idx 9 (+0xB5).
    std::uint8_t business = 128;
    std::uint8_t organisation = 128;
    // Person bytes (0 on records without the block):
    // M base +0x3C/+0x3D name indices, +0x3E/+0x3F home cell, +0x28 bits
    // 1-4 ethnic group; AO2 +0x80 Intelligence, +0x7E wage, +0x9A demand;
    // HOODREC +0xC4 carried weapon. has_ao2 = the AO2 block was walked.
    std::uint8_t first_name = 0, second_name = 0, ethnic = 0;
    std::uint8_t nick_name = 0;   // T1: AO2 byte 1 -> +0x70, the nickname index
    // M stream 34..39 -> +0x24 face bits (0x44CC60),
    // stream 44 -> +0x28 bit 0 (set = female).
    std::uint32_t face_bits = 0;
    std::uint8_t gender_bit = 0;
    bool has_m = false;   // The M base (rd_m48) was read, so gender_bit is authored
    // Lane GAPMISC r2: the M base's +0x24 life state (bits 27..29, 0x5A3140 L86; 2 = dead).
    std::uint8_t life_state = 0;
    std::uint8_t home_col = 0, home_row = 0;
    // The M base's +0x44 cadence byte (stream +13; 0x5A3140 f.46). Seeds a stock
    // newspaper org's own counter (0x6EFCE0 f.36).
    std::uint8_t tick44 = 0;
    std::uint8_t intelligence = 0;
    std::uint8_t age = 0;     // +0x9D, weeks served (0x4A6C60 reads it)
    // AO2 +0x9C loyalty (0x44A350 L44, stream byte 14 of the block). The
    // weekly person reset 0x460300 moves it (+4 paid, -4..-64 underpaid) and a
    // member under 0x10 leaves the gang. Carried by every AO2 walk: the gang
    // command's own person, tags 26 / 27 / 28 / 29 / 31. 128, the Entity
    // default, on a record without the block.
    std::uint8_t loyalty = 128;
    // AO2 +0x84, the whole dword (0x44A350 reads it at once): the low five bits are
    // the gang code; take bits 0x200000 (settled) and 0x100000
    // (leaving) from it.
    std::uint32_t flags84 = 0;
    std::uint16_t wage = 0, wage_demand = 0;
    std::uint8_t weapon = 0;
    bool has_ao2 = false;
    // The accountant record's +0xF8 byte (the Evade Tax toggle; the last byte of the
    // 70-byte tail). 0 on every other record; every stock accountant authors 0.
    std::uint8_t evade_tax = 0;
    // HOODREC +0xAC Arson / +0xAD Fists / +0xAE
    // Driving / +0xB1 Explosives / +0xB4 Knives (has_skills = walked).
    std::array<std::uint8_t, 5> skills_aux{128, 128, 128, 128, 128};
    bool has_skills = false;
    // HOODREC tail byte 11 -> +0xB8 bit 1 (0x449F00), Entity::order_ended.
    bool order_ended = false;
    // The tag-31 lieutenant armory +0x184..+0x198.
    std::array<std::int32_t, 6> lt_armory{};
    // The tag-31 record's +352 blob, the team name (up to its NUL).
    std::string team_name;
    // Teamsched r21: a saved class-28 / 31 person's +0x154 car slot as the car's id +0x80 (0x4D82A0 /
    // 0x4D8340); 0 = none. Read only: the import rebuilds a lieutenant's cars from the held counts, so
    // no car entity carries the id (TEAMSCHED round 21).
    // On a vehicle nested under a saved lieutenant this is the inverse
    // link (owning lieutenant's id). A garage car has no owner.
    std::uint32_t car_id = 0;
    // (1): a class-35 newspaper org's office fine cell (Pos6 +0xCC /
    // +0xCE, reader 0x6EF380 @0x6EF3CA); -1 on every other record.
    std::int16_t office_col = -1, office_row = -1;
    // S36: a section-5 L1 class-24 record's +0x70/+0x72 cell (Pos6, load
    // 0x468BE0 -> 0x6062F0), the centre of its 0x4692D0 opinion spread; -1 on
    // every other record.
    std::int16_t anchor_col = -1, anchor_row = -1;
    // Law-enforcement stat quartet (+0x70..+0x73; tags 17/18/19/20
    // walks,)
    // : [0] melee(>>5)/interrogation(>>3),
    // [1] firearm skill, [2] ranged dodge, [3] weapon id (1 rifle /
    // 2 shotgun / 9 pistol in the stock scenes). All-zero when the record
    // is not a law-enforcement walk.
    std::array<std::uint8_t, 4> police_stats{};
    // Patrol/order area bitmap A (OTGT +36): w x h,
    // 1 bit per block MSB-first. Captured from the record's FIRST order
    // (police sergeants ship a 40x32 beat area); empty when absent.
    std::uint32_t area_w = 0, area_h = 0;
    std::vector<std::uint8_t> area_bits;
    bool block_in_area(int bcol, int brow) const {
        if (area_bits.empty() || bcol < 0 || brow < 0 ||
            static_cast<std::uint32_t>(bcol) >= area_w ||
            static_cast<std::uint32_t>(brow) >= area_h)
            return false;
        const std::size_t idx = static_cast<std::size_t>(brow) * area_w + bcol;
        const std::size_t byte = idx >> 3;
        return byte < area_bits.size() &&
               (area_bits[byte] & (0x80u >> (idx & 7))) != 0;
    }
};

// The PCORE vehicle bytes onto the entity (the target +0x12C, the heading offset
// +0x4B, and the loaded part block of every kind; no block read = the lazy init from the type record).
inline void apply_pcore_vehicle_bytes(goc::core::Entity& e, const MobileRecord& m) {
    e.target_col = m.target_col;
    e.target_row = m.target_row;
    e.heading_off = m.heading_off;
    if (m.mover && (m.tag == 12 || m.tag == 13)) e.pcore_mover = m.mover;
    if (!m.has_aux) return;
    e.aux_n = m.aux_n < goc::core::kAuxParts ? m.aux_n : static_cast<std::uint8_t>(goc::core::kAuxParts);
    e.aux_phase = m.aux_phase;
    e.aux_dir = m.aux_dir;
    e.aux_cursor = m.aux_cursor;
}

// Copy the person bytes onto a sim entity (both loaders).
inline void apply_person_bytes(core::Entity& e, const MobileRecord& m) {
    e.weapon = m.weapon;
    if (m.has_m) e.look_tick = m.tick44;   // carry r10 (3.B): +0x44 as the file has it (0x5A3140 f.46)
    if (m.has_skills) e.skills_aux = m.skills_aux;
    if (m.has_skills) e.order_ended = m.order_ended; // +0xB8 bit 1, as the file has it
    e.lt_armory = m.lt_armory;
    e.evade_tax = m.evade_tax != 0;                  // The accountant's +0xF8
    e.team_name = m.team_name;                       // (+352)
    e.ethnic = m.ethnic;
    // The stream's +0x24 face word. A record without the M base
    // carries 0 and keeps whatever its loader set.
    if (m.face_bits != 0) e.face_bits = m.face_bits;
    // Step 5: the gender bit (+0x28 bit 0) is the record's whenever it carries the M
    // base (0x44CC60 reads it unconditionally), not only when the face word is non-zero.
    if (m.has_m && e.gender == 0) e.gender = m.gender_bit ? 2 : 1;   // 1 male, 2 female
    e.first_name = m.first_name;
    e.second_name = m.second_name;
    if (m.has_ao2) e.nick_name = m.nick_name;   // T1: +0x70 (AO2 persons only)
    if (m.has_ao2) {                      // M -> CO -> ACTOR -> AO2 persons
        e.home_col = m.home_col;
        e.home_row = m.home_row;
        e.has_home = true;
        e.intelligence = m.intelligence;
        e.wage_demand = m.wage_demand;
        e.age_base = m.age;
        // +0x9C as authored (Scene1: 64..255 over its 141 gang people, none
        // on 128); a record without the block keeps the loader's value.
        e.loyalty = m.loyalty;
        // The +0x84 bits as authored (Entity::settled / leaving).
        e.settled = (m.flags84 & 0x200000u) != 0;
        e.leaving = (m.flags84 & 0x100000u) != 0;
        e.watch_scatter = (m.flags84 & 0x800000u) != 0;
        e.hoods_txt = (m.flags84 & 0x400000u) != 0;       // The Hoods.txt men
        // +0x84 bits 8..11 are the identity bits (0x4615A0 sets
        // them, 0x461600 tests them); 0x44A350 reads the dword whole and no setter runs at a
        // scenario load, so the week-0 bits are the authored ones (Scene1: 87 of its 141 gang
        // people 0xF). The own gang's bit (the code, bits 0..4) is implied by
        // Entity::identity_known_to and not stored.
        {
            std::uint8_t ident = static_cast<std::uint8_t>((m.flags84 >> 8) & 0xFu);
            const std::uint32_t own = m.flags84 & 0x1Fu;
            if (own < 4) ident = static_cast<std::uint8_t>(ident & ~(1u << own));
            e.identity_known_mask = ident;
        }
        // Retail pays the authored +0x7E. The weekly wages lane
        // +0x4FC equals the 0x6D3B20 bill of these words from the first week
        // (Scene1 g0 3138), on top of the businesses' running costs.
        e.wage = m.wage;
        e.baked_wage = m.wage;
    }
}

// Optional section-12 schedule. The record walkers know which fields
// exist, but the references live in a separate stream in a different order.
struct CrewFixups;
struct HoodLink {
    std::uint32_t id, head, lieutenant;
    bool has_head, has_lieutenant;
};
struct CrewLinks {
    std::vector<HoodLink> records;
    std::size_t cursor = 0;  // byte just after the four gangs
    bool ok = false;
};

struct Section15 {
    std::vector<MobileRecord> records;   // top-level records only
    std::size_t embedded = 0;            // nested records consumed (squads, carriages)
    std::size_t name_sets = 0;           // trailing NameSet list count
    bool ok = false;                     // cursor landed exactly on section end
    std::size_t constructor_draws = 0;   // saved object creation before the first planning turn
};

// Parse a section-15 payload. Returns ok=false (records kept up to the failure
// point cleared) if the walk desyncs. `save_dialect` selects the save-side
// stream deltas (D2/D4/D5/D7/D12/D14) and the
// save-only tags 30/33/34 (gang command + departments).
Section15 parse_section15(const Bytes& payload, bool save_dialect = false, CrewFixups* fixups = nullptr);

// One section-5 L2 tag-36 HQ-patrol spy (class vtable 0x780D28;
// its deser 0x630D80 after the actor block): u32 {lo16 +0x90 waypoint index,
// byte 2 +0x99 (0 -> 1)}, u32 +0x94 slot, u8 +0x98, four 6-byte waypoints
// +0x76/+0x7C/+0x82/+0x88 through 0x6062F0 (u16 col, u16 row, u8 sub x,
// u8 sub y; col 0xFFFF = empty), then (save dialect only) u8 +0x9A.
struct SpyWaypoint {
    std::uint16_t col = 0xFFFF, row = 0xFFFF;
    std::uint8_t sub_x = 0, sub_y = 0;
};
struct SpyRecord {
    MobileRecord base;
    std::uint16_t wp_index = 0;    // +0x90
    std::uint8_t b99 = 1;          // +0x99
    std::uint32_t slot = 0;        // +0x94
    std::uint8_t b98 = 0;          // +0x98
    std::uint8_t b9a = 0;          // +0x9A (save dialect)
    SpyWaypoint wp[4];
};

// Section 5 — the 8 static/building entity sub-lists + the mayor tail
// (grammars shared with section 15).
// The recode previously parsed only L1; lists 2-8 carry the OWNERSHIP data:
// L8 = one tag-15 occupier/racket marker per business (571-1934 per scene —
// with the section-15 markers they cover 100% of business masters), L4 = the
// four class-35 newspaper organisations ((1), the
// recode's old "gang supply depots" label was wrong; 8 tag-25 sub-entities
// each), L2 = HQ spies,
// L5/L6 = the dormant-hood + specialist reserve pools, L7 = crime events.
struct Section5 {
    std::vector<MobileRecord> l1;         // sub-list 1 in FILE ORDER (tags 16/24)
    std::vector<SpyRecord> spies;         // L2 tag-36 HQ-patrol spies
    std::vector<MobileRecord> newspaper_orgs;  // L4 class-35 newspaper orgs
                                               // ((1); city+0x44 list)
    // Each org's tag-25 walkers, parallel to newspaper_orgs.
    std::vector<std::vector<MobileRecord>> reporters;
    std::vector<MobileRecord> dormant_hoods;  // L5 tag-29 (usually off-map)
    std::vector<MobileRecord> reserve;    // L6 tags 26/27/29 specialist pool
    std::vector<MobileRecord> occupiers;  // L8 tag-15 occupier/racket markers
    std::optional<MobileRecord> mayor;    // tail tag-32 (flag = 1 in every scene)
    std::uint32_t mayor_counter = 4;      // tail u32 -> org+0xB8
    std::size_t props = 0;                // L3 street-prop records (walked only)
    // The L3 records ARE the bird flocks (class 6, vtable 0x7809C8, scenario
    // reader 0x447300; parts vtable 0x780988, reader 0x447230), kept.
    struct BirdPartRecord {
        std::uint16_t col = 0xFFFF, row = 0xFFFF;
        std::int8_t sub_x = 0, sub_y = 0;
        std::uint8_t facing = 0, facing_flip = 0, frame = 0, detail = 0;   // +0xE/+0x10/+0xF/+0x11
        std::uint16_t model = 0;   // +0xC
        std::int32_t wobble = 0, wobble_step = 0;   // +0x1C / +0x20
    };
    struct BirdRecord {
        BirdPartRecord lead;
        std::int32_t dx = 0, dy = 0;   // +0x24 / +0x28
        bool has_a = false, has_b = false;
        BirdPartRecord a, b;   // +0x2C / +0x30
    };
    std::vector<BirdRecord> birds;
    std::size_t crime_events = 0;         // L7 records (stock: 0)
    bool ok = false;                      // cursor landed exactly on section end
};

Section5 parse_section5(const Bytes& payload, bool save_dialect = false, CrewFixups* fixups = nullptr);

// ---------------------------------------------------------------------------
// Section 14 — traffic system (18_scenario_files §14): the 7 x 11-byte traffic
// TYPE-RECORD tuning bank, the singleton street train (tag-9 walk: master +
// 4 carriages), the el-train fleet (64 in every stock file, tag-8 walk with a
// line-index byte), and the ambient stock (plain PCORE civilians + typed
// cars). Identical dialects.
struct Section14Traffic {
    std::array<std::uint8_t, 77> type_records{};  // -> city+9446 (byte-identical
                                                  //    in all 19 pristine files)
    MobileRecord street_train;                    // tag 9 master (city[134])
    // 0x52B570. The scenario loader resets the stop and brake
    // words to the actual station, but keeps the loaded consist.
    std::uint8_t train_count = 0;
    std::vector<MobileRecord> carriages;          // its 4 PCORE carriages
    std::vector<MobileRecord> el_trains;          // tag 8 fleet (city+0x21C)
    std::vector<MobileRecord> civilians;          // ambient PCOREs (city+0x23C)
    std::vector<MobileRecord> vehicles;           // {u8 typeIdx; PCORE} (city+0x25C)
    bool ok = false;                              // cursor-exact walk
};

Section14Traffic parse_section14(const Bytes& payload, bool save_dialect = false);

// Section 22 — door/guard-post entities (two lists; 12 + 12 in every shipped
// file). Tag21 = ACTOR + u8[16] key block + u8; Tag22 = ACTOR + u8 + u8[16].
struct DoorRecord {
    MobileRecord base;                    // ACTOR placement/id/gang
    std::array<std::uint8_t, 16> keys{};  // the 16-byte block (semantics open)
    std::uint8_t extra = 0;               // the lone byte (before/after by tag)
};
struct Section22Doors {
    std::vector<DoorRecord> doors21;
    std::vector<DoorRecord> doors22;
    bool ok = false;
};

Section22Doors parse_section22(const Bytes& payload, bool save_dialect = false, CrewFixups* fixups = nullptr);

// Section 10 — law-enforcement departments (FBI first, then police; both
// present flags = 1 in every shipped file). Data-captured for fidelity: the
// live recode staffing currently derives from the section-15 station rosters
// These shipped-force records are exposed so a
// staffing consumer can adopt them without re-walking the stream.
struct Section10Force {
    bool fbi_present = false;
    bool police_present = false;
    MobileRecord fbi_head;                    // embedded dept actor (+72)
    MobileRecord police_head;
    // Lane gaptraffic r24: the department's Pos6 +0xEE8 / +0xEEA (0x44D4F0, read right after
    // the embedded chief actor: col, row, then two sub bytes). The point the cars the formers make
    // are set down from (vt+0x3C onto dept +3816). -1 when the stream carries no police record.
    int police_hq_col = -1, police_hq_row = -1;
    // Lane gaptraffic r25: the F.B.I. department's Pos6 +0x158 (0x4467F0: +344 col, +346 row,
    // +348 / +349 two sub bytes; the point 0x4F6ED0 sets the raid detail's van down from).
    int fbi_hq_col = -1, fbi_hq_row = -1;
    std::vector<MobileRecord> fbi_agents;     // tag-20 squad leads
    std::vector<MobileRecord> fbi_staff;      // tag-19 staff: the squads' members, then the loose pool
    std::size_t fbi_pool_from = 0;            // fbi_staff[fbi_pool_from..] = the pool +0xD8
    std::array<std::size_t, 5> squad_counts{};  // ranges in sergeants, in list order
    // One slot per backup squad. A squad on foot still occupies its position.
    std::vector<std::optional<MobileRecord>> patrol_cars;
    std::vector<MobileRecord> sergeants;      // tag-18 squad leads (4/5 lists flat)
    std::vector<MobileRecord> constables;     // tag-17 loose constables
    std::vector<MobileRecord> squad_constables;  // tag-17s embedded in squads
    std::size_t fbi_vehicles = 0;             // dept pool vehicles
    std::size_t police_vehicles = 0;
    std::size_t squad_vehicles = 0;           // patrol cars attached to squads
    std::array<std::uint32_t, 24> queue_depths{};  // dispatch-queue seeds
    bool ok = false;
    std::size_t constructor_draws = 0;   // saved object creation before the first planning turn
};

Section10Force parse_section10(const Bytes& payload, bool save_dialect = false);

// ---------------------------------------------------------------------------
// Sections 6-9 — the four GangCommand blobs, EXACT walk (18_scenario_files
// §6-9 + p6 §3.1). Replaces the old grid-anchor cash/name heuristic: every
// field below is read at its true stream position, and the roster
// (boss/lieutenants/owners/hoods/reserve/vehicles/org-tree) is captured
// instead of skipped.
struct GangBitGrid {
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint8_t> bits;   // ceil(w*h/8) bytes, MSB-first per row
    bool get(std::uint32_t x, std::uint32_t y) const {
        if (x >= w || y >= h) return false;
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        return (i >> 3) < bits.size() && (bits[i >> 3] & (0x80u >> (i & 7))) != 0;
    }
};

struct GangDetail {
    std::string boss_first, boss_last, boss_nick;  // 3 x 14 chars
    std::string display_name;         // char[20] @+700 (the HUD gang name)
    int hq_col = -1, hq_row = -1;     // first HQ tile record (Pos6 words 0/1)
    std::int8_t hq_sub_x = 48, hq_sub_y = 48;   // 0x4474A0
    int hideaway_col = -1, hideaway_row = -1;   // second tile record (+726, the hideaway)
    std::array<std::int32_t, 6> budgets{};  // the 6 budget dwords @+298
    std::array<std::uint32_t, 4> war{};     // gang+1211 per-rival stance/at-war
    std::array<std::uint8_t, 7> profile{};  // gang+1204 personality bytes
    std::int32_t cash = 0;            // gang+0x514 starting treasury
    std::int32_t reserve_cash = 0;    // gang+0x518
    std::int32_t member_count = 0;    // gang+0x528
    // Runtime-overlay fields (retail-save import lane; 0 in every stock
    // scenario, live in mid-game retail saves — p6 §3.1 positions):
    std::uint8_t runs_for_office = 0; // +1227 (campaign entered)
    std::uint8_t is_mayor = 0;        // +1228 (election winner latch)
    std::uint8_t convicted = 0;       // +1229 (boss conviction latch)
    std::uint32_t straight_weeks = 0; // +1256 weeksGoneStraight (win >2)
    std::uint32_t news_latch = 0;     // +1260 the paper's once-per-gang
                                      // milestone bits
    std::array<std::uint8_t, 16> heat{};    // +1324 "heat" = gang+0x52C
                                            // hostility-event window
                                            // (applied by
                                            // apply_retail_overlay)
    // The five HoF baseline dwords +1232..+1248 (the 0x667DA0
    // scorer adds them to the live metrics: kills base, blocks base,
    // members base, wealth base, crime base — the "+0x4D0
    // five dwords" question RESOLVED). Stock scenes ship zeros; retail
    // saves carry a career's accumulations.
    std::array<std::int32_t, 5> hof_base{};
    std::array<std::int32_t, 9> ledger{};   // +1264..+1284 LIFETIME ledger
                                            // rows (never reset in retail —
                                            // resolved: rows
                                            // [0]/[1] feed the HoF crime
                                            // composite)
    bool has_accountant = false;      // 0x110 specialist attached
    bool has_lawyer = false;          // 0x128 specialist attached
    MobileRecord accountant;          // the attached 0x110 record (tag 26)
    MobileRecord lawyer;              // the attached 0x128 record (tag 27)
    MobileRecord boss;                // the AO2 boss person (tag stamped 30);
                                      // boss.id = the GangCommand's own entity
                                      // id — the value section 12's racket
                                      // OptIds resolve to
    std::uint8_t gang_index = 0xFF;   // +248 gang index (0x61FCA0 tests
                                      // [racketOwner + 248] == g; stock: the
                                      // section index 0..3)
    std::vector<MobileRecord> lieutenants;  // both tag-31 lists, file order
    // How many of `lieutenants` came from the FIRST list -
    // the one GangCommand_Load 0x4474A0 banks on +0xFC (the book's roster); the
    // rest are the second list, banked on +0x11C.
    std::size_t lieutenants_first = 0;
    std::vector<MobileRecord> owners;       // tag-28 business runners
    std::vector<MobileRecord> hoods;        // both tag-29 lists, file order
    // The tag-29 hoods nested inside a lieutenant's own lists (0x44AFB0's Team
    // base and two hood lists). Scene1 ships 1 / 1 / 1 / 20 of them for gangs
    // 0..3; the wage bill 0x6D3B20 walks them.
    struct CrewHood {
        std::size_t lieutenant = 0;         // index into `lieutenants`
        MobileRecord record;
    };
    std::vector<CrewHood> crew_hoods;
    std::vector<MobileRecord> reserve;      // mixed 26/27/29 (+save 28/31)
    std::vector<MobileRecord> vehicles;     // tagged 12/13 PCOREs
    std::size_t id_pairs = 0;               // 8-byte id-pair CList count
    std::size_t id_refs = 0;                // trailing 4-byte id-list count
    std::size_t org_tree_nodes = 0;         // 0 = no tree serialized
    // The 3 bit-grids, authored at the ORIGINAL map dims even on grown maps:
    // A/B at block resolution (stock 40x32; A = the territory mask the old
    // grid-anchor heuristic keyed on), C at fine resolution (200x160).
    GangBitGrid grid_a, grid_b, grid_c;
    std::array<std::int32_t, 26> stats{};   // GANG-STATS block front (u32 x 26)
    std::size_t stats_people = 0;           // stats-block person list count
};

struct GangSections {
    std::uint8_t human = 0;               // section-6 preamble
    std::array<std::uint8_t, 4> colour{}; // colour map
    std::array<std::uint8_t, 4> ai{};     // AI flags (0,1,1,1 stock)
    std::array<GangDetail, 4> gangs;
    bool ok = false;                      // all four sections cursor-exact
    std::size_t constructor_draws = 0;   // saved object creation before the first planning turn
};

// `sections` = the full container; reads ids 6..9. ok=false when any of the
// four is missing or its walk is not cursor-exact.
GangSections parse_gang_sections(const std::vector<Section>& sections,
                                 bool save_dialect = false, CrewFixups* fixups = nullptr);

// ---------------------------------------------------------------------------
// Section 18 — last-week report + weekly stats history (18_scenario_files
// §18): save dialect opens with 13 length-prefixed report strings (D11),
// then the roster-item list (D15/D16 head condition), the pair list, the
// {u32,u32} stats-manager pair and the 768-byte block = 8 weekly stats rows
// x 24 i32 — the graphs page's history, the retail-save import's only
// non-entity runtime payload outside the section-2 week counter.
struct Section18Report {
    std::vector<std::string> strings;        // save dialect: 13 (else empty)
    std::uint32_t roster_items = 0;          // walked, not retained
    std::uint32_t pair_count = 0;
    std::uint32_t mgr200 = 0, mgr201 = 0;    // -> mgr[200]/mgr[201]
    std::array<std::array<std::int32_t, 24>, 8> stats_rows{};
    int stats_rows_used = 0;                 // rows with any nonzero value
    bool ok = false;                         // cursor-exact walk
};

Section18Report parse_section18(const Bytes& payload, bool save_dialect = false);

}  // namespace goc::data
