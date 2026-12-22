// The tag-25 press walkers of the four class-35 newspaper orgs
// (city+0x44; ctor 0x6EF0A0, reader 0x6EF380, citygen spawn 0x6EFA50: 8 per org, vt 0x781E58).
//
// A violent crime goes on the queue of the org whose area holds its block (0x6EFB60, from
// the crime makers 0x4DB700 / 0x7615F0). The org hands each queued crime to a free walker
// (0x6EFCE0), who walks to it (0x702A30) and works it (0x702B40): a count of 8, 10, 12 or 14,
// on even values one photograph (raise the camera, action 5; shoot, action 7, whose event
// frame is the sound row 0x19 62; back to stand), on odd values a step to another spot in the
// cell. At 1 he walks back to the office. The rollover puts them all back indoors, and
// removes an org, walkers too, whose own cell isn't a newspaper's master (0x660B70):
// seen live, all four of Scene1's go at the first rollover. A generated org stands on one.
//
// The walkers are retail's only source of that sound, and have no other sim effect. So their
// rolls stay off the main stream (MovementSystem::press_rng): a crime scene can't shift it.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"

namespace goc::core {

class ReporterPatrol {
public:
    // The cohort marker (Entity::source_section), appended after the spies.
    static constexpr std::uint8_t kReporterSource = 0xF9;
    static constexpr std::uint8_t kAnimSet = 6;   // 0x702710, 0x702B40 L165

    struct Walker {
        std::uint32_t entity_index = 0;
        std::uint8_t org = 0;
        std::uint8_t mode = 0;       // 0 indoors, 1 to the crime, 2 at work, 3 going back
        std::uint16_t counter = 0;   // the Stop goal's +8
        bool shot = false;           // +122 bit 0: a photograph is in the bag
        bool stepping = false;       // the odd count's walk inside the cell
        std::int8_t step_x = 48, step_y = 48;
        std::uint16_t crime_col = 0, crime_row = 0;   // +116
    };
    struct Org {
        std::int16_t office_col = -1, office_row = -1;   // +0xCC / +0xCE
        std::int16_t home_col = -1, home_row = -1;       // +0x3E / +0x3F, the weekly test
        bool gone = false;                               // off city+0x44
        // The org's own +0x44 byte (0x5A1580 @0x5A166E: 0 for a generated org; a stock
        // org takes the scene file's stream byte +13, 0x5A3140 f.46). 0x6EFCE0 f.36 opens the
        // hand-out only while (tick44 & 0x7F) < the speed byte; f.139 -> 0x5D2740 f.505-f.506
        // then ++tick44 (u8 wrap), once per update, window or not.
        std::uint8_t tick44 = 0;
        // +0xBC, the blocks it covers (0x401CC1). A generated city's org holds one quadrant of the
        // city (0x654C50 @0x6555E2-@0x655688, World::finalize_load); there is no fallback.
        std::uint32_t w = 0, h = 0;
        std::vector<std::uint8_t> area;
        std::vector<std::pair<std::uint16_t, std::uint16_t>> queue;   // +156
        // (Lane GAPMISC r2: the org's +0x18 hostility / +0x1C fear, the 0x6F0320 spread's source, are
        // World::newspaper_orgs_ (NewspaperOrg): ONE live byte set, written by the Newspaper buy
        // 0x4CC8F0, the Donate settle 0x4CE3A0 and the crime reactions, and saved (GOCS v37 (d)).
        // Round 1 kept a second, load-time copy here, so the spread read the file bytes.)
        bool covers(int block_col, int block_row) const;
    };

    // 0x660B70: an org stays on city+0x44 only while its own cell (+0x3E / +0x3F,
    // through the master) is a type-3 kind-0x8B master. The weekly cull applies it; the
    // Donate settle (0x4CE3A0, after the cull inside 0x65FA00) applies it too, ahead of the
    // cull, so no Donate reaches an org this rollover removes.
    static bool org_survives(const Org& o, const CityGrid& grid);

