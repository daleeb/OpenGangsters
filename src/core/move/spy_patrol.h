// The tag-36 HQ-patrol spies (class vtable 0x780D28, ctor
// 0x630B30 on the civilian base 0x5D1D20; the city+0x144 list) and their
// keeper 0x6633F0.
//
// The walker is the class update vt+0x4C 0x630F30 (063/00630F30.txt), run
// only while no higher goal runs (0x4033EB): order phase 0 steps the
// waypoint index +0x90 (0..3, wrapping) over the four 6-byte waypoints
// +0x76.. until one is set (col != 0xFFFF), at most 4 tries; four empty
// tries fall back to the home cell +0x3E/+0x3F, and a 4th try (v4 == 4,
// whether or not it found a waypoint) re-rolls the destination through
// 0x606840 (the civilian errand pick). The 0x6071E0 door scan on the
// destination gates the walk (0x568870), phase 1; on the walk's end the
// spy stands 32 ticks (0x40124E(0, 32)) and returns to phase 0.
//
// The waypoints are the four gangs' HQ fronts (0x631190: gang +0x2D0/+0x2D2
// -> the cell's +0x56 front pos6), permuted by row rand(0x1C2) & 0x1F of a
// 32 x 4 table; a destroyed gang or one without an HQ clears its slot.
// 0x631190 runs from the slot setter vt+0xFC 0x630C50 and from the weekly
// vt+0x50 0x631130 (the 0x660B70 bank walk), which then chains the civ16
// weekly 0x5D1EC0: the spy is put back at his home cell (sub 48/48),
// re-picked through 0x606FF0(9) when the 0x609CF0 site gate rejects it.
//
// The keeper 0x6633F0 (rollover 0x65FA00 L672; the generated-city
// bootstrap 0x654C50): with n spies (n != 3) on week 0 it spawns 3 - n at
// once; later weeks it sets the counter pair city[8488] := 3 - n,
// city[8487] := 0 when fewer are owed than missing, else steps city[8487]
// and on 2 / 4 / 8 spawns one (city[8488] - 1). The spawner 0x663480
// takes the first free slot 0..2, runs vt+0xFC(slot) (attitudes: every
// gang hostility 64, fear by slot {96,160,128,160} / {128,96,160,128} /
// {160,128,96,96}) and +0x99 = rand % 3 + 1.
//
// (SIM): the slot setter 0x630C50 opens with the
// civilian init 0x5D1FB0 (thunk 0x407ACC; 063/00630C50.txt L6): Mobile_init2
// 0x5A2CD0 via 0x4A4380 (the id, gender, ethnic group, names and face), the
// pose, the look pick 0x666CC0, the home pick 0x606FF0(9) with home := Pos,
// the position pick 0x606DC0 and vt+4 SetPos, the CIV pairs; then 0x631190
// and the slot attitudes. The spawn runs it through the caller's `init`
// (World: civ_init2_5D1FB0). Was: no init at all, so every spawned spy kept
// name indices 0 (the same first and last name in every city) and was stood
// on his first set waypoint, a gang's HQ front (the "frozen man at HQ" of
// player report 6, three of them stacked when the fronts permuted alike).
// CHOICE (fixtures only): with no `init` the spy still stands on his first
// set waypoint, as before.
// Recorded reductions: the phase-1 0x609CF0 re-walk (the entry leg) is not modelled
// (the walk ends at the door point, as the civilian director's does). The
// weekly home step (0x609CF0 gate, 0x606FF0(9) re-pick, SetPos) is the
// civilian director's weekly_home. The spies tick with the civilians
// (heavy phase), after them.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"

namespace goc::core {

class SpyPatrol {
public:
    // Test observer for 0x606DC0. During city generation the director
    // and movement grid belong to the builder, before World installation.
    using PickObserver = std::function<void(const IRng&, const CivilianDirector&,
                                            const MovementSystem&)>;

    // The cohort marker (Entity::source_section) of the spy persons: the
    // authored L2 records, appended at the store tail by finalize_load.
    static constexpr std::uint8_t kSpySource = 0xFA;

