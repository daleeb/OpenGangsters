// Lane carry round 4: d.4. 0x4E0620's contact test is the 48 px test (0x60AC90 /
// 0x60ACC0), and the Assault's pursuit pops on 0x6F97A0's in-range (the line and 0x60ACF0
// under 48), so a walk to a standing man ends inside 48 px, not on the next cell.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/combat/bout.h"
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

bool c4_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c4_world() {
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

auto& c4_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

std::size_t c4_hood(const World& w, int gang) {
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

// Attacker and target on open ground one cell apart, both at sub 48 / 48 (96 px).
bool c4_stage(World& w, std::size_t& a, std::size_t& t, bool settle) {
    if (settle) w.advance(w.scheduler().tick_seconds());

    a = c4_hood(w, 0);
    t = c4_hood(w, 1);
    auto& all = c4_all(w);
    if (a >= all.size() || t >= all.size()) return false;
    Entity& ea = all[a];
    Entity& et = all[t];
    const auto* grid = w.grid();
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = grid->at(static_cast<std::uint32_t>(ea.fine_col + c),
                                      static_cast<std::uint32_t>(ea.fine_row + r));
            const auto* c1 = grid->at(static_cast<std::uint32_t>(ea.fine_col + c + 1),
                                      static_cast<std::uint32_t>(ea.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                ea.fine_col = static_cast<std::uint16_t>(ea.fine_col + c);
                ea.fine_row = static_cast<std::uint16_t>(ea.fine_row + r);
                et.fine_col = static_cast<std::uint16_t>(ea.fine_col + 1);
                et.fine_row = ea.fine_row;
                ea.sub_x = ea.sub_y = et.sub_x = et.sub_y = 48;
                return true;
            }
        }
    return false;
}

int c4_px(const Entity& a, const Entity& t) {
    const double dx = 96.0 * (t.fine_col - a.fine_col) + (t.sub_x - a.sub_x);
    const double dy = 96.0 * (t.fine_row - a.fine_row) + (t.sub_y - a.sub_y);
    return static_cast<int>(std::sqrt(dx * dx + dy * dy));
}

}  // namespace

// 0x4E0620: |0x60AC90| > 0x2F or |0x60ACC0| > 0x2F refuses (result 0, the team hurries);
// the old test was one cell on either axis.
GOC_TEST(carry_460d4_4e0620_refuses_at_48_px_not_one_cell) {
    if (!c4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c4_world();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t a = 0, t = 0;
    if (!c4_stage(*w, a, t, true)) { std::printf("  (skipped: no open ground)\n"); return; }
    auto& all = c4_all(*w);
    all[t].head_index1 = 0;
    all[t].raw_tag = 31;   // a class-31 hood answers through 0x4E0620 on himself
    all[a].weapon = all[t].weapon = 0;
    const int r0 = w->debug_bout_target_reacts(t, a);
    EXPECT_EQ(r0, 0);   // a cell apart: 96 px
    // The same cell, 48 px along x: refused (the old test passed it).
    all[t].fine_col = all[a].fine_col;
    all[t].fine_row = all[a].fine_row;
    all[a].sub_x = 10;
    all[t].sub_x = 58;
    all[a].sub_y = all[t].sub_y = 48;
    EXPECT_EQ(w->debug_bout_target_reacts(t, a), 0);
    // 47 px: in contact (last: the brawl starts a bout).
    all[t].sub_x = 57;
    EXPECT_EQ(w->debug_bout_target_reacts(t, a), 1);
}

// The Assault's pursuit pops on 0x6F97A0 (line and < 48 px): the bout starts inside 48 px (plus
// one phase-7 step of 4 px), where the one-cell chase started it 96 px apart.
GOC_TEST(carry_460d4_assault_walk_ends_inside_48_px) {
    if (!c4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c4_world();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t a = 0, t = 0;
    if (!c4_stage(*w, a, t, false)) { std::printf("  (skipped: no open ground)\n"); return; }
    Order o;
    o.kind = OrderKind::AssaultPerson;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = w->entities().all()[t].id;
    w->orders().set_order(a, o);
    int start_px = -1;
    for (int k = 0; k < 600 && start_px < 0; ++k) {
        w->advance(w->scheduler().tick_seconds());
        if (w->orders().in_close_combat(a) || w->orders().in_close_combat(t))
            start_px = c4_px(w->entities().all()[a], w->entities().all()[t]);
    }
    EXPECT(start_px >= 0);
    std::printf("  bout began at %d px\n", start_px);
    EXPECT(start_px < 48 + 8);
}
