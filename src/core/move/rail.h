// Rail movers for the s14 baked train stock (the /F10 +
// L.1/L.4/L.5/L.6 close): the 64 tag-8 median trams and the tag-9
// viaduct train with its 4 tag-10 carriages MOVE as sim entities instead of
// holding their authored pose behind the old view-side line followers.
//
// Retail model (static corpus):
//   - Small-family route movers tick EVERY tick via vt+0x38;
//     rail vehicles follow WAYPOINTS, no route search and no cell test
//     (§rail).
//   - Trams (0x621020 + the generator seeder 0x53A520)
//     : every line runs EDGE TO EDGE. A tram's waypoint sits one
//     cell off the map (fine col -1 / 5W, row -1 / 5H, travel-axis sub 48);
//     on arrival it switches to the OTHER rail (cross sub 24 <-> 72) and
//     takes the opposite waypoint — N-S trams run south on x=24 and north
//     on x=72, E-W trams west on y=24 and east on y=72 (0x621020 :895-950,
//     :1065-1078). Each line keeps one queue per direction (city+736 /
//     +768 N-S, +1008 / +1040 E-W, 68-B line records): a tram is appended
//     to its new queue at the switch, and while it sits in the off-map
//     cell pointing back in it HOLDS until its queue predecessor is >= 32
//     rows (N-S) / >= 40 cols (E-W) into the map (0x621020 head). The
//     authored +388 byte is the line index = the boulevard's rank within
//     its axis family (stock census: E-W rows 22/42/97/137 -> 0..3, N-S
//     columns -> 0..3). Speed 3 px/tick (typeRec 4).
//   - The viaduct train (0x52B940 per tick + 0x52B680 run start):
//     state {0 dwell, 1 accel, 2 run, 3 brake, 4 crawl}; a run starts at
//     a map edge (top: row 0 sub 0 southbound, bottom: row 5H-1 sub 94
//     northbound) in state 2 at speed 8 with rand%3+2 carriages; it brakes
//     (-2 per 60 ticks) once past the brake point (stop -/+ (rand&31) -
//     616), dwells 100 ticks, crawls at 2 to the stop word when it stopped
//     short, accelerates (+2 per 60 ticks, capped 8) and runs off the far
//     edge; once the head is off the map, the run has stopped and no
//     carriage is on the map, a new run starts from a RANDOM edge
//     (rand&1) — no shuttling. Carriages sit 132 px apart in the head's
//     own 96*row+sub units (southbound head-132k; northbound head+116+132k)
//     and park off the map (row -1) when outside it.
//   - The stop = the Railroad Terminal (civic sub-kind 10 — present in every
//     stock scene per probe_civic_kinds.py, and placed by citygen phase_rail
//     content 38): retail's schedule word this+364 = the station BLOCK row;
//     the recode derives it from the terminal cells (grid query — identical
//     on both map families).
//
// World advances the singleton train before the car and tram lists.
// Its restart and flicker draws use the live stream. Standalone fleet
// fixtures and old generator replays retain the legacy LCG slots.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"

