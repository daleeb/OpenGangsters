// The fire/explosion system — ports of the recovered pyro chain
// (§pyro,
// works machine):
//   0x6651D0/0x721AC0/0x721DD0  projectile spawn/ctor/tick (fuse table:
//       planted bomb & incendiary & molotov 166 ticks, scatter rand%25+20)
//   0x524820                    shared cell violence event (power 40/10/-63,
//       occupant kill rolls, extortion-marker destruction, corpse spawns)
//   0x6EE290/0x627F90/0x6FD9D0  per-class damage applier (burn weeks + damage
//       value formulas, RNG tags 0x267/0x268 = the %21+80 rolls)
//   0x558D00/0x558EC0           weekly footprint mark/reveal (fire spread)
//   0x557AF0                    destroyed-cell -> ruins Lots conversion
//   0x666EA0                    burning-block query (police response input)
// Fire state lives on the works machine: damage state = works_state
// (1 smoulder / 2 on fire / 3 blazing), burn countdown = works_weeks, the
// active-fire byte = Cell::fire_flags (cell+0x08 bit0 bomb / bit2 molotov).
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "core/entity/entity.h"
#include "core/fire/appearance_gen.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "data/scenario/econ_state.h"

namespace goc::core {

class Economy;
class JusticeSystem;
struct GangDef;
struct CivicSentiment;
struct PoliceChief;
struct NewspaperOrg;    // The city+0x44 org's attitude pair
struct PoliticsState;
class ReporterPatrol;

// The 0x30 projectile object (class vtable 0x7821B0; base ctor 0x7219F0 over
// the root 0x712580, param ctor 0x721AC0, per-tick 0x721DD0): kinds 0
// molotov / 1 incendiary / 2 scatter bomblet (visual only) / 3 bomb.
// the object carries retail's whole flight state, stepped by tick() exactly
// as 0x721DD0 does and drawn by the street view (present/views/iso_view) as
// the SUBTYPE-5 static-chain content of its cell (0x7219F0 @0x721A38 writes
// +0x0A = 5; the cell attach vt+0x30 = 0x61EEA0 pushes it on the cell+0x20
// chain, so populate 0x5C2C30 emits it only on a FLAT cell, as tag 0).
struct Projectile {
    std::uint8_t kind = 3;              // +0x18
    std::uint16_t col = 0, row = 0;     // +0x04/+0x06 i16 current fine cell
    std::int8_t sub_x = 48, sub_y = 48; // +0x08/+0x09 sub-cell px (0..95)
    // +0x20 flight / fuse length T in ticks (166 planted, rand%25+20 for the
    // scatter bomblet, |delta| / |velocity| on the major axis when thrown)
    // and +0x24 the elapsed counter t (advances by the tickScale byte
    // city+0x16D8). The detonation tests are per kind (t >= T bomb, t > T
    // incendiary; see tick()).
    std::int32_t fuse = 166;            // +0x20 T
    std::int32_t elapsed = 0;           // +0x24 t
    std::uint32_t owner_index1 = 0;     // +0x28 perp (entity index + 1)
    // +0x0C (u16 in retail): the furniture model record — 10 molotov / 11
    // bomb + incendiary / 12 scatter; 0 where 0x721AC0 leaves the root
    // ctor's zero (an untargeted incendiary, a targeted bomblet).
    std::uint8_t sprite = 11;
    bool armed = true;                  // +0x2C detonates into 0x524820
    std::uint8_t facing = 0;            // +0x0E model facing (normal view)
    std::uint8_t frame = 0;             // +0x0F anim frame (part index)
    std::uint8_t facing_flip = 0;       // +0x10 facing for the flipped view
    std::uint8_t landed = 0;            // +0x11 model row: 0 flight, 1 burst
    std::int16_t vel_x = 0, vel_y = 0;  // +0x1A/+0x1C fine px per tick
    std::uint8_t altitude = 0;          // +0x1E arc height px (byte_7BFC20)
    // (the `small_area` rider is gone — the 0x4DE430 walk runs
    // in the EXECUTOR at the throw/plant, reading the order's own bit2, so
    // nothing needs to ride the fuse to detonation.)
};

// One applied cell violence event (0x524820 = the cell vt+0xD0 slot): the
// fire kind (1 bomb / 2 molotov / 3 torch) and the struck cell. Retail plays
// the blast one-shot INSIDE that event (step 2 — def 46 at
// radius 10000 for kinds 1/2, def 74 for kind 3); the recode's audio layer
// reads this feed instead (the old projectile-list diff matched a projectile
// by its cell, which a flying projectile leaves every few ticks).
struct Detonation {
    std::uint8_t fire_kind = 1;
    std::uint16_t col = 0, row = 0;
};

// Weekly + event counters (tests/report surface).
struct FireStats {
    int events = 0;            // violence events applied
    int deaths = 0;            // occupants + occupier markers killed
    int corpses = 0;           // rnd%3 unseen-victim spawns (0x1D9 roll)
    int markers_destroyed = 0; // extortion/racket markers burned
    int spreads = 0;           // footprint cells masked by the weekly spread
    int ruins = 0;             // masters converted to ruins Lots
    int rerolls = 0;           // state-3 completion appearance re-rolls
};

// Everything the fire chain touches; optional members degrade gracefully.
struct FireContext {
    CityGrid* grid = nullptr;
    EntityStore* entities = nullptr;
    data::EconState* econ = nullptr;
    const Economy* economy = nullptr;
    // Detonation alerts (police converge); the cascade's claims arm reads the crimes.
    JusticeSystem* justice = nullptr;
    // The gang books: the 0x4DE430 cascade's gang-host arm scales one
    // (a blast kill books no +33); optional.
    std::vector<GangDef>* gangs = nullptr;
    // Mayor-org sentiment channels (14 chain 1): the
    // 0x4DE430 cascade's mayor arms (per victim class, scaled by the
    // executor's per-order magnitude); optional.
    CivicSentiment* mayor = nullptr;
    // FU1 (police_add): the police chief (city+0x29C + 0x48), whose vt+0x6C 0x5A2B10 the
    // 0x4DE430 cascade's police arms call: his own hostility +0x18+g (PoliceChief::a);
    // optional.
    PoliceChief* police_chief = nullptr;
    // The F.B.I. head (city+0x2A0 + 0x48), the city+0x44 newspaper orgs and their
    // reporters (each org's +0x7C list; ReporterPatrol::walkers() with Org::gone = off the
    // list), and the politics state (city[169], the mayor org's presence, and the elected
    // official, who is off city+0xE4). All optional.
    PoliceChief* fbi_head = nullptr;
    std::vector<NewspaperOrg>* newspaper_orgs = nullptr;
    const ReporterPatrol* reporters = nullptr;
    const PoliticsState* politics = nullptr;
    // Sim event counters + "[sim]" lines (observability); optional.
    struct SimTelemetry* telemetry = nullptr;
    // Telegram producer sink; optional.
    // the blast no longer sends Msg_Dead (0x524820 sends none; the Die does).
    class TelegramFeed* telegrams = nullptr;
    // (17 §4.7 steps 2-4): the works-event dressing queue. The blast
    // pass RECORDS tough-occupier reactions /
    // gawker spawns here; World drains it AFTER the fire tick — order
    // issue and entity-store growth are tick-boundary operations (the
    // civilian-replenish precedent). Optional.
    std::vector<struct WorksDressingEvent>* dressing = nullptr;
    // The occupant sweep's vt+0x90 set-on-fire (0x5DC080) finds
    // the building door through these (core/combat/choreo.h); without them
    // an occupant has no escape and dies in place (the door-less branch).
    const class MovementSystem* movement = nullptr;
    const class CivilianDirector* civilians = nullptr;
    // The persons whose Die (vt+0x30) ran in this tick, in order
    // (entity index + 1): the street bomb's walk (0x722610 @0x722710) and a set-on-fire with
    // no door (0x5DC080 @0x5DC203). World runs each one's head team arm after the fire tick
    // (OrderSystem::head_fell; the order system is not the fire system's to call). A man set
    // burning here dies later, in the order system's burning run. Optional.
    std::vector<std::uint32_t>* fallen = nullptr;
    // The Die (vt+0x30) of those same two sites, run in place through OrderSystem::die
    // (World installs it): (entity index, the Walk goal's step dx, dy). When set, allen is not
    // filled and the legacy inline fall below is skipped. Optional (the unit tests leave it null).
    std::function<bool(std::size_t, int, int)> die;
    // The same Die with the Walk goal's presence (0x5DB940: a Walk goal's step
    // is taken as is, even (0, 0), with no draw). Used in place of `die` when set.
    std::function<bool(std::size_t, bool, int, int)> die_walk;
    // (0x663EF0 f.476-f.516): the FireVisual list (+0xA4, 0x51D1A0) is walked inside the
    // heavy branch (city+0x86F8): its frame counter steps once per HEAVY update, every other base
    // tick. World passes the phase; the unit tests leave the default (a step per call).
    bool heavy = true;
};

// The cells a blast's occupant sweep reaches (the class's vt+0xD0 forwarding, not the
// works mask); `master` is the struck cell's master.
bool fire_blast_reach(const Cell& master, const Cell& c);

// One dressing record (17 4.7): ToughReaction = the survivor's per-tag skill byte beat
// skill+radius, he answers with the retail tag-26 (0x1A KillPerson) reaction order on the
// instigator; Gawkers = the state-0 rand%3 CORPSE spawn (0x1D9 roll; dead walkers).
// (lane gapsp3): there is no "evacuate" record. 0x524820's footprint sweep
// calls 0x40211C -> 0x43AB60(person, mode != 1) and vt+0x90 on each non-tough person: 0x43AB60 is
// the death-book record writer (a type-6 node with the name strings, appended to city+0x43C),
// not a flee; the survivors face the blast itself (4.7 read "sent away": a misreading).
struct WorksDressingEvent {
    enum class Kind : std::uint8_t { ToughReaction, Gawkers };
    Kind kind = Kind::ToughReaction;
    std::uint32_t person_index1 = 0;   // reaction subject
    std::uint32_t perp_index1 = 0;     // the instigator (reaction target)
    std::uint16_t cell_c = 0, cell_r = 0;   // gawker anchor
    std::uint8_t count = 0;            // gawker head-count (0..2)
    std::uint8_t cause = 0;            // Corpse death-book cause
};

// (1.3): the part of FireVisual 0x51CC80 / 0x51D1A0 that touches
// the sim. The object's frame counter and the Damage.dat flag frame drive the
// block re-dress 0x5560B0: state 2 = track 0, flag at frame 1, one call; state
// 3 = track 1 twice, flag at frame 15, two calls in the same tick. Flames,
// smoke and sound stay in the presentation layer.
//
// r8: the object also owns the flame decals. Each update 0x51D1A0
// spawns, from the Damage.dat section-A record of its track, row `frame`'s 0x30 pooled decal particles
// (subtype 4, vtable 0x77F670; sprites / x / y arrays of the sub) on its block-1 cell and, for a blaze, its
// block-2 cell; the map's per-tick pass 0x663EF0 (the list +0x84) steps every particle with
// 0x51DAB0 (frame +0xF += 1; alive while < the bank's frame count) BEFORE the visuals' update (L453+, the
// list +0xA4). The visual itself ends when it has no row left (frame == rows), the particles when their
// bank runs out, so this timer lives to rows + bank frames and the presentation derives the live
// particles from `frame` (row r's particles are alive at frame F while F - 1 - r < the bank's frames).
// `track` / `blocks` are saved (GOCS v283); the rest of the retail object is derived.
struct FireVisualTimer {
    std::uint16_t col = 0, row = 0;   // the struck cell (its block is re-dressed)
    std::uint8_t frame = 0;           // this[2], +1 per update, no speed factor
    std::uint8_t flag_frame = 0;
    std::uint8_t calls = 0;
    std::uint8_t track = 0;           // this[0] / this[1]: 0 = state 2 (interior), 1 = state 3 (exterior)
    std::uint8_t blocks = 0;          // bit 0: block 1 (this[4]), bit 1: block 2 (this[6])
    // Damage.dat section A, stock file: the sub counts of the two records (166 / 94 rows) and the one
    // decal bank's 16 frames (every sprite word is 0); 0x51D1A0 reads the count per call.
    static constexpr std::uint8_t kTrackRows[2] = {166, 94};
    static constexpr std::uint8_t kBankFrames = 16;
};

// One 0x529140 rubble object, kept so a save can re-place it (the grid's
// street furniture is rebuilt from the scene on load).
struct RubbleRecord {
    std::uint16_t col = 0, row = 0;
    std::uint8_t side = 0;   // 0 W, 1 N, 2 E, 3 S of the ruined cell
};

class FireSystem {
public:
    // Registry wiring: an external exact registry (locations.dat parse) wins;
    // otherwise the first use derives a fallback from the grid's baked stacks.
    void set_registry(const AppearanceRegistry* exact) { ext_registry_ = exact; }
    const AppearanceRegistry& registry(const CityGrid& grid);
    void reset() {
        projectiles_.clear();
        fire_visuals_.clear();
        rubble_.clear();
        detonations_.clear();
        derived_ = AppearanceRegistry{};
        stats_ = FireStats{};
        completing_.clear();
        revealed_.clear();
        ruining_.clear();
    }

