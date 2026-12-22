// Lane carry round 12. The flee goal is retail's goal 5 (0x5D2740 case 5,)
// : a straight run on the 0x60A970 heading from the threat, 4 px a person update
// (0x60AC10 / 0x60AC50), no GoTo under him; > 960 px on an axis ends it; a step into a cell that is
// missing, not a street (vt+0x20 != 0) or shape > 0x36 stops him and 0x5D6EF0 finds a point to walk
// to (the walk goal pushed, the goal's +14 flag 0, popped when the walk is spent).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/fire/fire_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::FireSystem;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool c12_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c12_world() {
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
    w.advance(w.scheduler().tick_seconds());
    return w;
}

auto& c12_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

// The cast: a hood (the runner) and a rival hood (the threat), every other gang man and officer
// moved to a corner; no orders; the pair is put by the caller.
bool c12_cast(World& w, std::size_t& hood, std::size_t& rival) {
    auto& all = c12_all(w);
    hood = rival = SIZE_MAX;
    int g = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang < 0 || e.gang > 3) continue;
        if (hood == SIZE_MAX) {
            hood = i;
            g = e.gang;
        } else if (e.gang != g && rival == SIZE_MAX) {
            rival = i;
        }
    }
    if (hood == SIZE_MAX || rival == SIZE_MAX) return false;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || i == hood || i == rival) continue;
        if ((e.raw_tag >= 17 && e.raw_tag <= 20) || e.gang >= 0) {
            e.fine_col = 5;
            e.fine_row = 5;
        }
    }
    for (const std::size_t i : {hood, rival}) {
        w.orders().clear(i);
        all[i].arrested = all[i].aboard = all[i].custody = all[i].burning = false;
        all[i].flee_from1 = 0;
        all[i].flee_walk = false;
        all[i].weapon = 0;
    }
    return true;
}

bool c12_street(const World& w, int c, int r) {
    const goc::core::CityGrid* g = w.grid();
    if (!g || c < 0 || r < 0) return false;
    const goc::core::Cell* cl = g->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    return cl && cl->type == 0 && cl->shape <= 0x36 && w.movement().walkable(c, r);
}

// A column with `len` street cells in a row going north from (col, row) (row - len + 1 .. row).
bool c12_run(const World& w, int len, int& col, int& row) {
    const goc::core::CityGrid* g = w.grid();
    if (!g) return false;
    for (int c = 8; c < static_cast<int>(g->fine_width()) - 8; ++c)
        for (int r = len + 2; r < static_cast<int>(g->fine_height()) - 3; ++r) {
            bool ok = c12_street(w, c, r + 1);
            for (int k = 0; ok && k < len; ++k) ok = c12_street(w, c, r - k);
            if (ok) {
                col = c;
                row = r;
                return true;
            }
        }
    return false;
}

void c12_put(Entity& e, int c, int r, int sx, int sy) {
    e.fine_col = static_cast<std::uint16_t>(c);
    e.fine_row = static_cast<std::uint16_t>(r);
    e.sub_x = static_cast<std::int8_t>(sx);
    e.sub_y = static_cast<std::int8_t>(sy);
}

int c12_wx(const Entity& e) { return 96 * static_cast<int>(e.fine_col) + e.sub_x; }
int c12_wy(const Entity& e) { return 96 * static_cast<int>(e.fine_row) + e.sub_y; }

}  // namespace