namespace goc::core {

class RailSystem {
public:
    // Retail tuning: tram speed = typeRec 4 byte[4]; the train
    // constants are the 0x52B680 / 0x52B940 immediates.
    // Lane GAPMISC: the tram weekly 0x622790 (vt+0x34, rollover list city+0x21C) rebuilds the
    // stride +0x48 / +0x49 / +0x50 := this byte + (+0x158 bit 2), and clears the rider list
    // +0x164 (never filled, driving.h), the vehicle ahead +0x148, the junction words +0x128 /
    // +0x134 / +0x138, the lane bits +0x140 and +0x144 := 12, and pops kind-4 way-points: none of
    // them is state the rail model keeps (0x621020 writes no stride byte), and no stock tram has
    // +0x158 bit 2 (test gapmisc_tram_weekly_stride_is_the_type_record_byte_in_every_stock_scene).
    static constexpr int kTramSpeed = 3;         // px/tick (typeRec 4)
    static constexpr int kTramGapCols = 40;      // E-W re-entry spacing
    static constexpr int kTramGapRows = 32;      // N-S re-entry spacing
    static constexpr int kTramsPerRail = 4;      // 0x53A520: 4 per direction
    static constexpr int kTrainTopSpeed = 8;     // +370 run speed (>8 -> 8)
    static constexpr int kCrawlSpeed = 2;        // state 4
    static constexpr int kSpeedStep = 2;         // 0x52B940: ±2 ...
    static constexpr int kSpeedStepTicks = 60;   // ... every 60 ticks
    static constexpr int kCarPitch = 132;        // v9 -= 132 / v16 += 132
    static constexpr int kCarLeadNorth = 116;    // northbound first carriage
    static constexpr int kStationDwell = 100;    // word +368
    static constexpr int kBrakeLead = 616;       // brake point offset
    static constexpr int kUnits = 5;             // master + 4 carriage slots
    // source_section for RUNTIME-added rail entities (the stock-scene
    // carriages + the generated-city fleet): below the save loader's 0xFE
    // runtime floor like the ambient (0xFD) and police (0xFC) cohorts, so
    // they recreate deterministically at load — and distinct, so a pre-v26
    // save's count deficit can erase exactly this cohort (save_state.cpp).
    static constexpr std::uint8_t kRailSource = 0xFB;
    // Train states (0x52B940 this+372).
    enum TrainState : std::uint8_t {
        kDwell = 0, kAccel = 1, kRun = 2, kBrake = 3, kCrawl = 4,
    };

    // Append the runtime rail cohort (deterministic, RNG-free; must run
    // BEFORE the sim systems bind — finalize_load wiring):
    //   - scenario path (has a placed tag-9 master): the 4 parsed carriages
    //     as tag-10 entities, parked off the map above the line (the head's
    //     authored row-0 pose puts every slot behind it, 0x52B940 v9 < 0);
    //   - `synth_fleet` (the GENERATED-city path only — a degraded scenario
    //     without s14 must stay fleet-less): the 0x52B680(1) run-start pose
    //     (head at row 0 of the rail column, 4 carriage slots off the map)
    //     and the 0x53A520 tram layout (per boulevard: 4 trams per rail at
    //     W/2 + kW / H/2 + kH, eastbound/southbound first).
    // Returns the number of entities appended.
    // `car_seeds` (scenario path) = the s14 PCORE carriage records
    // (0x610430 restores them): each carriage takes its record's art row
    // (record 6 in every stock file), facing, frame, detail. Null / short ->
    // the ctor constant 0x725C50 L25 (row 6).
    struct CarriageSeed {
        std::uint16_t sprite_row = 6;
        std::uint8_t facing = 0;
        std::uint8_t frame = 0;
        std::uint8_t detail = 0;
    };
    static std::size_t spawn_stock(EntityStore& entities, const CityGrid& grid,
                                   bool synth_fleet,
                                   const std::vector<CarriageSeed>* car_seeds = nullptr);

    // The part-count byte 0x725DB0 / 0x52B940 read from the
    // VehicleAndStreetFurnitureSprites record (rec.details[detail].facings[
    // facing] part count). Rows 6 (carriage) = 1, 15 (locomotive) = 8, every
    // facing; anything else 1 (no stock path reaches one).
    static int frame_count(int sprite_row, int detail, int facing);
    // 0x52B8C0 / 0x725DB0 flicker latch on a +0x54 byte: a set bit 7 clears
    // with no draw; else bit 7 := draw1 & 1 and bit 0 := (draw2 & 7) == 0.
    template <class Draw>
    static void flicker_step(std::uint8_t& f, Draw&& d) {
        if (f & 0x80u) {
            f = static_cast<std::uint8_t>(f & 0x7Fu);
            return;
        }
        f = static_cast<std::uint8_t>((f & 0x7Fu) | ((d() & 1u) << 7));
        f = ((d() & 7u) == 0) ? static_cast<std::uint8_t>(f | 1u)
                              : static_cast<std::uint8_t>(f & 0xFEu);
    }
    // The s14 +0x54 bits of the head and the 4 carriages (applied at the
    // next fresh bind; a rebind carries the live bytes).
    // A: the s14 trams' authored +0x4A bytes in fleet order (empty = all 0).
    void seed_headings(const std::vector<std::uint8_t>& h) { seed_headings_ = h; }
    // 0x621020: the heading a tram takes when it switches onto `rail` (N-S: 72 -> 0, 24 -> n >> 1;
    // E-W: 24 -> 3n >> 2, 72 -> n >> 2, n = kTramHeadings).
    static constexpr std::uint8_t kTramHeadings = 4;
    static constexpr std::uint8_t tram_heading_for(bool vertical, int rail) {
        if (vertical) return rail == 72 ? 0 : kTramHeadings >> 1;
        return rail == 24 ? (3 * kTramHeadings) >> 2 : kTramHeadings >> 2;
    }
    void seed_flags54(std::uint8_t head, const std::array<std::uint8_t, 4>& cars) {
        seed_head_flags54_ = head;
        seed_car_flags54_ = cars;
    }

