// L18 (2026-12-04): the orders-7 / orders-8 items (the gang Kill never gives
// up on a walk), (the cascade's class-30 victim stands where the command stands) and
// (Collect's stand cell). Is already retail; its pin lives in
// test_lane_w51l03.cpp. Retail reads: (##).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/entity/person_class.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    ctx->w.reanchor_systems();
    return ctx;
}

}  // namespace

// ---- ---------------------------------------------------------------------------------

// No unplaced-centre guard in 0x4DE430: a command at (-1, -1) divides (cwd; idiv 5) to block (0, 0)
// and the claims arm books that block's claimants.
GOC_TEST(w51_072_unplaced_command_walks_block_0_0) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto* grid = const_cast<CityGrid*>(w.grid());
    std::vector<goc::core::GangDef> gangs(4);
    for (auto& g : gangs) g.active = true;
    goc::core::FireContext fc;
    fc.grid = grid;
    fc.gangs = &gangs;
    fc.mayor = &w.mayor_sentiment();
    auto* claims = grid->block_claims_mutable(0, 0);
    EXPECT(claims != nullptr);
    if (!claims) return;
    *claims = {0, 1, 0, 0};
    auto& mayor = w.mayor_sentiment().hostility;
    for (auto& m : mayor) m = 0;
    goc::core::FireSystem::CascadeVictim v;
    v.cls = 30;
    v.gang = 2;
    v.fine_col = -1;
    v.fine_row = -1;
    goc::core::FireSystem::violence_cascade(fc, 3, 100, v, false);
    EXPECT_EQ(static_cast<int>(mayor[1]), 4);   // 4 * 100 / 100 on block (0, 0)'s claimant
    EXPECT_EQ(static_cast<int>(mayor[0]), 0);
}

// A boss victim is the gang's class-30 command (a3+0x0A == 30): the first switch books the gang
// book's hostility (0x6DF6C0), not a person's attitude bytes.
GOC_TEST(w51_072_boss_victim_books_the_gang_book) {
    if (!install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    std::size_t thug = SIZE_MAX, boss = SIZE_MAX;
    int vg = -1;
    for (int g = 0; g < 4 && boss == SIZE_MAX; ++g) {
        const std::uint32_t b1 = w.designated_boss_index1(static_cast<std::size_t>(g));
        if (b1 == 0 || b1 > all.size() || !all[b1 - 1].alive) continue;
        boss = b1 - 1;
        vg = g;
    }
    EXPECT(boss != SIZE_MAX);
    if (boss == SIZE_MAX) return;
    for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 29 && all[i].gang >= 0 && all[i].gang != vg)
            thug = i;
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const auto P = static_cast<std::size_t>(all[thug].gang);
    const auto V = static_cast<std::size_t>(vg);
    w.scheduler().set_speed_level(0);
    w.advance(w.scheduler().tick_seconds());
    EXPECT(w.movement().walkable(52, 77));
    w.orders().clear(thug);
    all[thug].fine_col = 52;   // a street cell (s10's setup), both men put there
    all[thug].fine_row = 77;
    all[thug].sub_x = all[thug].sub_y = 48;
    // The boss beside the thug, held still.
    bool placed = false;
    for (int dy = -1; dy <= 1 && !placed; ++dy)
        for (int dx = -1; dx <= 1 && !placed; ++dx)
            if ((dx || dy) && w.movement().walkable(all[thug].fine_col + dx, all[thug].fine_row + dy)) {
                all[boss].fine_col = static_cast<std::uint16_t>(all[thug].fine_col + dx);
                all[boss].fine_row = static_cast<std::uint16_t>(all[thug].fine_row + dy);
                all[boss].sub_x = all[boss].sub_y = 48;
                placed = true;
            }
    EXPECT(placed);
    w.orders().clear(boss);
    w.movement().set_controlled(boss, true);
    all[thug].intimidation = 255;
    all[thug].firearms = 255;
    gangs[V].hostility[P] = 120;
    const int att0 = all[boss].attitude_hostility[P];
    Order o;
    o.kind = OrderKind::AssaultPerson;
    o.target_index1 = static_cast<std::uint32_t>(boss) + 1;
    o.target_id = all[boss].id;
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    for (int t = 0; t < 3000 && w.orders().queue(thug)->has_current(); ++t) w.debug_run_ticks(1);
    // ph5's 100 (x1.10 -> 132) and the debrief's 50 (x1.05 -> 138), through the byte arm.
    EXPECT(static_cast<int>(gangs[V].hostility[P]) > 120);
    EXPECT_EQ(static_cast<int>(all[boss].attitude_hostility[P]), att0);
    w.movement().set_controlled(boss, false);
}