    struct Waypoint {
        std::uint16_t col = 0xFFFF, row = 0xFFFF;
        std::uint8_t sub_x = 0, sub_y = 0;
        bool set() const { return col != 0xFFFF; }
    };
    struct Spy {
        std::uint32_t entity_index = 0;
        std::uint8_t phase = 0;          // order +0x0C bits 10-14 (0 / 1 / 2)
        std::int32_t wait = 0;           // the 0x40124E(0, 32) stand
        std::uint16_t wp_index = 0;      // +0x90
        std::uint32_t slot = 0;          // +0x94
        std::uint8_t b98 = 0, b99 = 1, b9a = 0;
        // +0x9C..+0xAC: the per-target info counts 0x6317B0 writes at the book build;
        // zeroed by the ctor 0x630B30, transient (0x630E50 / 0x630D80 do not stream it).
        // One row per buyer, each human's own book build (count[buyer][target]).
        std::array<std::array<std::int32_t, 5>, 4> count{};
        std::array<Waypoint, 4> wp{};    // +0x76 / +0x7C / +0x82 / +0x88
    };

    // Registers a spy over an already-added entity (the authored cohort).
    void add(const Spy& s) { spies_.push_back(s); }
    void clear() { spies_.clear(); counter_ = 0; owed_ = 0; }
    const std::vector<Spy>& spies() const { return spies_; }
    std::vector<Spy>& spies_mutable() { return spies_; }
    // city[8487] / city[8488].
    std::int32_t counter() const { return counter_; }
    std::int32_t owed() const { return owed_; }
    void set_counters(std::int32_t counter, std::int32_t owed) {
        counter_ = counter;
        owed_ = owed;
    }

    // 0x631190: the HQ-front waypoints of `s` (one rand(0x1C2) draw).
    static void build_waypoints(Spy& s, const std::vector<GangDef>& gangs,
                                const CityGrid& grid, IRng& rng);
    // 0x630F30, one heavy update for every live spy.
    void tick(EntityStore& entities, MovementSystem& movement,
              const CivilianDirector& civ, const OrderSystem* orders,
              IRng& rng, int tick_scale);
    // PERACTOR S1: one spy of tick() (the body, verbatim).
    void tick_one(Spy& s, EntityStore& entities, MovementSystem& movement,
                  const CivilianDirector& civ, const OrderSystem* orders,
                  IRng& rng, int tick_scale);
    // S2: the spy standing for entity `entity_index` (if any) takes his step inside his own
    // update (the spies are a handful: a scan).
    void tick_person(std::size_t entity_index, EntityStore& entities, MovementSystem& movement,
                     const CivilianDirector& civ, const OrderSystem* orders, IRng& rng, int tick_scale) {
        for (Spy& s : spies_)
            if (s.entity_index == entity_index) tick_one(s, entities, movement, civ, orders, rng, tick_scale);
    }
    // 0x631130 + 0x5D1EC0 for every live spy (the 0x660B70 walk).
    void weekly(EntityStore& entities, MovementSystem& movement,
                const CivilianDirector& civ, const std::vector<GangDef>& gangs,
                const CityGrid& grid, IRng& rng);
    // 0x6633F0; returns the spies spawned. `week` = city[2405].
    // `init` is the 0x5D1FB0 civilian init the slot setter opens with (see above).
    using SpyInit = std::function<void(Entity&)>;
    int keeper(EntityStore& entities, const std::vector<GangDef>& gangs,
               const CityGrid& grid, IRng& rng, std::uint32_t week,
               const SpyInit& init = {});
    // Carry r10: the spies whose 0x5D2740 L505 step landed on a 16th (their slot is played now).
    std::vector<std::uint32_t>& base_play_requests() { return base_play_; }
    // Live spies (the keeper's list count this[84]).
    int live_count(const EntityStore& entities) const;

private:
    // 0x663480 (+ 0x630C50): one new spy appended to the store.
    void spawn(EntityStore& entities, const std::vector<GangDef>& gangs,
               const CityGrid& grid, IRng& rng, const SpyInit& init);
    std::vector<Spy> spies_;
    std::vector<std::uint32_t> base_play_;
    std::int32_t counter_ = 0;   // city[8487]
    std::int32_t owed_ = 0;      // city[8488]
};

}  // namespace goc::core
