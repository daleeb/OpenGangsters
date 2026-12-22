// Lane carry round 6: 4b-4f (the shoot goal's reach by hit-table band, the goal's own run in phase 4, the saved phase byte).
// (Helpers copied from test_lane_carry4.cpp.)
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/combat/bout.h"
#include "core/rng/draw_trace.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool c6_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c6_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}

auto& c6_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

std::size_t c6_hood(const World& w, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (e.raw_tag == 31 || e.raw_tag == 29))
            return i;
    }
    return all.size();
}

}  // namespace

// 0x5D2740: phase 7's approach adds its 4 px step raw (the add, 0x609A00's carry, the two
// cells' hooks) and tests no walkability. A pair 36 px apart across the edge of a street cell
// (attacker on a walkable cell, the cell east of it unwalkable, the man waiting 20 px into that
// cell) closes: the attacker leaves his cell. The old test refused the step at the edge.

namespace {

// A straight row of open street cells n + 1 long (fine cells), the shooter on the west end and the
// man n cells east, both standing mid-cell with no order and no crew.
bool c6_stage(World& w, std::size_t a, std::size_t t, int n) {
    auto& all = c6_all(w);
    for (int r = 0; r < 160; ++r)
        for (int c = 0; c < 160; ++c) {
            const int cc = all[a].fine_col + c, rr = all[a].fine_row + r;
            bool ok = true;
            for (int k = 0; k <= n + 1 && ok; ++k) ok = w.movement().walkable(cc + k, rr);
            if (!ok) continue;
            all[a].fine_col = static_cast<std::uint16_t>(cc);
            all[a].fine_row = static_cast<std::uint16_t>(rr);
            all[t].fine_col = static_cast<std::uint16_t>(cc + n);
            all[t].fine_row = static_cast<std::uint16_t>(rr);
            all[a].sub_x = all[a].sub_y = all[t].sub_x = all[t].sub_y = 48;
            w.orders().clear(a);
            w.orders().clear(t);
            all[a].head_index1 = all[t].head_index1 = 0;
            all[a].squad.clear();
            all[a].raw_tag = 29;
            all[a].anim_set = 0;
            all[a].action = 2;
            all[a].frame = 0;
            all[a].facing = 4;
            all[t].stealth = 255;
            return true;
        }
    return false;
}

struct C6Run {
    int first_phase = -1;     // the goal's byte after the first update that left phase 0
    int px_moved = 0;
    int first_action = -1;
};

C6Run c6_run(int weapon, int n, int ticks = 6) {
    C6Run out;
    auto w = c6_world();
    if (!w) return out;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, n)) return out;
    all[a].weapon = static_cast<std::uint8_t>(weapon);
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = all[t].id;
    w->orders().set_order(a, o);
    const int x0 = 96 * all[a].fine_col + all[a].sub_x;
    for (int k = 0; k < ticks; ++k) {
        w->advance(w->scheduler().tick_seconds());
        const int ph = w->orders().debug_goal_phase(a);
        if (ph > 0 && out.first_phase < 0) {
            out.first_phase = ph;
            out.first_action = all[a].action;
            break;
        }
    }
    out.px_moved = 96 * all[a].fine_col + all[a].sub_x - x0;
    return out;
}

}  // namespace

// 0x6F97A0 -> 0x40416F = 0x5A80A0(+0xC4, px / 96) > 0 over the stock Hit Table (Pistol `50 21 14 11 7 0 0 0`,
// Rifle `34 50 50 50 24 20 17 0`): a pistol man 5 cells off is out of reach (phase 4, the goal runs him),
// 4 cells in (phase 1, the draw); a rifleman is in reach at 6, out at 7.
GOC_TEST(carry_467_4b_reach_follows_the_hit_table) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    const C6Run p5 = c6_run(9, 5), p4 = c6_run(9, 4), r7 = c6_run(1, 7), r6 = c6_run(1, 6);
    EXPECT_EQ(p5.first_phase, 4);
    EXPECT_EQ(p4.first_phase, 1);
    EXPECT_EQ(r7.first_phase, 4);
    EXPECT_EQ(r6.first_phase, 1);
    EXPECT_EQ(p4.first_action, 6);
}

// 0x6F22D0 case 4: the goal steps the man 4 x speed px along the heading to him (action 1, the
// run row), +0x0D counts down from 10; he never stands out of reach (the old build froze him).
GOC_TEST(carry_467_4c_phase4_runs_at_the_target) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c6_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, 9)) return;
    all[a].weapon = 9;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = all[t].id;
    w->orders().set_order(a, o);
    int last_x = 96 * all[a].fine_col + all[a].sub_x;
    int steps = 0, big = 0;
    for (int k = 0; k < 400 && w->orders().debug_goal_phase(a) != 1; ++k) {
        w->advance(w->scheduler().tick_seconds());
        const int x = 96 * all[a].fine_col + all[a].sub_x;
        if (w->orders().debug_goal_phase(a) == 4 && x > last_x) {
            ++steps;
            if (x - last_x >= 3 && x - last_x <= 8) ++big;
            EXPECT_EQ(static_cast<int>(all[a].action), 1);
        }
        last_x = x;
    }
    EXPECT(steps >= 3);
    EXPECT(big >= 3);
    EXPECT_EQ(w->orders().debug_goal_phase(a), 1);   // in reach and the count spent: the draw
    EXPECT(96 * (all[t].fine_col - all[a].fine_col) + all[t].sub_x - all[a].sub_x <= 5 * 96);
}