    // ---- projectile layer --------------------------------------------------
    // Untargeted spawn (0x6651D0 -> 0x721AC0 with no target, the executors'
    // direct plant `sub_407194(kind, &site+0x14, 0, person, 1)`): the object
    // rests at (col,row) sub 48/48 with T = 166 for kinds 0/1/3; kind 2 (the
    // scatter bomblet) jitters +-(rand%15) per axis, T = rand%25+20 and a
    // random start frame (RNG draws 0x205..0x20A in that order). Armed
    // (+0x2C = the ctor's a6): every retail direct plant passes 1; the
    // bomblet has no retail spawner and keeps the legacy unarmed default
    // (0x721DD0 never detonates kind 2 either way).
    void spawn_projectile(int kind, std::uint16_t col, std::uint16_t row,
                          std::uint32_t owner_index1, IRng& rng);
    // Thrown spawn (0x721AC0's targeted branch — the person Throw goal type
    // 8 releases one at anim frame 8 when the target lies > 30 fine units
    // away on an axis, 0x6F22D0 case 8): starts at the thrower's position
    // nudged 10 fine units toward the target, flies at speed 12 along the
    // 0x60A970 heading (velocity 0x60AC10/0x60AC50), T = |delta| / |v| on
    // the major velocity axis, facing from the city+0x94C/+0x955 3x3 tables.
    // Recode guard: T < 1 is raised to 1 (retail's arc index 34*t/T would
    // divide by zero; the 0x6F22D0 30-unit gate keeps T >= 1 there).
    void spawn_thrown_projectile(int kind, std::uint16_t from_col,
                                 std::uint16_t from_row, std::int8_t from_sx,
                                 std::int8_t from_sy, std::uint16_t to_col,
                                 std::uint16_t to_row, std::int8_t to_sx,
                                 std::int8_t to_sy, std::uint32_t owner_index1,
                                 bool armed);
    // Per-tick update (0x721DD0, the 0x663EF0 walk of the city+0x23CC list in
    // spawn order): per kind — 0 molotov: flies, lands on the burst model
    // row, plays it out, then detonates (fire kind 2); 1 incendiary: flies/
    // animates, detonates the tick AFTER t reaches T (fire kind 3); 2 scatter
    // bomblet: animates, bursts, expires (no event); 3 bomb: flies, detonates
    // when t reaches T (fire kind 1). A detonation strikes the cell under the
    // projectile when its type is 1..11 and the object is armed (0x524820 =
    // cell_violence_event). tick_scale = the tickScale byte city+0x16D8.
    void tick(const FireContext& ctx, IRng& rng, int tick_scale = 1);
    // 0x7224D0, a molotov resolving off a building
    // (see fire_system.cpp). Public for the tests.
    void street_molotov(const FireContext& ctx, const Projectile& p, IRng& rng);
    // (1.4): 0x722610, a bomb resolving off a building.
    // The same own-cell walk (nine times) with vt+0x30 = Die.
    void street_bomb(const FireContext& ctx, const Projectile& p, IRng& rng);
    // 0x5560B0 over the block holding (col,row): the inner 3x3, x as the
    // outer loop, cells of GetType 1..10 -> redress_cell.
    void redress_block(const FireContext& ctx, std::uint16_t col,
                       std::uint16_t row, IRng& rng);
    // 0x528170. State 3 only: rubble, neighbour mask, ruin re-skin (RNG
    // 0x1DB/0x1DC/0x1DD roofed, 0x1DE/0x1DF unroofed). State 1-2 sets retail's
    // +0x38 bit 14, which has no recode field (iso_view gates on interior art).
    void redress_cell(const FireContext& ctx, Cell& cell, IRng& rng);
    const std::vector<FireVisualTimer>& fire_visuals() const { return fire_visuals_; }
    std::vector<FireVisualTimer>& fire_visuals_mutable() { return fire_visuals_; }
    const std::vector<RubbleRecord>& rubble() const { return rubble_; }
    std::vector<RubbleRecord>& rubble_mutable() { return rubble_; }
    // The prop 0x529140 places on the street cell at `side` of the ruined cell
    // (type 31, kind 3). Public so the save loader re-places the same object.
    static CellProp rubble_prop(std::uint8_t side);
    const std::vector<Projectile>& projectiles() const { return projectiles_; }
    std::vector<Projectile>& projectiles_mutable() { return projectiles_; }
    // Frame count of a projectile model row (the 0x721DD0 wrap bound
    // `*(u8*)(city[592][16*sprite].details[detail].facings + 12*facing)`):
    // the stock VehicleAndStreetFurnitureSprites.dat records 0/10/11/12 —
    // pinned against the shipped bank (fire_projectile_frame_counts_match_
    // the_bank). 1 outside the stock rows (retail reads out of bounds there;
    // no spawn path reaches one).
    static int projectile_frame_count(int sprite, int detail, int facing);
    // The thrown spawn's retail math (public for the pins): the 16.16 sine
    // ring dword_8FCE7C (indices 0..128), Pos6_headingTo 0x60A970 over fine
    // deltas (0 = -y, 64 = +x, 128 = +y, 192 = -x) and Math_mulSin/mulCos
    // 0x60AC10 / 0x60AC50.
    static std::int32_t sine_ring(int i);
    static std::uint8_t heading_to(int dx, int dy);
    static int mul_sin(std::uint8_t a, int r);
    static int mul_cos(std::uint8_t a, int r);

