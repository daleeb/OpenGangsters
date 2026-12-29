// Procedural city generator — port of the original's New Game path
//   0x72BA90 case 2 -> 0x654C50 Game_SetupNewCity -> 0x5330C0 CityGen_Generate.
//
// The generator produces the SAME in-memory city model the scenario loader
// builds (CityGrid cells + block zones/LVs, EconState, gangs, entities), so
// the weekly economy / justice / traffic systems run on it unchanged; the
// World installs the bundle via World::load_generated (the shared post-load
// bind tail).
//
// From GOCS v301 a fully loaded game uses the same MSVC sequence for
// placement, cell looks, occupiers, trains and props. Old saves and tools
// without the look tables keep the two-stream recipe checked by
// Missing looks omit draws and cannot reproduce
// a game seed on the shared stream.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "data/gangs.h"
#include "core/entity/appearance.h"
#include "core/move/birds.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/spy_patrol.h"
#include "core/police/fbi_pool.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/name_roll.h"
#include "data/names/names_dat.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"

namespace goc::core {

class CustomRules;

// ---- appearance tables (locations.dat rec20/rec24, passed as plain data
// so goc_core keeps zero assets-layer dependency; the app fills these from
// assets::LocationsDat) -------------------------------------------------
struct BuildDefRecipe {
    std::vector<std::uint8_t> variants;  // rec24 choice-group ids (empty = flat)
    std::uint16_t base_tile = 0;         // ground-level 52-byte template id
};
struct TileChoiceLists {
    std::vector<std::uint16_t> t0, t1, t2;  // middle / penultimate / roof pools
};
struct AppearanceTables {
    std::vector<BuildDefRecipe> defs;        // rec20, index = def template id
    std::vector<TileChoiceLists> groups;     // rec24
    std::vector<std::int32_t> cat_base;      // category_base (stock 14 entries)
    std::vector<std::uint16_t> table_d;      // def_tile_lo pool (stock 541..544)
    std::vector<std::uint16_t> table_e;      // def_tile_hi pool (stock 545..548)
    bool ok() const {
        return !defs.empty() && !groups.empty() && cat_base.size() >= 14 &&
               table_d.size() >= 4 && table_e.size() >= 4;
    }
};

// ---- parameters (the menu blob city+0x25A8 equivalents) -----------------
struct CityGenParams {
    int width = 40;             // blocks across (stock New Game 40)
    int height = 32;            // blocks down (stock 32; generator is W/H-safe)
    std::uint32_t seed = 1;     // layout LCG seed
    int difficulty = 1;         // 0/1/2 -> economy strength 80/100/120
                                // (city+0x25BC — the ECONOMY selector)
    // AI difficulty byte (city+0x25BD) — the GangCommand ctor's personality
    // band selector (0x6CAB20 @0x6CB1DD switches on THIS byte: 0 -> rows
    // 0-7, 1 -> +8, 2 -> +16, default -> %24; IDA-verified). The
    // recode's 4-value menu scale: 0 Passive / 1 Normal / 2 Aggressive /
    // 3 Random — same mapping as the succession re-roll (world.cpp).
    int ai_difficulty = 1;
    int opponents = 3;          // AI gangs (1..3, a custom game up to 7); total gangs = opponents+1
    int gang_count() const { return std::clamp(opponents, 1, rules ? kMaxGangs - 1 : kGangs - 1) + 1; }
    GangSlots gang_slots() const { return {std::max(kGangs, gang_count())}; }
    int starting_cash = 30000;  // city[2416]
    int starting_crew = 6;      // city[2417], clamped 2..50
    std::string player_name;    // human gang display name (empty = rolled)
    // The 0x666CC0 appearance tables for the generated
    // civilians (null / not ready = the legacy rand%400 row).
    const PersonLookTables* person_looks = nullptr;
    // (GOCS v80): the pre-v80 roster, for a "New City #<seed>" save
    // stamped below 80 (core::regen_merged_roster). It merged the 0x844 command and the
    // 0x284 v74 into one tag-31 boss, ranked the 0xCC v73 28 with no crew head and named
    // the gang after that boss's team. Off: the command is the boss (tag 31 / class 30),
    // v74 the tag-28 / class-31 lieutenant and v73 a hood under him (0x6CC190).
    bool merged_roster_pre_v80 = false;
    // G2B (GOCS v88): the human command's New Game identity blob (unk_902944, the
    // Change Details page: forename / nickname / surname strings, the gender bit, the
    // ethnic group), which 0x6CBE10's named arm copies onto slot 0's command. Empty
    // forename and surname = an unnamed blob (the command keeps his rolled bytes).
    struct LeaderIdentity {
        std::string first, nick, last;
        bool female = false;
        int ethnic = -1;   // -1 = keep the rolled group
        // V3 (GOCS v91): the blob's face word (a2 + 12; the menu's head id
        // and parts, MenuState::face_bits), 0 = none.
        std::uint32_t face = 0;
    } leader;
    // G2B (GOCS v88): the generator before v88, for a "New City #<seed>" save stamped
    // below 88 (core::regen_pre_v88): no 0x460640 attitude draws on the commands, no
    // 0x4615A0 known bits, no blob identity and the staged garage instead of the starting
    // cars (VictoryInfo::starting_vehicles = -1).
    bool generator_pre_v88 = false;
    // V3 (GOCS v91): the generator before v91 (core::regen_pre_v91): no roster
    // man's own 0x460640 draws (their +0x20 stays 0) and no blob face word on the human
    // command.
    bool generator_pre_v91 = false;
    // Y4 ((3), GOCS v93): the generator before v93 (core::regen_pre_v93): each
    // starting car on the recode's lane berth by the HQ, not 0x6161E0's spiral from the HQ
    // position (VictoryInfo::starting_cars_at_hq off).
    bool generator_pre_v93 = false;
    // / (GOCS v105): true for a pre-v105 save's city, whose
    // roster men took row 3 and no 0x666CC0 look or pose roll (PT3).
    bool generator_pre_v105 = false;
    // (L22, GOCS v139): the pre-v139 roster's CharGen fill order and labelled
    // column mapping (core::regen_pre_v139).
    bool generator_pre_v139 = false;
    // (GOCS v108): true for a pre-v108 save's city, whose department the
    // generator built as max(24, Constants[8] / 2) men with two tag-18 sergeants (PT12);
    // a v108 city builds 0x56D040's Constants[8] tag-17 constables.
    bool generator_pre_v108 = false;
    // W51L29 (GOCS v165): the generator before v165 (core::regen_pre_v165): the band
    // tail seeds the HQ fronts and walks the grid's own extent, the roster men's +0x20
    // stays the 0x460640 loop's value (+20 for every gang), a surname-only identity blob
    // takes the named arm and the gang is named params.player_name.
    bool generator_pre_v165 = false;
    // (GOCS v196): true for a pre-v196 save's city, whose generator did not roll the
    // F.B.I. agents (0x4F3EA0's loop); the load rolls the pool itself (core::regen_pre_v196).
    bool generator_pre_v196 = false;
    // Lane gapcity (GOCS v204): true for a pre-v204 save's city, whose parks, civics and
    // rail-over-avenue pylons the generator built with the old stand-ins (a full street ring
    // with lamp props, wall pieces, a per-cell tree roll; the generic civic ring; one decor-
    // placed pylon per cell) - core::regen_pre_v204. Not retail: kept so the save meets its city.
    bool generator_pre_v204 = false;
    // Lane people2 (GOCS v215): true for a pre-v215 save's city, whose step 20 made
    // min(blocks / 5, 150) + C[0] - 150 civilians (core::regen_pre_v215). Not retail: kept so the
    // save meets its city.
    bool generator_pre_v215 = false;
    // (lane simrest, GOCS v254 placeholder): true for a pre-v254 save's
    // city, whose warehouse blocks (0x545A40 case 10, the 0x54D3E0 fallbacks) took the shed /
    // yard looks with one rotation roll and no per-cell NP +64 (core::regen_pre_v254). Not
    // retail: kept so the save meets its city.
    bool generator_pre_v254 = false;
    // CITYGEN-PREMIUM-0x54E450 (lane simrest round 4, GOCS v258 placeholder): true for a
    // pre-v258 save's city, whose premium corner blocks (0x545A40 case 16) were the stand-in
    // (one business on (2, 1), a Lot on the centre, six type-6 yard cells) rather than
    // 0x54E450's layout (core::regen_pre_v258). Not retail: kept so the save meets its city.
    bool generator_pre_v258 = false;
    // (lane simrest round 5, GOCS v259 placeholder): true for a pre-v259
    // save's city, whose class-24 records were four EntityKind::Building anchors on the civic
    // POIs and the church keepers as props, made before the civilians, rather than 0x654C50
    // step 23's four Building keepers after them (core::regen_pre_v259). Not retail: kept so the
    // save meets its city.
    bool generator_pre_v259 = false;
    // B-KITCHEN-BUILDERS (lane simrest round 6, GOCS v272 placeholder): the mixed blocks
    // (0x545A40 cases 15 / 17 / 18) run 0x54D850 and the stand-in soup-kitchen phase is gone. A
    // pre-v272 save keeps the stand-in (core::regen_pre_v272). Not retail.
    bool generator_pre_v272 = false;
    // B-KITCHEN-BUILDERS / (lane simrest round 8, GOCS v276 placeholder): the
    // generated soup kitchens (0x54E450 / 0x54D850 fill passes, 0x55E8B0(cell, 0)) make their M
    // occupier record, 0x5A1580 + the keeper init 0x5A2CD0 (the owner pairs and the rest of its
    // draws on the decor stream), which the pre-v276 generator never made
    // (core::regen_pre_v276). Not retail: kept so the save meets its city.
    bool generator_pre_v276 = false;
    // (lane simrest round 9, GOCS v277 placeholder): a pre-v277 save's city has the shops'
    // old rolls (master() 0x1A5 before 0x1A3, before the look) and the step-28 occupier fixup
    // instead of the builders' keepers (core::regen_pre_v277). Not retail: kept so the save meets
    // its city.
    bool generator_pre_v277 = false;
    bool generator_pre_v288 = false;   // pre-ext front runner and newspaper generation
    bool fix_original_bugs = false;
    bool generator_pre_v301 = false;   // separate design and appearance streams
    bool generator_pre_v299 = false;   // isolated crew draws before the H replay boundary
    bool generator_pre_v294 = false;   // pre-R4 runner after the rosters on
    // Custom games of 1.6: four priests in any city, a headquarters on any building where the search finds
    // no block, and a mod's street names drawn as if it had as many as the original.
    bool generator_pre_v308 = false;
    bool mod_street_ver = false, mod_street_hor = false;   // these names are a mod's
    SpyPatrol::PickObserver debug_before_spy_pick{};
    // A custom game's settings, or null. The generator takes the river, the railway, the business
    // districts, how many of each business and every gang's start from them (in place of starting_cash
    // and starting_crew). `constants` and the other tables come already changed (rule_tables.h).
    const CustomRules* rules = nullptr;
    // A bit for each gang a person plays: he gets a player's start (with `rules`), and the city's people and
    // the computer gangs begin toward him as toward a player (B70: 0x46B7C0 clears +0x5FC of every such slot).
    std::uint8_t player_gangs = 1;
};

// Lane GAPMISC r2: one generated class-35 newspaper org's init draws. Step 18 of 0x654C50
//builds an org per newspaper POI and calls its vt+0xC 0x6EFA50, which runs the
// class-25 init 0x702710 on the org (@0x6EFA70) and then on each of the 8 walkers it builds
// (@0x6EFAE0, vt+0xC): per gang g = 0..3 the +0x18 hostility (vt+0x68 = 0x5A2C50) and the +0x1C
// fear (0x5A42E0) - an AI gang (0x46C4B0, world+0x5FC + g) 118 + rand(0x2E2) % 32 / 86 +
// rand(0x1FD) % 64; the human gang by the AI difficulty city+0x25BD: 0 -> 70 + rand(0x2DD) % 32 /
// 100 + rand(0x1FD) % 64, 1 -> 120 + rand(0x2DE) % 32 / 86 + .., 2 -> (rand(0x2DF) % 32 - 76) as a
// byte (180..211) / 40 + .., 3 -> 120 + rand(0x2E0) % 32 / 86 + .., other -> 118 + rand(0x2E1) % 32
// / 86 + .. (0x702710 @0x702755-@0x702897). bx / by: the POI block.
struct PressOrgRoll {
    int bx = 0, by = 0;
    PerGang<std::uint8_t> hostility{}, fear{};
    std::array<PerGang<std::uint8_t>, 8> walker_hostility{}, walker_fear{};
};

// One placed point of interest (block coords; the city+9200.. table of §5.9).
struct CityGenPoi {
    int content = 0;   // content id (42 City Hall, 44 Police HQ, ...)
    int bx = 0, by = 0;
};

// Everything the generator hands to World::load_generated + the structural
// summary the tests/oracle assert on.
// Generated before the command rosters. World installs these in its
// existing store order so vehicle indices remain stable across reloads.
struct GeneratedBoot {
    std::array<std::uint8_t, 5> train_gaps{};
    std::vector<std::uint8_t> tram_gaps = std::vector<std::uint8_t>(64);   // one per tram
    std::vector<Entity> ambient;
    std::array<std::uint32_t, 10> hood_picks{};
    std::array<Entity, 10> hoods{};
    std::vector<Entity> reserve;
    std::vector<std::string> vertical_pool, horizontal_pool;
    std::uint32_t vertical_lines = 509, horizontal_lines = 448;   // the draw's range: the original's files
    std::vector<Entity> spies;
    SpyPatrol patrol;
    std::uint32_t warmup_rng_state = 0;
    PerGang<std::vector<std::uint8_t>> garage_gaps;
    std::uint32_t hq_rng_state = 0;
    std::uint32_t supply_rng_state = 0;
    std::uint32_t roster_rng_state = 0;
    std::vector<Entity> press;  // one org followed by its eight walkers per POI
    std::vector<BirdFlock> birds;
    std::vector<Entity> court;
    Entity mayor, chief, fbi_head;
    std::uint8_t police_zeal = 0;
    std::uint32_t population_rng_state = 0;
    std::uint32_t traffic_rng_state = 0;
};

// The game finishes these rolls after both forces and the starting garages.
void finish_generated_city(CityGrid& grid, data::EconState& econ, const GeneratedBoot& boot,
                           IRng& rng);

struct CityGenResult {
    std::optional<GeneratedBoot> boot;
    CityGrid grid;
    data::EconState econ;                  // text-table-seeded live economy
    std::vector<GangDef> gangs;
    std::vector<Entity> entities;          // bosses/crews/police/civilians
    VictoryInfo victory;
    // On the shared stream World installs names on the grid in finish_generated_city.
    std::vector<std::string> street_ver;   // W+1 vertical street names
    std::vector<std::string> street_hor;   // H+1 horizontal street names