    // Build the agent lists over the current store (raw tags 8/9/10).
    // `el_lines` = the authored +388 line bytes in s14 fleet order (empty on
    // the generated path). Run geometry derives from the grid here.
    void bind(EntityStore& entities, const CityGrid& grid,
              const std::vector<std::uint8_t>& el_lines);

    void scenario_start(int count, IRng& rng);
    void step_train(EntityStore& entities, const CityGrid& grid, IRng* rng);
    void step_trams(EntityStore& entities, const CityGrid& grid, int tick_scale, IRng* rng = nullptr);
    // Standalone rail fixtures advance without a world.

    void tick(EntityStore& entities, const CityGrid& grid, int tick_scale = 1);

    std::size_t tram_count() const { return trams_.size(); }
    // checks14 (GOCS v223, test view): tram k's run geometry; false = no such tram or no run.
    bool debug_tram_run(std::size_t k, std::uint32_t& entity_index, bool& vertical, int& fixed,
                        int& rail) const {
        if (k >= trams_.size() || !trams_[k].valid) return false;
        entity_index = trams_[k].entity_index;
        vertical = trams_[k].vertical;
        fixed = trams_[k].fixed;
        rail = trams_[k].rail;
        return true;
    }
    bool train_active() const { return train_.entity_index1 != 0; }
    // Test/telemetry: the train head's 0x52B940 state (TrainState) and the
    // per-run consist / stop bookkeeping.
    int train_state() const { return train_.state; }
    int train_carriages() const { return train_.n_carriages; }
    bool train_arrived() const { return train_.arrived != 0; }
    int train_dir() const { return train_.dir; }
    int train_stop_v() const { return train_.stop_v; }
    int train_brake_v() const { return train_.brake_v; }
    int train_speed() const { return train_.speed; }
    int train_flags54() const { return train_.flags54; }
    int train_car_flags54(std::size_t k) const {
        return k < train_.car_flags54.size() ? train_.car_flags54[k] : 0;
    }
    std::uint32_t train_runs() const { return train_runs_; }

private:
    // GOCS v26/v30 serialization (core/sim/save_state.cpp): the mid-route
    // agent state that a snapshot cannot re-derive — tram direction and
    // queue order, the train state machine, the run's consist/brake/stop
    // words, the private run-start LCG.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);

