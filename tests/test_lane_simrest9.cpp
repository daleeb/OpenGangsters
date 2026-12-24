// Lane simrest round 9 (2026-12-12): the shop keepers (0x6268D0 L65 / 0x58E9A0 L59 /
// the sale 0x626FA0 L37), GOCS v277 placeholder. The reads are ".13".
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/lot_churn.h"
#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/sim/save_state.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;

namespace {

bool sr9_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

struct Seq9 final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return v[i++ % v.size()]; }
    void seed(std::uint32_t) override {}
};

std::optional<goc::core::CityGenResult> sr9_gen(std::uint32_t seed, bool pre_v277) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.opponents = 1;   // gangs 2 and 3 do not exist: the 0x6566A0 band walk leaves their channels alone
    p.generator_pre_v277 = pre_v277;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
}

bool sr9_master(const Cell& c) {
    return (c.type == 3 || c.type == 9) && c.master_col == 0xFFFF && c.master_row == 0xFFFF;
}

}  // namespace

// 0x6268D0: after the look (vt+28) the builder makes the keeper (new M, vt+12 = 0x5A2CD0,
// vt+0xAC), THEN rand(0x1A3) % 81 + 10 (the till), THEN rand(0x1A5) % 41 + 80 (the size). Inside a
// ShopKeeperScope the churn develop follows that order; without one it keeps the pre-v277 order
// (the two rolls first, no keeper).
GOC_TEST(simrest9_churn_develop_runs_the_keeper_before_the_two_rolls) {
    if (!sr9_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = sr9_gen(3, false);
    EXPECT(r.has_value());
    if (!r) return;
    goc::core::CityGrid& grid = r->grid;
    std::size_t lot = SIZE_MAX;
    for (std::size_t i = 0; i < grid.cells().size(); ++i)
        if (grid.cells()[i].type == 1 && grid.cells()[i].master_col == 0xFFFF) { lot = i; break; }
    EXPECT(lot != SIZE_MAX);
    if (lot == SIZE_MAX) return;
    int kind = -1;
    for (std::size_t k = 0; k < r->econ.records.size() && kind < 0; ++k)
        if (r->econ.records[k].size == 1 && r->econ.records[k].float_max > 0) kind = static_cast<int>(k);
    EXPECT(kind >= 0);
    goc::core::CityGrid g2 = grid;
    // Pre-v277 order (no scope): 0x1A3 then 0x1A5 = draws 0 and 1; no keeper.
    {
        Seq9 rng;
        rng.v = {40, 7};
        EXPECT(goc::core::build_business_on_lot(grid, r->econ, lot, kind, rng, nullptr));
        EXPECT_EQ(static_cast<int>(grid.cells()[lot].biz_size), 80 + 7 % 41);
    }
    // With the scope: the hook runs first (stream index 0 at the call), then 0x1A3, then 0x1A5.
    {
        Seq9 rng;
        rng.v = {40, 7, 50};
        std::size_t at_hook = 99;
        int calls = 0;
        const std::function<void(Cell&)> hook = [&](Cell& kc) {
            ++calls;
            at_hook = rng.i;
            (void)rng.next_u32();   // the keeper's init draws first
            kc.occupied = 1;
            kc.occ_hostility[0] = 61;
        };
        goc::core::ShopKeeperScope scope(&hook);
        EXPECT(goc::core::build_business_on_lot(g2, r->econ, lot, kind, rng, nullptr));
        EXPECT_EQ(calls, 1);
        EXPECT_EQ(at_hook, std::size_t{0});
        EXPECT_EQ(rng.i, std::size_t{3});
        EXPECT_EQ(static_cast<int>(g2.cells()[lot].biz_size), 80 + 50 % 41);   // 0x1A5 is the last draw
        EXPECT_EQ(g2.cells()[lot].biz_till, (7 % 81 + 10) * r->econ.records[static_cast<std::size_t>(kind)].float_max / 100);
    }
}

// 0x58E9A0 (the type-9 estate) makes the keeper but rolls neither 0x1A3 nor 0x1A5: its ctor 0x626520
// leaves the till 0 and the size 100. A generated type-3 master takes the 0x6268D0 rolls (size
// 80..120). Pre-v277 rolled the size for the tenement too.
GOC_TEST(simrest9_type_9_estate_rolls_no_till_and_no_size) {
    if (!sr9_install()) { std::printf("  (skipped: no install)\n"); return; }
    int nine = 0, three = 0, three_not_100 = 0, old_nine_rolled = 0;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        auto r = sr9_gen(seed, false);
        auto o = sr9_gen(seed, true);
        if (!r || !o) continue;
        for (const Cell& c : r->grid.cells()) {
            if (!sr9_master(c)) continue;
            if (c.runner_gang >= 0) continue;   // an HQ front: the gang sets its size (0x628D20)
            if (c.type == 9) {
                ++nine;
                EXPECT_EQ(static_cast<int>(c.biz_size), 100);
                EXPECT_EQ(static_cast<int>(c.biz_till), 0);
            } else {
                ++three;
                EXPECT(c.biz_size >= 80 && c.biz_size <= 120);
                three_not_100 += c.biz_size != 100;
            }
        }
        for (const Cell& c : o->grid.cells())
            if (sr9_master(c) && c.type == 9 && c.biz_size != 100) ++old_nine_rolled;
    }
    EXPECT(nine > 0);
    EXPECT(three > 0);
    EXPECT(three_not_100 > 0);
    EXPECT(old_nine_rolled > 0);
}

// Every generated master carries its builder's keeper: occupied, the owner pairs (hostility = 20 +
// r % 130, so some are below the old step-28 band's floor 96), while a pre-v277 city has the step-28
// fixup's 96..159 band on every master.
GOC_TEST(simrest9_generated_masters_carry_the_builders_keeper) {
    if (!sr9_install()) { std::printf("  (skipped: no install)\n"); return; }
    int masters = 0, occupied = 0, below96 = 0, old_masters = 0, old_in_band = 0;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        auto r = sr9_gen(seed, false);
        auto o = sr9_gen(seed, true);
        if (!r || !o) continue;
        for (const Cell& c : r->grid.cells()) {
            if (!sr9_master(c)) continue;
            ++masters;
            if (c.runner_gang < 0 || c.occupied) occupied += c.occupied != 0;
            if (c.runner_gang >= 0) continue;
            EXPECT(c.occ_hostility[3] >= 20 && c.occ_hostility[3] <= 149);
            below96 += c.occ_hostility[3] < 96;
        }
        for (const Cell& c : o->grid.cells()) {
            if (!sr9_master(c)) continue;
            ++old_masters;
            const bool in = c.occupied != 0 && c.occ_hostility[3] >= 96 && c.occ_hostility[3] <= 159;
            old_in_band += in;
        }
    }
    EXPECT(masters > 0);
    EXPECT_EQ(occupied, masters);
    EXPECT(below96 > 0);
    EXPECT(old_masters > 0);
    EXPECT_EQ(old_in_band, old_masters);
}

// GOCS v277 placeholder: the stamp, and the regen flag for older saves.
GOC_TEST(simrest9_pre_v277_saves_keep_the_old_generator) {
    EXPECT_EQ(goc::core::current_save_version(), 304u);
    goc::core::SaveGenIdentity gi;
    gi.version = 276;
    EXPECT(goc::core::regen_pre_v277(gi));
    gi.version = 277;
    EXPECT(!goc::core::regen_pre_v277(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v277(gi));
}