    // -- structural summary (tests + report) --
    int layout = 0;                        // terrain roll: bit0 river, bit1 rail
    bool has_river = false, has_rail = false;
    int rail_col = -1;                     // city[183] (W = none)
    int station_row = -1;
    std::array<int, 4> avenue_cols{{-1, -1, -1, -1}};
    std::array<int, 4> avenue_rows{{-1, -1, -1, -1}};
    int centre_bx = -1, centre_by = -1;    // city centre (words 4618/4619)
    std::vector<CityGenPoi> pois;          // civics/landmarks/corners/industry
    // (lane simrest): the warehouse blocks the builders laid (0x545A40 case 10,
    // the 0x54D3E0 fallbacks) and the grp4-first row's NP right after the builders (before
    // step 14 and the warm-up): 9 x 64 - 512 = +64 a block in retail (0x52C820's += 64).
    int warehouse_blocks_built = 0;
    std::int32_t warehouse_np_built = 0;
    // The civic doors, the words 0x545A40 writes to city+9200.. (fine {x, y}; a dropped
    // civic keeps its block coords), in the placement order: City Hall, Courthouse, F.B.I.,
    // Police HQ, Hospital, Fire Dept.
    std::array<std::array<int, 2>, 6> civic_door{};
    // The F.B.I. record's zeal byte (org+4), 0x4F3EA0 = 128 + rand() % 80,
    // drawn on the decor stream right after the police roster.
    std::uint8_t fbi_zeal = 156;
    // The F.B.I. agent pool the generator rolled (0x4F3EA0's loop), in pool order.
    std::vector<FbiAgent> fbi_pool;
    // Lane GAPMISC r2: each newspaper org's 0x702710 init draws, in POI (creation) order.
    std::vector<PressOrgRoll> press_orgs;
    // city+0x1210 continues through the bootstrap and later replacements.
    std::vector<NameRoller::Grids> name_grids;
    int river_min_row = 0, river_max_row = 0;   // block rows (pre-x5)
    // Per-column river records city[1254+2x] (0x5330C0 §3.3): the march row
    // on reaching the column (pre-turn on bends; H on no-river maps), the
    // turned flag (record bit0) and the signed turn delta byte.
    std::vector<int> river_rows;
    std::vector<std::uint8_t> river_turned;
    std::vector<int> river_deltas;
    // Road-graph vertices (0x5382B0 pass 3 / 0x673970): occupied lattice
    // slots, idx = vertCol + stride*vertRow — stride 41 (the stock ceiling,
    // kept for parity) for W <= 40, W+1 for wider maps.
    std::vector<std::uint32_t> vertex_slots;
    int district_blocks = 0;               // grid slots claimed by districts
    std::uint32_t layout_rng_state = 0;  // 0x5330C0 return, before street names
    int district_budget_total = 0;         // sum of the 12 seed budgets (0x5370B0 a4)
    int business_masters = 0;              // type-3/9 masters placed
    int civilian_count = 0;
    int warmup_develops = 0;               // week-0 churn develops
};

// Load the Data\Street.ver / Street.hor name pools (plain text, one name per
// line). Returns false when a file is missing/unreadable.
bool load_street_pools(const std::filesystem::path& data_dir,
                       std::vector<std::string>& ver_pool,
                       std::vector<std::string>& hor_pool);

// Build a live EconState from the Data\*.xtx text tables — the text-side
// equivalent of EconState::parse_section1 (records start with file CC and
// NP = 0; generation's builders add 64 per placed lot, then the CC==0 ->
// CC = NP "random capacity" fixup of 0x654C50 step 14 runs at the end).
data::EconState econ_state_from_tables(const data::EconomyTables& tables);

// Facings of a street-furniture type (the stock VehicleAndStreetFurnitureSprites.dat's first
// detail item, **(map+0x940 + 16 * type + 4)) - the modulus of every 0x548E50 / 0x7113E0
// facing roll. 1 for a type outside the 41-record table.
int citygen_prop_facings(int type);

// The kinds of business (by record) whose number the city plan sets: the banks, the department stores round the
// centre, the newspapers, the radio stations and the docks. The numbers in Economics do not decide these.
bool city_plan_sets_number(int kind);

// THE generator. `tables` is required; `appearance`, `names` and the street
// pools are optional (missing -> flat-template cells / rolled placeholder
// names). Returns nullopt only for degenerate params (W/H < 12 or > 128).
std::optional<CityGenResult> generate_city(
    const CityGenParams& params, const data::EconomyTables& tables,
    const AppearanceTables* appearance, const data::NamesDat* names,
    const std::vector<std::string>& street_ver_pool,
    const std::vector<std::string>& street_hor_pool,
    const data::GameConstants* constants = nullptr,
    // Character Generation.xtx: the starting crews roll off it (0x6CC190 ->
    // 0x6F1CD0 / 0x6F1BE0 -> 0x4F2730). Null: the no-table stand-ins.
    const data::CharGenTable* chargen = nullptr,
    // Crime.xtx and Business Suspicion.xtx, which 0x6EC950
    // reads when 0x6566A0 makes each gang's office (premises_base_suspicion).
    // Either null: the office keeps the stand-in 255 (the generator's old stamp).
    const data::CrimeTable* crime = nullptr, const data::IntTable* business_suspicion = nullptr);

// 0x6EC950 (thunk 0x4035A3; callers 0x6566A0 @0x65753B and the premises weekly 0x6ED000
// @0x6ED304), the +0x44 byte of a type-2 Building of illegal type `ill_type` (+0x54) from the
// cell at its +0x56 / +0x58 (`front`, after 0x408AEE = 0x5C4610, which leaves a business
// master in place; null when no cell is there). The Crime row is crimeRow(ill_type): 0..9 ->
// 45, 46, 47, 48, 50, 51, 52, 53, 49, 54; 11 / 12 / 14 -> 56 / 57 / 55; any other (the
// Office 10, the Teamsters 13) -> 44. `s` = that row's suspicion byte (Crime.xtx's suspicion
// column, game +0x16F8 + 32 * row + 0x0C). Then:
//   front type 3 (vt+0x20), its vt+0xC8 (0x5268B0, +0x38 & 7) non-zero: 4 * s;
//   front type 3, no works: cover = Business Suspicion[ill_type + 15 * kind] (the table at
//     game +0x25F8, read 15 ints a row by 0x650EE0 @0x651950; kind = vt+0x12C = 0x626CF0, the
//     economics record byte): 0 -> 4 * s, 1 -> 2 * s, 2 -> s, any other value -> no write
//     (the byte keeps `prior`);
//   front type 9, works: 4 * s; no works: ill_type 0 / 3 / 4 / 5 / 7 / 9 -> 2 * s, else 4 * s;
//   any other type, or no cell: 4 * s.
// The product is stored as a byte (LOBYTE, no cap). The next byte is the
// tutorial switch (clear in a generated city). REDUCTION: beyond that
// switch there is no portable copy of the adjacent city object bytes.
std::uint8_t premises_base_suspicion(const Cell* front, int ill_type, std::uint8_t prior,
                                     const data::CrimeTable& crime,
                                     const data::IntTable& business_suspicion);

// 0x6EC950's two halves, shared with World::premises_suspicion
// (the runtime installs and the premises weekly 0x6ED000's restamp @0x6ED304).
// premises_crime_row: the thirteen-case switch on +0x54 (default 44).
int premises_crime_row(int ill_type);
// premises_suspicion_multiplier: the arm off the resolved front: 4, 2 or 1, or 0 when no arm
// writes +0x44 (a type-3 front with no works whose cover byte is not 0 / 1 / 2). Null
// `business_suspicion`: table bytes read 0 (4x), tutorial flag stays live.
int premises_suspicion_multiplier(const Cell* front, int ill_type,
                                  const data::IntTable* business_suspicion,
                                  bool tutorial = false);

// The New Game "Businesses" value (the menu's
// DEFAULT_TERRITORY = city[2418] +0x25C8, clamped 1..50 by 0x6566A0
// @0x6577AD..0x6577D0): per gang, in gang order, a 0x60AD60 square-ring
// spiral over the whole fine map from the HQ office cell with predicate
// 0x657BE0 grants the protection racket (cell vt+0xB4) of the nearest
// `businesses - 1` type-3/9 masters with no racket owner — the HQ front
// (protected at placement) is the first business. RNG-free; applied by
// World::load_generated from the staged victory.starting_blocks. Returns the
// number of rackets granted. `starts` (VictoryInfo::starts), when not empty, has each gang's own
// number in place of `businesses`.
int grant_starting_businesses(CityGrid& grid, const std::vector<GangDef>& gangs,
                              int businesses, const std::vector<GangStart>& starts = {});

}  // namespace goc::core