    // Detonation feed (see Detonation): one row per applied violence event,
    // accumulated across ticks and drained by the audio layer each frame.
    // Transient, never serialized, bounded (headless hosts with no consumer
    // just stop appending at the cap).
    std::vector<Detonation> take_detonations() {
        std::vector<Detonation> out;
        out.swap(detonations_);
        return out;
    }

    // ---- the shared cell violence event (0x524820) --------------------------
    // fire_kind: 1 planted bomb (power 40), 2 molotov (10), 3 torch (-63 slow
    // burn). Applies occupant kills, marker destruction, the per-class damage
    // formulas (works state/weeks/pool), fire flags and the LV reduction.
    void cell_violence_event(const FireContext& ctx, std::uint16_t col,
                             std::uint16_t row, int fire_kind,
                             std::uint32_t perp_index1, IRng& rng);

    // The violence attitude cascade 0x4DE430 (thunk 0x407D6A),
    // called by the violent EXECUTORS (never by the detonation) with a
    // FIXED magnitude a2 per order (bomb 400 / miss 50, torch 200 / fail
    // 50, smash 100, assault 100, kill 200 — and the mission
    // debrief's 50 on a live kill/assault target, 0x4D79E0 / 0x4D7AD0) and
    // the victim object a3:
    //   first switch on a3's class (@0x4DE48D) — the victim's own attitude:
    //     15 (civilian keeper): fear toward the perp += 48*a2/100
    //       (0x5A2BB0); 30 (the gang host): its book toward the perp :=
    //       max(106, LOW BYTE of book*(10*a2/100+100)/100) through the
    //       gang vt+0x68 (0x6DF6C0 reads its argument as a u8 — the scaled
    //       value WRAPS above 255, retail arithmetic kept); persons
    //       (v6 = 10*a2/100 + 100): 16 a witness -> fear += 32*a2/100
    //       (0x5A2BB0), else as 17; 17/18/21/22/24/25/32/33/35 fear :=
    //       v6*fear/100 (0x5A42E0 clamps); 19/20/34 hostility := LOW BYTE of
    //       (20*a2/100+100)*h/100 (vt+0x68 = 0x5A2C50); 26/27 gangless ->
    //       the fear arm, else hostility := low byte of v6*h/100; 28/29/31
    //       hostility := low byte of v6*h/100;
    //       23 / anything else: nothing at all (no walk);
    //   second switch on a3's class (@0x4DE6CC jump table), the
    //     officials' anger through each record's +0x48 attitude object
    //     (vt+0x6C = 0x5A2B10 saturating add; the recode books the mayor
    //     org game+0x2A4 on CivicSentiment::hostility and the police dept's
    //     chief game+0x29C + 0x48 on his own hostility PoliceChief::a):
    //     15/16/26-31 (@0x4DE6E7): mayor AND police += 4*a2/100 toward EVERY
    //       gang claiming a3's OWN block (block+0x6A..D @0x4DE734..0x4DE790 -
    //       not the perp), then the walk over every block within
    //       `small_area ? 2 : 5` blocks of a3's block — the INNER 3x3 cells
    //       only, types 1..10 with a civilian (class-15) occupier: fear
    //       toward the perp += 48*a2/100 when the cell's racket is the
    //       PERP's own gang (cell vt+0xB0 == perp gang), else 8*a2/100
    //       (0x5A2BB0), and hostility += 8*a2/100 toward every gang holding
    //       a claim on the WALKED block (0x5A2AE0 over block+0x6A..D ->
    //       occupier vt+0x6C = 0x5A2B10). The recode keeps occupiers on
    //       footprint masters (the loader's normalization), so the walk
    //       books masters - once per walked cell of the shop: a type-3/9
    //       part forwards vt+0x20 / vt+0xA8 / vt+0xB0 to its master.
    //     toward the PERP otherwise (@0x4DE952..@0x4DF95C; d = k*a2/100, every add
    //     0x5A2B10): 17/18 mayor 8, chief 16, every police person 8; 19/20 mayor 8, F.B.I.
    //     head 16, every F.B.I. person 8; 21 mayor 16, chief 16, F.B.I. head 16, every OTHER
    //     judge 32, every D.A. 16; 22 mayor 16, chief 16, F.B.I. head 16, every judge 16,
    //     every OTHER D.A. 32; 24 mayor 64, chief 64, F.B.I. head 32, judges 32, D.A.s 32,
    //     every OTHER priest 64, every org 16 and its reporters 16; 25/35 every org (but a3)
    //     64 and every reporter (but a3) 64; 32 chief 64, police 8, F.B.I. head 64, F.B.I.
    //     8, judges 32, D.A.s 32; 33 mayor 64, F.B.I. head 64, police 8, judges 16, D.A.s 16;
    //     34 mayor 64, the head himself 64, F.B.I. 8, judges 16, D.A.s 16. The mayor arms run
    //     only while city[169] exists (the politics state's mayor_org), as every arm tests
    //     `if (city[169])`.
    struct CascadeVictim {
        int cls = 0;              // a3+0x0A; 0 = no victim (a3 == null)
        int gang = -1;            // class 28/30: the victim's gang
        int fine_col = -1;        // a3+4/+6: the walk's centre block (a class-30 command's own
                                  // Pos, -1 = unplaced -> block (0,0))
        int fine_row = -1;
        Cell* keeper = nullptr;   // class 15: the keeper's attitude cell
        // A person victim's entity index + 1 (ctx.entities) - the
        // first switch's per-person attitude arms; 0 = none.
        std::uint32_t person_index1 = 0;
        // A class-35 victim's org (index into FireContext::newspaper_orgs); -1 none.
        // No producer today (a person order never names an org).
        int org_index = -1;
    };
    static void violence_cascade(const FireContext& ctx, int perp_gang,
                                 int a2, const CascadeVictim& victim,
                                 bool small_area);

