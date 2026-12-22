// Lane carry round 5: c (phase 7's raw step) and 4a (SetPhase's facing by class).
// (Helpers copied from test_lane_carry4.cpp.)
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

bool c5_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> c5_world() {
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

auto& c5_all(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }

std::size_t c5_hood(const World& w, int gang) {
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
GOC_TEST(carry_460c_phase7_step_is_raw_into_an_unwalkable_cell) {
    if (!c5_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c5_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    const std::size_t a = c5_hood(*w, 0), t = c5_hood(*w, 1);
    auto& all = c5_all(*w);
    EXPECT(a < all.size() && t < all.size());
    if (a >= all.size() || t >= all.size()) return;
    bool placed = false;
    for (int r = 0; r < 120 && !placed; ++r)
        for (int c = 0; c < 120 && !placed; ++c) {
            const int cc = all[a].fine_col + c, rr = all[a].fine_row + r;
            if (!w->movement().walkable(cc, rr) || w->movement().walkable(cc + 1, rr)) continue;
            all[a].fine_col = static_cast<std::uint16_t>(cc);
            all[t].fine_col = static_cast<std::uint16_t>(cc + 1);
            all[a].fine_row = all[t].fine_row = static_cast<std::uint16_t>(rr);
            all[a].sub_x = 80;
            all[t].sub_x = 20;
            all[a].sub_y = all[t].sub_y = 48;
            placed = true;
        }
    EXPECT(placed);
    if (!placed) return;
    const int start_col = all[a].fine_col;
    w->orders().clear(t);
    all[t].head_index1 = 0;
    all[a].raw_tag = 31;   // a class-31 hood answers through 0x4E0620 on himself
    all[a].weapon = all[t].weapon = 0;
    all[t].raw_tag = 31;
    EXPECT_EQ(w->debug_bout_target_reacts(t, a), 1);   // 36 px: in contact, both men get records
    EXPECT_EQ(w->debug_bout_target_reacts(a, t), 1);
    bool crossed = false;
    for (int k = 0; k < 40 && !crossed; ++k) {
        w->debug_fight_update(a);
        if (w->entities().all()[a].fine_col > start_col) crossed = true;
    }
    EXPECT(crossed);
}

// 0x6F63F0 (hood: the old-phase switch's cases 1 and 4 double, @0x6F6432 "default, cases 0, 5") and
// 0x5192D0 / 0x427810 (police: case 1 only; 0 / 4 / 5 are `default: break`): the x2 into the aim row
// follows the OLD phase, so the approach's 4 -> 2 keeps a policeman's facing byte.
GOC_TEST(carry_467_4a_set_phase_doubles_the_facing_by_old_phase_and_class) {
    if (!c5_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = c5_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(w->scheduler().tick_seconds());
    auto& all = c5_all(*w);
    std::size_t hood = c5_hood(*w, 0), cop = all.size();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) { cop = i; break; }
    EXPECT(hood < all.size());
    EXPECT(cop < all.size());
    if (hood >= all.size() || cop >= all.size()) return;
    const auto run = [&](std::size_t i, int from) {
        Entity& e = all[i];
        e.facing = 3;
        EXPECT(w->orders().debug_shoot_set_phase(i, from, 2, e, w->movement()));
        return static_cast<int>(e.facing);
    };
    EXPECT_EQ(run(hood, 4), 6);
    EXPECT_EQ(run(hood, 1), 6);
    EXPECT_EQ(run(hood, 0), 3);
    EXPECT_EQ(run(cop, 1), 6);
    EXPECT_EQ(run(cop, 4), 3);
    EXPECT_EQ(run(cop, 0), 3);
}
