// Custom games, B19, B69; and the retired agents of B82.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

#include "core/orders/orders.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/rules/custom_rules.h"
#include "core/sim/world.h"
#include "custom_rig.h"
#include "present/views/rooftop_view.h"

namespace {
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Rule;
using goc::core::World;
using goctest::CustomRig;
constexpr const char* kSkip = "  (skipped: no install)\n";
}  // namespace

// B07 (recode-only rule): "At war" is between gangs: nobody plans a hit on his own boss.
GOC_TEST(b07_a_gang_at_war_leaves_its_own_boss_alone) {
    CustomRig rig("b07");
    if (!rig.ok) { std::printf(kSkip); return; }
    const auto rules = goctest::rules_with({{Rule::People, 500}, {Rule::Gangs, 4}, {Rule::FirstDay, 2}, {Rule::RivalHoods, 25}});
    EXPECT(rig.city(20260712, &rules));
    World& w = rig.world;
    const std::size_t n = w.gangs().size();
    int war = 0;
    for (std::size_t g = 0; g < n; ++g)
        for (std::size_t o = 0; o < n; ++o) war += o != g && w.gangs()[g].stance[o] == goc::core::kStanceWar;
    EXPECT_EQ(war, static_cast<int>(n * (n - 1)));
    const auto hunts = [&](std::size_t i, std::uint32_t target1) {
        const auto* q = w.orders().queue(i);
        const auto kill = [&](const goc::core::Order& o) { return o.kind == goc::core::OrderKind::KillPerson && o.target_index1 == target1; };
        return q && ((q->has_current() && kill(*q->current())) || std::any_of(q->pending().begin(), q->pending().end(), kill));
    };
    int others = 0, own = 0;
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
    std::vector<std::uint32_t> boss;
    for (std::size_t g = 0; g < n; ++g) boss.push_back(w.designated_boss_index1(g));
    for (int t = 0; t < 2000; t += 8) {   // in 1.6 two bosses were dead by update 456 of this city
        for (std::size_t g = 0; g < n; ++g)
            for (std::size_t i = 0; boss[g] != 0 && i < w.entities().all().size(); ++i) {
                const Entity& e = w.entities().all()[i];
                if (e.kind == EntityKind::Person && e.gang >= 0 && hunts(i, boss[g])) ++(e.gang == static_cast<int>(g) ? own : others);
            }
        w.debug_run_ticks(8);
    }
    std::printf("  men after a boss: %d of another gang, %d of his own\n", others, own);
    EXPECT_EQ(own, 0);
    for (const std::uint32_t b : boss) EXPECT(b != 0 && w.entities().all()[b - 1].alive);
}

// B19 (recode-only sizes): in a city taller than wide, rivals look around the south as well.
GOC_TEST(b19_rivals_explore_the_south_of_a_tall_city) {
    CustomRig rig("b19");
    if (!rig.ok) { std::printf(kSkip); return; }
    const auto rules = goctest::rules_with({{Rule::MapWidth, 40}, {Rule::MapHeight, 51}, {Rule::People, 500}});
    EXPECT(rig.city(1234, &rules));
    World& w = rig.world;
    auto& cells = const_cast<CityGrid&>(*w.grid()).cells_mutable();
    for (Cell& c : cells)
        if (c.runner_gang == 0 || (c.premises && c.premises->owner_gang == 0)) c.known_mask &= static_cast<std::uint8_t>(~2u);
    int sites = 0;
    std::uint32_t last = 0xFFFFFFFF;
    for (Cell& c : cells) {   // gang 0's only places that gang 1 knows: three, below row 40
        const std::uint32_t row = c.fine_row / 5u, key = row * 1000u + c.fine_col / 5u;
        const std::uint32_t x = c.fine_col % 5u, y = c.fine_row % 5u;
        if (sites == 3 || row < 41 || x < 1 || x > 3 || y < 1 || y > 3 || key == last || c.type != 3 || c.runner_gang >= 0 || c.premises ||
            c.master_col != 0xFFFF)
            continue;
        c.runner_gang = 0;
        c.known_mask |= 2u;
        last = key;
        ++sites;
    }
    EXPECT_EQ(sites, 3);
    const_cast<std::vector<goc::core::GangDef>&>(w.gangs())[1].stance[0] = goc::core::kStanceCeaseFire;
    int explore = 0, empty = 0;
    for (int run = 0; run < 300; ++run) {
        const auto notes = w.debug_plan_attack(1, 0, 57);
        if (notes.empty()) ++empty;
        else explore += notes[0].kind == goc::core::OrderKind::Explore;
    }
    std::printf("  300 plans: %d to explore, %d without an order\n", explore, empty);
    EXPECT(explore > 0);
    EXPECT_EQ(empty, 0);
}