    // ---- weekly passes (world.cpp fire hooks) -------------------------------
    // BEFORE weekly_works_pass: first-week footprint spread (mask per the
    // 0x558D00 type rule), records the independent blazing masters due to be
    // razed this week (ruin_due) and the state-3 masters completing.
    void weekly_pre_works(const FireContext& ctx, IRng& rng);
    // 0x527640's state-3 arm (vt+0x18 of the civilian branch), after the cell
    // weeklies' racket stanza: each recorded master's vt+0xF0 (its teardown, ending in
    // vt+0xAC(0) = 0x525710's null arm: vacate_cell) and `flags |= 0x80`.
    void weekly_ruins_mark(const FireContext& ctx);
    // The block pass 0x557A40's raze (0x557AF0) of the marked masters, after the
    // weeklies (their count decrement and flag step): convert_to_ruins.
    void weekly_ruins_raze(const FireContext& ctx);
    // The masters 0x527640's state-3 arm razes: works state 3, type not 8 (the arm's
    // own test) and not 1 (0x557AF0 has no Lot arm), run by no gang (the civilian branch of
    // the class weeklies).
    // Nor 10 (0x557AF0 has no type-10 arm either; base_teardown_due takes both).
    static bool ruin_due(const Cell& master) {
        return master.works_state == 3 && master.type != 8 && master.type != 1 &&
               master.type != 10 && master.runner_gang < 0;
    }
    // (4): 0x527640's state-3 arm on a Lot / type-10 master (their weekly
    // for every occupier): the teardown and 0x80, no raze.
    static bool base_teardown_due(const Cell& master) {
        return master.works_state == 3 && (master.type == 1 || master.type == 10);
    }
    // AFTER weekly_works_pass: the 0x726670 completion re-roll over the
    // recorded footprints + burn-end fire-flag/mask cleanup.
    void weekly_post_works(const FireContext& ctx, IRng& rng);

