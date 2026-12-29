// Fire, bombs and city building.. B62, B71, B72, B79.
#include <algorithm>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

#include "core/combat/choreo.h"
#include "core/entity/entity.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/traffic.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/rules/custom_rules.h"
#include "core/sim/world.h"
#include "custom_rig.h"

namespace {
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::core::World;
using goctest::CustomRig;

constexpr const char* kSkip = "  (skipped: no install)\n";

goc::core::FireContext fire_ctx(World& w) {
    goc::core::FireContext fc;
    fc.grid = const_cast<CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    return fc;
}

bool small_city(CustomRig& rig, std::uint32_t seed, bool fixes = false) {
    const auto rules = goctest::rules_with({{Rule::People, 500}, {Rule::FixOriginalBugs, fixes ? 1 : 0}});
    if (!rig.city(seed, &rules)) return false;
    if (rig.world.planning()) rig.world.begin_working_week();
    rig.world.debug_run_ticks(5);
    return true;
}

std::string bombing_news(const World& w, const Cell& c) {
    goc::core::CrimeEvent crime;
    crime.order_type = 0x19;
    crime.col = c.fine_col;
    crime.row = c.fine_row;
    return w.news_crime_text(&crime);
}
}  // namespace

// B59: 0x557AF0 case 4 marks every type 6 cell of the block, who runs it or not.
GOC_TEST(b59_a_bombed_warehouse_clears_its_whole_block) {
    CustomRig rig("b59");
    if (!rig.ok) { std::printf(kSkip); return; }
    EXPECT(small_city(rig, 7));
    World& w = rig.world;
    std::size_t at = SIZE_MAX;
    for (std::size_t i = 0; i < w.grid()->cells().size() && at == SIZE_MAX; ++i) {
        const Cell& c = w.grid()->cells()[i];
        if (c.type == 6 && c.runner_gang < 0 && c.works_state == 0 && c.master_col == 0xFFFF) at = i;
    }
    EXPECT(at != SIZE_MAX);
    if (at == SIZE_MAX) return;
    const auto standing = [&] {
        int n = 0;
        for (std::size_t k = 0; k < 25; ++k) n += w.grid()->cells()[at / 25 * 25 + k].type == 6;
        return n;
    };
    EXPECT_EQ(standing(), 9);
    goc::core::DefaultRng rng(5);
    const Cell& c = w.grid()->cells()[at];
    w.fire().cell_violence_event(fire_ctx(w), c.fine_col, c.fine_row, 1, 60, rng);
    w.debug_run_ticks(40);
    rig.weeks(1, 400);
    EXPECT_EQ(standing(), 0);
}

// B60, B61: 0x557AF0 makes each lot through 0x527A40, which copies the whole stack of storeys, and stores the razed
// tile's name (0x668350), which the paper prints.
GOC_TEST(b60_a_burnt_shop_keeps_its_height_and_its_name) {
    CustomRig rig("b60");
    if (!rig.ok) { std::printf(kSkip); return; }
    EXPECT(small_city(rig, 7));
    World& w = rig.world;
    std::size_t at = SIZE_MAX;
    for (std::size_t i = 0; i < w.grid()->cells().size() && at == SIZE_MAX; ++i) {
        const Cell& c = w.grid()->cells()[i];
        if (c.type == 3 && c.master_col == 0xFFFF && c.runner_gang < 0 && c.racket_gang < 0 && !c.premises && c.occupied &&
            c.works_state == 0 && c.levels.size() >= 4)
            at = i;
    }
    EXPECT(at != SIZE_MAX);
    if (at == SIZE_MAX) return;
    const Cell& c = w.grid()->cells()[at];
    const std::size_t storeys = c.levels.size();
    const std::string before = bombing_news(w, c);
    goc::core::DefaultRng rng(5);
    w.fire().cell_violence_event(fire_ctx(w), c.fine_col, c.fine_row, 1, 60, rng);
    goc::core::CrimeEvent crime;   // a crime record names the tile, as a real Bomb's does
    crime.serial = 990001;
    crime.order_type = 0x19;
    crime.gang = 0;
    crime.grace = 4;
    crime.col = c.fine_col;
    crime.row = c.fine_row;
    w.justice().crimes_mutable().push_back(crime);
    w.debug_run_ticks(40);
    rig.weeks(1, 400);
    EXPECT_EQ(static_cast<int>(w.grid()->cells()[at].type), 1);
    EXPECT_EQ(w.grid()->cells()[at].levels.size(), storeys);
    EXPECT_EQ(bombing_news(w, w.grid()->cells()[at]), before);
}

// B62: a man who has left the streets is out of a fire's reach.
GOC_TEST(b62_a_street_fire_spares_who_has_left) {
    CustomRig rig("b62");
    if (!rig.ok) { std::printf(kSkip); return; }
    EXPECT(small_city(rig, 7));
    World& w = rig.world;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 17 && all[i].on_map()) cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    goc::core::Projectile p;
    p.col = all[cop].fine_col;
    p.row = all[cop].fine_row;
    p.sub_x = all[cop].sub_x;
    p.sub_y = all[cop].sub_y;
    all[cop].detached = true;
    goc::core::DefaultRng rng(5);
    w.fire().street_molotov(fire_ctx(w), p, rng);
    EXPECT(all[cop].alive && !all[cop].burning);
}

// B71 (recode-only sizes): the original's four churches each have a priest, so a bigger city's do too.
GOC_TEST(b71_every_church_has_a_priest) {
    CustomRig rig("b71");
    if (!rig.ok) { std::printf(kSkip); return; }
    const auto rules = goctest::rules_with({{Rule::MapWidth, 51}, {Rule::MapHeight, 51}, {Rule::People, 500}});
    EXPECT(rig.city(1, &rules));
    const World& w = rig.world;
    int churches = 0, with = 0;
    for (int by = 0; by < 51; ++by)
        for (int bx = 0; bx < 51; ++bx) {
            const auto fc = static_cast<std::uint32_t>(5 * bx + 1), fr = static_cast<std::uint32_t>(5 * by + 2);
            const Cell* c = w.grid()->at(fc, fr);
            if (!c || c->type != 7 || w.grid()->charity_subkind(fc, fr) != 1) continue;
            ++churches;
            for (const auto& e : w.entities().all())
                if (World::is_class24_record(e) && e.anchor_col / 5 == bx && e.anchor_row / 5 == by) { ++with; break; }
        }
    EXPECT(churches > 4);
    EXPECT_EQ(with, churches);
}

// B72: each gang's headquarters is an office of its own, also where big shops fill the blocks.
GOC_TEST(b72_every_gang_starts_in_its_own_office) {
    for (const auto& [seed, gangs, attitude] : {std::tuple{7u, 8, 1}, std::tuple{10u, 6, 2}}) {
        CustomRig rig("b72");
        if (!rig.ok) { std::printf(kSkip); return; }
        const auto rules = goctest::rules_with({{Rule::Gangs, gangs}, {Rule::BusinessBlocks, 200}, {Rule::Attitude, attitude},
                                                {Rule::People, 500}, {Rule::Police, 20}});
        EXPECT(rig.city(seed, &rules));
        const World& w = rig.world;
        for (std::size_t g = 0; g < w.gangs().size(); ++g) {
            const auto& d = w.gangs()[g];
            if (!d.active) continue;
            const Cell* c = w.grid()->at(static_cast<std::uint32_t>(d.hq_col), static_cast<std::uint32_t>(d.hq_row));
            EXPECT(c && c->type == 2 && c->premises && c->premises->ill_type == 10 && c->premises->owner_gang == static_cast<int>(g));
        }
    }
}