// B69 (recode-only sizes): without a river nobody in the south walks by way of a bridge that is not there.
GOC_TEST(b69_a_short_walk_in_the_south_stays_short) {
    CustomRig rig("b69");
    if (!rig.ok) { std::printf(kSkip); return; }
    for (const int river : {1, 2}) {
        const auto rules = goctest::rules_with({{Rule::MapWidth, 51}, {Rule::MapHeight, 51}, {Rule::River, river}, {Rule::People, 500}});
        EXPECT(rig.city(78, &rules));
        const CityGrid& g = *rig.world.grid();
        goc::core::MovementSystem m;
        m.set_grid(&g);
        m.set_actions(&*rig.assets.actions);
        m.set_anim_shapes(rig.assets.anim_shapes);
        m.set_door_finder(&rig.world.civilians());
        const int fh = static_cast<int>(g.fine_height());
        std::vector<std::pair<int, int>> south;
        for (int y = fh - 35; y < fh; ++y)
            for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
                const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                if (c->type == 0 && (c->attr & 1) && c->shape <= 0x14) south.push_back({x, y});
            }
        EXPECT(south.size() > 100);
        if (south.size() <= 100) return;
        goc::core::Msvc1998Rng pick(99u), rng(5u);
        const auto any = [&] { return south[(pick.next_u32() * 32768u + pick.next_u32()) % south.size()]; };
        long walked = 0, direct = 0;
        int arrived = 0;
        for (int n = 0; n < 60; ++n) {
            const auto a = any();
            auto b = a;
            for (int z = 0; z < 20000 && (b == a || std::abs(a.first - b.first) + std::abs(a.second - b.second) > 14); ++z) b = any();
            goc::core::EntityStore es;
            Entity e;
            e.id = 1;
            e.kind = EntityKind::Person;
            e.raw_tag = 29;
            e.gang = 0;
            e.fine_col = static_cast<std::uint16_t>(a.first);
            e.fine_row = static_cast<std::uint16_t>(a.second);
            e.sub_x = e.sub_y = 48;
            for (int q = 0; q < 4; ++q)
                if (m.quad_walkable(a.first, a.second, 24 + 48 * (q / 2), 24 + 48 * (q % 2))) {
                    e.sub_x = static_cast<std::int8_t>(24 + 48 * (q / 2));
                    e.sub_y = static_cast<std::int8_t>(24 + 48 * (q % 2));
                    break;
                }
            es.add(e);
            m.bind(es);
            m.ensure_agent(0);
            m.set_controlled(0, true);
            if (!m.order_goto(0, b.first, b.second)) continue;
            for (long t = 0; t < 60000 && !m.goto_done(0); ++t) {
                const Entity p = es.all()[0];
                m.walk_pass_begin(es, true);
                m.step_person(0, es, rng, 4);
                m.walk_pass_end();
                const Entity& q = es.all()[0];
                walked += std::abs((q.fine_col - p.fine_col) * 96 + q.sub_x - p.sub_x) + std::abs((q.fine_row - p.fine_row) * 96 + q.sub_y - p.sub_y);
            }
            direct += 96 * (std::abs(a.first - b.first) + std::abs(a.second - b.second));
            arrived += m.goto_arrived(0);
        }
        std::printf("  river rule %d: %d of 60 arrived, %.2f times the direct way\n", river, arrived, static_cast<double>(walked) / static_cast<double>(direct));
        EXPECT(arrived >= 55);
        EXPECT(walked < 4 * direct);
    }
}