    // ---- queries -------------------------------------------------------------
    // block+0x76 analog: actively-burning cells in the block.
    static int block_burning_cells(const CityGrid& grid, std::uint32_t bcol,
                                   std::uint32_t brow);
    // 0x666EA0 Map_AnyBurningBlockNear: any burning block in the +-4 block
    // box around a fine tile (police-response input — sim-AI consumer).
    static bool any_burning_block_near(const CityGrid& grid, int fine_col,
                                       int fine_row);

    // dword_902860 == 7, the host's language is German (0x729EF0: the
    // primary language id of GetSystemDefaultLangID(), read once at start). 0x5DC080's
    // set-on-fire then dies at once through the Die. Default false (every test, every golden).
    void set_host_german(bool g) { host_german_ = g; }
    bool host_german() const { return host_german_; }
    // The 0x558D00 / 0x558EC0 mask rule, public for the pins.
    static bool footprint_member_rule(const Cell& trigger, const Cell& c) {
        return footprint_member(trigger, c);
    }

    const FireStats& stats() const { return stats_; }
    FireStats& stats_mutable() { return stats_; }

private:
    // Footprint membership rule (0x558D00/0x558EC0 jump table, §4.11).
    static bool footprint_member(const Cell& trigger, const Cell& c);
    // Per-class damage applier dispatch (vt+0x84 twins). Returns the booked
    // damage VALUE (the works/premises pool bill). No longer an
    // attitude input — 0x4DE430 scales mayor/police anger by the executor's
    // fixed per-order magnitude, not by the damage value.
    long long apply_damage(const FireContext& ctx, Cell& master, int fire_kind,
                           int skill, IRng& rng);
    // 0x557AF0 destroyed-cell replacement for one master's footprint.
    void convert_to_ruins(const FireContext& ctx, Cell& master);

    // 0x51D1A0's flag test + frame step; the timer leaves once fired.
    void tick_fire_visuals(const FireContext& ctx, IRng& rng);

    std::vector<Projectile> projectiles_;
    std::vector<FireVisualTimer> fire_visuals_;
    std::vector<RubbleRecord> rubble_;
    std::vector<Detonation> detonations_;   // audio feed (transient)
    const AppearanceRegistry* ext_registry_ = nullptr;
    AppearanceRegistry derived_;
    std::vector<std::uint32_t> completing_;   // cell indices re-rolled post-works
    // Masters whose works count steps 1 -> 0 this rollover = the reveal points
    // (0x558EC0 via 0x527640 0x6272B0 / 0x52D330 / 0x55F270 / 0x6ED000): the only
    // place the 537 slab mask clears (0x726670 L39). Rollover-local, not saved.
    std::vector<std::uint32_t> revealed_;
    std::vector<std::uint32_t> ruining_;      // Masters razed this rollover
    std::vector<std::uint32_t> tearing_;      // Lot / type-10 state-3 teardowns
    FireStats stats_;
    bool host_german_ = false;
};

}  // namespace goc::core