    void clear();
    void add_org(const Org& o) { orgs_.push_back(o); }
    void add_walker(const Walker& w) { walkers_.push_back(w); }
    const std::vector<Org>& orgs() const { return orgs_; }
    std::vector<Org>& orgs_mutable() { return orgs_; }
    const std::vector<Walker>& walkers() const { return walkers_; }
    std::vector<Walker>& walkers_mutable() { return walkers_; }

    // 0x6EFB60: a fresh crime of `order_type` at (col, row). Returns true when queued.
    bool report_crime(int order_type, std::uint16_t col, std::uint16_t row);

    // One heavy pass: 0x6EFCE0's hand-out, then 0x702B40 for each walker. `shot` is called
    // with the walker's entity index at each action 7 event frame (0x4088C8, ++ +123).
    template <typename OnShot>
    void tick(EntityStore& entities, MovementSystem& movement, const CivilianDirector& civ,
              int tick_scale, OnShot&& on_shot) {
        reindex(entities);
        // 0x6EFCE0 per org in list order: the window test on the org's own byte, the
        // hand-out, the increment (f.139), then vt+0x4C (0x702B40) on that org's walkers (f.141).
        for (std::size_t oi = 0; oi < orgs_.size(); ++oi) {
            Org& o = orgs_[oi];
            if (o.gone) continue;   // off city+0x44: no update, no increment
            if ((o.tick44 & 0x7Fu) < static_cast<std::uint32_t>(tick_scale))
                hand_out(oi, entities, movement, civ);
            ++o.tick44;
            for (Walker& w : walkers_)
                if (w.org == oi && step_walker(w, entities, movement, civ, tick_scale))
                    on_shot(static_cast<std::size_t>(w.entity_index));
        }
    }
    // The rollover's person pass (0x4A4380 family): order gone, stand, back at the office.
    void weekly(EntityStore& entities, MovementSystem& movement, const CityGrid& grid);
    // Lane GAPMISC: the orgs that were on city+0x44 when this rollover's weekly() ran, in list
    // order: 0x660B70 runs vt+0x50 = 0x6F0320 on each org BEFORE its cull test (@0x660CF7 then
    // @0x660D2E), so each spreads its opinion (World::run_press_opinion_spread) even when the same
    // rollover then culls it.
    const std::vector<std::uint8_t>& spread_orgs() const { return spread_orgs_; }
    // Round 2: a follower 0x6F0320 just built (after its vt+0xC): 0x712810, vt+4 to the org's
    // +0xCC, +0x3E / +0x3F := the office's low bytes, +0x70 := the org (@0x6F05F9-@0x6F0616), and
    // the stand state of a fresh follower indoors.
    void seat_new_walker(Walker& w, Entity& e, MovementSystem& movement) const;
    // Round 2: this rollover's 0x6F0320 refill: the walker slots (indices into walkers()) of the
    // dead followers each org on city+0x44 replaces, in list order, as many as it is short of 8
    // (counted after the dead were unlinked, and before the cull).
    const std::vector<std::uint32_t>& refill_slots() const { return refill_slots_; }

    // Carry r10: the walkers whose 0x5D2740 L505 step landed on a 16th (World plays their slot).
    std::vector<std::uint32_t>& base_play_requests() { return base_play_; }
    // The crimes already looked at (GOCS v59).
    std::uint32_t next_serial = 0;
    // (the shared `pass` gate is gone: each org carries its own tick44)

    // Re-finds the walkers after anything reshuffled the store: they keep their order.
    void reindex(const EntityStore& entities);

private:
    void hand_out(std::size_t oi, EntityStore& entities, MovementSystem& movement,
                  const CivilianDirector& civ);
    bool step_walker(Walker& w, EntityStore& entities, MovementSystem& movement,
                     const CivilianDirector& civ, int tick_scale);
    void go_home(Walker& w, Entity& e, MovementSystem& movement, const CivilianDirector& civ);

    std::vector<Org> orgs_;
    std::vector<std::uint32_t> base_play_;
    std::vector<Walker> walkers_;
    std::vector<std::uint8_t> spread_orgs_;   // this rollover's live orgs (not saved: transient)
    std::vector<std::uint32_t> refill_slots_;   // transient, as above
};

}  // namespace goc::core