    struct Tram {
        std::uint32_t entity_index = 0;
        std::uint8_t line = 0;     // authored +388 byte (fidelity carry)
        std::int8_t dir = 0;       // +1/-1 along the run axis (serialized)
        // A: the +0x4A heading byte (0 N, 1 E, 2 S, 3 W; kTramHeadings = 4, s14 type
        // record idx 4 byte 0 = city+9490, 0x650EE0 L1289). Authored at the seed (0 in every
        // stock scene), rewritten at each end-of-line switch (0x621020). Serialized (v156).
        std::uint8_t heading = 0;
        // Queue entry order (0x621020 per-line/direction lists): appended at
        // each rail switch; the hold compares against the predecessor —
        // the same (axis, line, dir) agent with the largest smaller seq.
        std::uint32_t seq = 0;     // serialized (v30)
        // run geometry (re-derived at bind, not serialized)
        bool valid = false;
        bool vertical = false;     // false: E-W run (fixed row), true: N-S
        int fixed = 0;             // median row (E-W) / column (N-S)
        int span = 0;              // fine cells along the axis (5W / 5H)
        int rail = 48;             // cross-axis rail sub (24 / 72)
    };
    struct Train {
        std::uint32_t entity_index1 = 0;          // master (index+1; 0 = none)
        std::vector<std::uint32_t> carriages;     // tag-10 store indices
        std::uint8_t state = kRun;  // TrainState (this+372)
        std::int16_t speed = kTrainTopSpeed;   // speed word (this+370)
        std::int8_t dir = 1;       // +1 southbound (this+376 = 1), -1 north
        std::uint16_t dwell = 0;   // dwell word (this+368)
        std::uint16_t ramp = 60;   // active ramp count-down (+373 / +374)
        std::uint8_t arrived = 0;  // this+380: the run has stopped
        std::uint8_t n_carriages = 4;   // this+400 (2..4 per run)
        std::int32_t brake_v = 0;  // this+356 (96*row + sub)
        std::int32_t stop_v = 0;   // this+360
        // The train's +0x54 flicker bits (0x52B8C0): bit 0 = the
        // draw bob (iso +1 px), bit 7 = set / cleared on
        // alternate ticks. Both latch bits are serialized.
        std::uint8_t flags54 = 0;
        // The 4 carriages' own +0x54 bits 0 / 7 (0x725DB0: the same
        // latch on their own draws; the street draw 0x5C8F80 adds bit 0 to the
        // carriage's y). Serialized (GOCS v134).
        std::array<std::uint8_t, 4> car_flags54{};
        // line geometry (re-derived at bind)
        bool valid = false;
        int col = -1;              // the rail fine column (5*city[183]+2)
        int station_row = -1;      // terminal BLOCK row (this+364), -1 none
    };

    void resolve_tram_run(Tram& t, const Entity& e, const CityGrid& grid) const;
    void resolve_line(const CityGrid& grid);
    // 0x52B680: start a through-run from the top (south=true) or bottom edge.
    void start_run(EntityStore& entities, bool south, IRng* rng);
    // The per-run stop/brake words (0x52B680 tail) for the current consist.
    void set_run_words(bool south, int jitter);
    // The private LCG (sub_712500 recurrence; 15-bit draws).
    std::uint32_t draw() {
        rng_ = rng_ * 214013u + 2531011u;
        return (rng_ >> 16) & 0x7FFFu;
    }
    // Standalone fixtures only.
    std::uint32_t flicker_draw() {
        flicker_rng_ = flicker_rng_ * 214013u + 2531011u;
        return (flicker_rng_ >> 16) & 0x7FFFu;
    }
    const Tram* queue_pred(const Tram& t) const;
    void tick_tram(Tram& t, std::vector<Entity>& ents, int scale, IRng* rng);
    void tick_train(EntityStore& entities, IRng* rng);
    // Pre-v30 loads (save_state.cpp): directions from the rail each tram is
    // on and queues in store order — the fresh-bind rules, re-applied so an
    // in-session load agrees with a fresh process.
    void legacy_reset_trams();

    std::vector<Tram> trams_;
    Train train_;
    std::uint32_t tram_seq_ = 0;   // queue-entry counter (serialized, v30)
    std::uint32_t rng_ = 1;        // private run-start LCG (serialized, v30)
    // Old save slot and fallback for standalone rail fixtures.
    std::uint32_t flicker_rng_ = 1;
    std::uint8_t seed_head_flags54_ = 0;
    std::vector<std::uint8_t> seed_headings_;
    std::array<std::uint8_t, 4> seed_car_flags54_{};
    bool rng_seeded_ = false;      // false until bind seeds / a save restores
    std::uint32_t train_runs_ = 0; // telemetry: run starts since bind
    int fine_h_ = 0;               // map fine height (5H) at bind
};

}  // namespace goc::core