// 0x5D2740 case 5: every update he moves 4 px on the 0x60A970 heading from the threat (here due
// north: (0, -4)), plays the Flee row (action 3), and the order he was on is not walked: the
// queue holds his own GoTo, not an auto-issued one, and its dest is untouched.
GOC_TEST(carry_12_flee_is_a_straight_four_px_run_on_the_heading_with_no_goto_under_him) {
    if (!c12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c12_world();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t h = 0, t = 0;
    if (!c12_cast(*w, h, t)) { std::printf("  (skipped: no cast)\n"); return; }
    int col = 0, row = 0;
    if (!c12_run(*w, 14, col, row)) { std::printf("  (skipped: no street run)\n"); return; }
    auto& all = c12_all(*w);
    c12_put(all[h], col, row, 48, 48);
    c12_put(all[t], col, row + 1, 48, 48);
    w->reanchor_systems();
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = static_cast<std::uint32_t>(goc::core::kOrderPlanned);
    go.dest_col = static_cast<std::uint16_t>(col + 40);
    go.dest_row = static_cast<std::uint16_t>(row);
    w->orders().set_order(h, go);
    EXPECT(w->orders().start_flee(h, t, const_cast<goc::core::EntityStore&>(w->entities()),
                                  w->movement()));
    EXPECT_EQ(all[h].flee_from1, static_cast<std::uint32_t>(t) + 1);
    EXPECT(!all[h].flee_walk);
    int moved = 0, wrong = 0, auto_goto = 0, not_flee_row = 0;
    for (int k = 0; k < 600 && all[h].flee_from1 != 0 && !all[h].flee_walk; ++k) {
        const int x0 = c12_wx(all[h]), y0 = c12_wy(all[h]);
        const int hx = x0 - c12_wx(all[t]), hy = y0 - c12_wy(all[t]);
        const std::uint8_t hd = FireSystem::heading_to(hx, hy);
        w->debug_run_ticks(1);
        if (all[h].flee_from1 == 0 || all[h].flee_walk) break;
        const int dx = c12_wx(all[h]) - x0, dy = c12_wy(all[h]) - y0;
        if (dx == 0 && dy == 0) continue;
        ++moved;
        if (dx != FireSystem::mul_sin(hd, 4) || dy != FireSystem::mul_cos(hd, 4)) ++wrong;
        if (all[h].action != static_cast<std::uint8_t>(goc::data::PersonAction::Flee)) ++not_flee_row;
        const goc::core::OrderQueue* q = w->orders().queue(h);
        const Order* cur = q ? q->current() : nullptr;
        if (!cur || cur->kind != OrderKind::GoTo || (cur->flags & goc::core::kOrderAutoIssued) ||
            cur->dest_col != col + 40)
            ++auto_goto;
    }
    std::printf("  flee updates %d: off-heading %d, off-row %d, order disturbed %d\n", moved, wrong,
                not_flee_row, auto_goto);
    EXPECT(moved >= 20);
    EXPECT_EQ(wrong, 0);
    EXPECT_EQ(not_flee_row, 0);
    EXPECT_EQ(auto_goto, 0);
}

// past 960 px on an axis from the threat the goal pops (0x4030D5) and he stands; the
// order underneath is where it was (no walk was pushed, nothing completed).
GOC_TEST(carry_12_flee_ends_past_960_px_and_leaves_the_order_alone) {
    if (!c12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c12_world();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t h = 0, t = 0;
    if (!c12_cast(*w, h, t)) { std::printf("  (skipped: no cast)\n"); return; }
    int col = 0, row = 0;
    if (!c12_run(*w, 14, col, row)) { std::printf("  (skipped: no street run)\n"); return; }
    auto& all = c12_all(*w);
    // 9 cells + 80 px off to the south: the first step past 960 ends it.
    c12_put(all[h], col, row, 48, 48);
    c12_put(all[t], col, row + 1, 48, 48);
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = static_cast<std::uint32_t>(goc::core::kOrderPlanned);
    go.dest_col = static_cast<std::uint16_t>(col + 40);
    go.dest_row = static_cast<std::uint16_t>(row);
    w->orders().set_order(h, go);
    w->reanchor_systems();
    EXPECT(w->orders().start_flee(h, t, const_cast<goc::core::EntityStore&>(w->entities()),
                                  w->movement()));
    int k = 0;
    for (; k < 900 && all[h].flee_from1 != 0; ++k) w->debug_run_ticks(1);
    EXPECT_EQ(all[h].flee_from1, 0u);
    const int d = std::max(std::abs(c12_wx(all[h]) - c12_wx(all[t])),
                           std::abs(c12_wy(all[h]) - c12_wy(all[t])));
    std::printf("  ended after %d ticks at %d px\n", k, d);
    EXPECT(d > 960 && d <= 960 + 4 + 96);   // one step past the line (the order-tick lag of one update)
    EXPECT(all[h].action != static_cast<std::uint8_t>(goc::data::PersonAction::Flee));
    const goc::core::OrderQueue* q = w->orders().queue(h);
    const Order* cur = q ? q->current() : nullptr;
    EXPECT(cur && cur->kind == OrderKind::GoTo && cur->dest_col == col + 40);
}

// a step into a cell that is not a street (here: the next cell north is a building or
// off the map) leaves him where he is, 0x5D6EF0 finds a walkable point along the sign bytes (up to
// 30 cells, +-5 across), the walk is pushed (flee_walk = the goal's +14 flag 0), and when it is
// spent the goal pops.
GOC_TEST(carry_12_a_blocked_step_pushes_a_walk_and_the_goal_pops_when_it_ends) {
    if (!c12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c12_world();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t h = 0, t = 0;
    if (!c12_cast(*w, h, t)) { std::printf("  (skipped: no cast)\n"); return; }
    const goc::core::CityGrid* g = w->grid();
    int col = -1, row = -1;
    for (int c = 8; c < static_cast<int>(g->fine_width()) - 8 && col < 0; ++c)
        for (int r = 8; r < static_cast<int>(g->fine_height()) - 8; ++r) {
            const goc::core::Cell* up = g->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r - 1));
            if (c12_street(*w, c, r) && c12_street(*w, c, r + 1) && up && up->type != 0) {
                col = c;
                row = r;
                break;
            }
        }
    if (col < 0) { std::printf("  (skipped: no blocked edge)\n"); return; }
    auto& all = c12_all(*w);
    c12_put(all[h], col, row, 48, 1);   // a -4 px step crosses the north edge
    c12_put(all[t], col, row + 1, 48, 48);
    w->reanchor_systems();
    EXPECT(w->orders().start_flee(h, t, const_cast<goc::core::EntityStore&>(w->entities()),
                                  w->movement()));
    bool pushed = false;
    for (int k = 0; k < 40 && !pushed; ++k) {
        w->debug_run_ticks(1);
        pushed = all[h].flee_walk;
    }
    EXPECT(pushed);
    if (!pushed) return;
    EXPECT_EQ(static_cast<int>(all[h].fine_row), row);   // the blocked step did not move him
    const goc::core::OrderQueue* q = w->orders().queue(h);
    const Order* cur = q ? q->current() : nullptr;
    EXPECT(cur && cur->kind == OrderKind::GoTo && (cur->flags & goc::core::kOrderAutoIssued));
    if (cur) {
        const int d = std::max(std::abs(static_cast<int>(cur->dest_col) - col),
                               std::abs(static_cast<int>(cur->dest_row) - row));
        EXPECT(d <= 30 + 7 + 5);
    }
    for (int k = 0; k < 3000 && all[h].flee_from1 != 0; ++k) w->debug_run_ticks(1);
    EXPECT_EQ(all[h].flee_from1, 0u);
    EXPECT(!all[h].flee_walk);
}