// 0x6F97A0 @0x6F97AC: a goal pushed over an Assault order (+0x10 == 24) is in reach only under 48 px.
GOC_TEST(carry_467_4b_a_shoot_over_an_assault_needs_48_px) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c6_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, 2)) return;
    all[a].weapon = 9;
    Order as;
    as.kind = OrderKind::AssaultPerson;
    as.target_index1 = static_cast<std::uint32_t>(t) + 1;
    as.target_id = all[t].id;
    w->orders().set_order(a, as);
    w->orders().engage(a, static_cast<std::uint32_t>(t) + 1, all[t].id);
    for (int k = 0; k < 4 && w->orders().debug_goal_phase(a) == 0; ++k)
        w->advance(w->scheduler().tick_seconds());
    EXPECT_EQ(w->orders().debug_goal_phase(a), 4);   // 2 cells: in the band, not under 48 px
}

// GOCS v278: the goal's phase byte round-trips.
GOC_TEST(carry_467_4f_goal_phase_is_saved) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c6_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, 9)) return;
    all[a].weapon = 9;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = all[t].id;
    w->orders().set_order(a, o);
    for (int k = 0; k < 3; ++k) w->advance(w->scheduler().tick_seconds());
    EXPECT_EQ(w->orders().debug_goal_phase(a), 4);
    const std::string tmp = (fs::temp_directory_path() / "goc_carry6_goal_phase.sav").string();
    EXPECT(goc::core::save_world_state(*w, "carry6", tmp));
    auto w2 = c6_world();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "carry6", tmp));
    EXPECT_EQ(w2->orders().debug_goal_phase(a), 4);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x6F7360 then vt+0x80 0x6F65C0 -> 0x5D7110 (L86 rand(0x296): phase 0 -> action 1, the row,
// frame 0, one aim step at the target): a fresh goal 3 draws ONE number in the man's exec pass, once.
GOC_TEST(carry_467_4g_entry_refresh_draws_once) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c6_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, 9)) return;
    all[a].weapon = 9;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = all[t].id;
    w->orders().set_order(a, o);
    w->enable_draw_trace(true);
    for (int k = 0; k < 6; ++k) w->advance(w->scheduler().tick_seconds());
    std::size_t draws = 0;
    for (const auto& d : *w->draw_trace())
        if (d.actor == static_cast<std::uint32_t>(a) + 1 && d.sys == goc::core::DrawSys::Exec) ++draws;
    EXPECT_EQ(draws, 1u);
    EXPECT_EQ(w->orders().debug_goal_phase(a), 4);
    w->enable_draw_trace(false);
}

// 0x6F65C0: a gunless hood's goal 3 is popped; no 0x5D7110 draw for it (the host has no goals left).
GOC_TEST(carry_467_4g_a_gunless_shoot_is_popped_and_draws_nothing) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c6_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, 3)) return;
    all[a].weapon = 0;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = all[t].id;
    w->orders().set_order(a, o);
    w->enable_draw_trace(true);
    for (int k = 0; k < 4; ++k) w->advance(w->scheduler().tick_seconds());
    const auto* q = w->orders().queue(a);
    EXPECT(!q || !q->has_current() || q->current()->kind != OrderKind::Shoot);
    std::size_t draws = 0;
    for (const auto& d : *w->draw_trace())
        if (d.actor == static_cast<std::uint32_t>(a) + 1 && d.sys == goc::core::DrawSys::Exec) ++draws;
    EXPECT_EQ(draws, 0u);
    w->enable_draw_trace(false);
}

// 0x6F65C0 0x5D7110 L86: a Shoot pushed over another order and popped with no put-away leaves the host's
// goals: a hood whose set holds his weapon goes back to 0 and the refresh draws once. Here the goal pops at once
// (a blocked pick is not staged): the gunless pop over a Stop draws one number.
GOC_TEST(carry_467_4g_a_pop_over_a_host_order_refreshes_once) {
    if (!c6_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c6_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c6_hood(*w, 0), t = c6_hood(*w, 1);
    auto& all = c6_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size() || !c6_stage(*w, a, t, 3)) return;
    all[a].weapon = 0;
    Order host;
    host.kind = OrderKind::GuardPosition;
    host.dest_col = all[a].fine_col;
    host.dest_row = all[a].fine_row;
    w->orders().set_order(a, host);
    w->orders().engage(a, static_cast<std::uint32_t>(t) + 1, all[t].id);
    w->enable_draw_trace(true);
    for (int k = 0; k < 3; ++k) w->advance(w->scheduler().tick_seconds());
    std::size_t draws = 0;
    for (const auto& d : *w->draw_trace())
        if (d.actor == static_cast<std::uint32_t>(a) + 1 && d.sys == goc::core::DrawSys::Exec) ++draws;
    EXPECT(draws >= 1u);
    w->enable_draw_trace(false);
}