// B82: an agent who has gone home (his record is kept, detached) is not on the map any more.
GOC_TEST(b82_no_retired_agents_on_the_rooftop_map) {
    CustomRig r("b82");
    if (!r.ok || !r.session->start_pick("Scene1", 1, 1, "").started) { std::printf(kSkip); return; }
    World& w = r.world;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t who = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && who == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() && all[i].raw_tag >= 17 && all[i].raw_tag <= 20) who = i;
    EXPECT(who != SIZE_MAX);
    if (who == SIZE_MAX) return;
    bool street = false;   // the dots are for people in the street
    for (const Cell& c : w.grid()->cells())
        if (!street && c.type == 0 && c.fine_col > 40 && c.fine_row > 40) {
            all[who].fine_col = c.fine_col;
            all[who].fine_row = c.fine_row;
            all[who].sub_x = all[who].sub_y = 48;
            street = true;
        }
    EXPECT(street);
    const auto picture = [&] {
        const auto& a = r.assets;
        goc::present::RooftopArt art;
        art.roofs = a.roof_tiles ? &*a.roof_tiles : nullptr;
        art.borders = a.med_borders ? &*a.med_borders : nullptr;
        art.templates = a.templates ? &*a.templates : nullptr;
        art.dots = a.dots_bank ? &*a.dots_bank : nullptr;
        art.hq = a.hq_bank ? &*a.hq_bank : nullptr;
        art.medmap = a.medmap_bank ? &*a.medmap_bank : nullptr;
        art.pal = a.pal ? &*a.pal : nullptr;
        goc::present::Framebuffer fb;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(640u * 480u, {0, 0, 0, 255});
        goc::present::RooftopFrame f;
        f.local_gang = 0;
        f.cam_x = 20 * all[who].fine_col - 320;
        f.cam_y = 20 * all[who].fine_row - 240;
        goc::present::RooftopView(*w.grid(), art).render(fb, 0, 0, 640, 480, f, &w.entities().all());
        return fb.px;
    };
    const auto differ = [](const auto& a, const auto& b) {
        std::size_t n = 0;
        for (std::size_t i = 0; i < a.size(); ++i) n += a[i].r != b[i].r || a[i].g != b[i].g || a[i].b != b[i].b;
        return n;
    };
    const auto there = picture();
    all[who].detached = true;
    const auto gone = picture();
    all[who].detached = false;
    all[who].alive = false;   // no dot either
    const auto none = picture();
    EXPECT(differ(there, gone) > 0);
    EXPECT_EQ(differ(gone, none), 0u);
}

// B14 (recode-only sizes): the last blocks in the east and south belong to a patrol area, too.
GOC_TEST(b14_the_police_reach_the_edges_of_a_custom_city) {
    CustomRig rig("b14");
    if (!rig.ok) { std::printf(kSkip); return; }
    const auto rules = goctest::rules_with({{Rule::MapWidth, 51}, {Rule::MapHeight, 51}, {Rule::People, 500}, {Rule::Police, 400}});
    EXPECT(rig.city(1234, &rules));
    const World& w = rig.world;
    int edge = 0, squads = 0, outside = 0;
    for (int week = 0; week < 6 && edge == 0; ++week) {
        rig.weeks(1, 2000);
        for (int t = 0; t < 1000 && edge == 0; t += 100) {
            rig.world.debug_run_ticks(100);
            int now = 0;
            const auto& all = w.entities().all();
            for (std::size_t i = 0; i < all.size(); ++i) {   // the beat is the area of the squad's Patrol (0x577450)
                if (all[i].kind != EntityKind::Person || !all[i].alive || all[i].raw_tag < 17 || all[i].raw_tag > 18) continue;
                const auto* q = w.orders().queue(i);
                const goc::core::Order* o = q ? q->current() : nullptr;
                if (!o || o->kind != goc::core::OrderKind::Patrol || o->area.count() == 0 || o->area.count() > 16) continue;   // 4 x 4 blocks
                ++now;
                outside += o->area.w != 51 || o->area.h != 51;
                bool here = false;
                for (int y = 0; y < 51 && !here; ++y)
                    for (int x = 0; x < 51 && !here; ++x) here = (x >= 48 || y >= 48) && o->area.test(x, y);
                edge += here;
            }
            squads = std::max(squads, now);
        }
    }
    std::printf("  %d beats, %d of them in the last three blocks\n", squads, edge);
    EXPECT_EQ(outside, 0);
    EXPECT(squads > 0 && edge > 0);
}
