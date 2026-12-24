// Lane simrest round 8 (2026-12-12): B-KITCHEN-BUILDERS, the soup kitchen's M occupier record
// (0x55E8B0: new(0x54) 0x5A1580, vt+12 0x5A2CD0, vt+0xAC, the city list +0x27C), GOCS v276
// placeholder. The reads are ".12".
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
#include "core/sim/keeper_attitudes.h"
#include "core/sim/keeper_record.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::World;

namespace {

bool sr8_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

// A scripted stream: the values in order, each draw counted; past the end it wraps.
struct Seq8 final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return v[i++ % v.size()]; }
    void seed(std::uint32_t) override {}
};

// The generator with no appearance tables and no names (so the kitchen's keeper takes the 11
// draws of the table-less init), a 40 x 32 city.
std::optional<goc::core::CityGenResult> sr8_gen(std::uint32_t seed, bool pre_v276) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.generator_pre_v276 = pre_v276;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
}

bool sr8_is_kitchen(const goc::core::CityGrid& g, const Cell& c) {
    return c.type == 7 && g.charity_subkind(c.fine_col, c.fine_row) == 0;
}

}  // namespace

// 0x55E8B0 for sub 0: the record is the 0x5A2CD0 init (Mobile_init2) on a tag-15 keeper.
// With no tables wired it draws 1 (0x1B9 look tick) + 4 x 2 (0x1BA hostility, 0x1BB fear) + 0x1BC
// gender + 0x1BD ethnic = 11, owner pairs hostility = 20 + r % 130, fear = -20 + r % 100 + hostility
// (Constants 36 / 37 / 10 / 11 stock), kept as the cell's occupier bytes; the ctor 0x5A1580 zeroes
// the +0x20 channel, the tip marks (+0x24 bits 20..23) and the bribed bits (bits 16..19).
GOC_TEST(simrest8_kitchen_keeper_is_the_5A2CD0_init_on_a_tag_15_record) {
    Seq8 rng;
    //        look   k0: h f   k1: h f   k2: h   f   k3: h f   gender ethnic
    rng.v = {0x77, 5, 7, 0, 0, 129, 99, 200, 1, 3, 2};
    goc::core::PersonInitCtx ctx{rng};
    Cell c;
    c.occ_tip_marks = 0xF;
    c.occ_bribed = 0xF;
    c.occ_crime[2] = 9;
    goc::core::make_kitchen_keeper_55E8B0(c, ctx);
    EXPECT_EQ(rng.i, std::size_t{11});
    EXPECT_EQ(static_cast<int>(c.occupied), 1);
    EXPECT_EQ(static_cast<int>(c.occ_hostility[0]), 25);
    EXPECT_EQ(static_cast<int>(c.occ_fear[0]), 12);                    // -20 + 7 + 25
    EXPECT_EQ(static_cast<int>(c.occ_hostility[1]), 20);
    EXPECT_EQ(static_cast<int>(c.occ_fear[1]), 0);                     // -20 + 0 + 20
    EXPECT_EQ(static_cast<int>(c.occ_hostility[2]), 20 + 129 % 130);
    EXPECT_EQ(static_cast<int>(c.occ_fear[2]), 228);                   // -20 + 99 + 149
    EXPECT_EQ(static_cast<int>(c.occ_tip_marks), 0);
    EXPECT_EQ(static_cast<int>(c.occ_bribed), 0);
    EXPECT_EQ(static_cast<int>(c.occ_crime[2]), 0);                    // the caller seeds the baseline
}

// Only the soup kitchen (sub 0) makes the record: the church (1) and the orphanage (2) take the
// other 0x55E8B0 arm (`if (a2) goto LABEL_37`). The charity Set Up's sub 0 hook is run after
// the look, once, and the class-15 install clears the Lot's racket / known bits (0x525710 L587).
GOC_TEST(simrest8_charity_set_up_makes_the_keeper_for_sub_0_only) {
    if (!sr8_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = sr8_gen(5, false);
    EXPECT(r.has_value());
    if (!r) return;
    goc::core::CityGrid& grid = r->grid;
    std::vector<std::size_t> lots;
    for (std::size_t i = 0; i < grid.cells().size() && lots.size() < 3; ++i)
        if (grid.cells()[i].type == 1 && grid.cells()[i].master_col == 0xFFFF) lots.push_back(i);
    EXPECT_EQ(lots.size(), std::size_t{3});
    if (lots.size() < 3) return;
    goc::core::DefaultRng rng;
    rng.seed(7);
    int calls = 0;
    const std::function<void(Cell&)> hook = [&](Cell& kc) {
        ++calls;
        kc.occupied = 1;
        kc.occ_hostility[0] = 33;
    };
    // The look is rolled before the record; a known bit the Lot carried goes with the install.
    grid.cells_mutable()[lots[0]].known_mask = 0x6;
    EXPECT(goc::core::build_charity_order(grid, r->econ, lots[0], 0, rng, nullptr, hook));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(static_cast<int>(grid.cells()[lots[0]].occupied), 1);
    EXPECT_EQ(static_cast<int>(grid.cells()[lots[0]].occ_hostility[0]), 33);
    EXPECT_EQ(static_cast<int>(grid.cells()[lots[0]].known_mask), 0);
    EXPECT(sr8_is_kitchen(grid, grid.cells()[lots[0]]));
    EXPECT(goc::core::build_charity_order(grid, r->econ, lots[1], 1, rng, nullptr, hook));
    EXPECT(goc::core::build_charity_order(grid, r->econ, lots[2], 2, rng, nullptr, hook));
    EXPECT_EQ(calls, 1);   // a church and an orphanage take no record
    EXPECT_EQ(static_cast<int>(grid.cells()[lots[1]].occupied), 0);
    EXPECT_EQ(static_cast<int>(grid.cells()[lots[2]].occupied), 0);
}

// The generated kitchens (the 0x54E450 / 0x54D850 fill passes) carry the record: an occupied tag-15
// keeper, as 0x55E8B0 makes; a pre-v276 city (CityGenParams::generator_pre_v276) made none.
GOC_TEST(simrest8_generated_kitchens_carry_the_keeper_record) {
    if (!sr8_install()) { std::printf("  (skipped: no install)\n"); return; }
    int kitchens = 0, occupied = 0, old_kitchens = 0, old_occupied = 0;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        auto r = sr8_gen(seed, false);
        auto o = sr8_gen(seed, true);
        if (!r || !o) continue;
        for (const Cell& c : r->grid.cells())
            if (sr8_is_kitchen(r->grid, c)) {
                ++kitchens;
                occupied += c.occupied != 0;
            }
        for (const Cell& c : o->grid.cells())
            if (sr8_is_kitchen(o->grid, c)) {
                ++old_kitchens;
                old_occupied += c.occupied != 0;
            }
    }
    std::printf("  %d kitchens (%d with a keeper); pre-v276 %d (%d)\n", kitchens, occupied,
                old_kitchens, old_occupied);
    EXPECT(kitchens > 0);
    EXPECT_EQ(occupied, kitchens);
    EXPECT_EQ(old_occupied, 0);
}

// The migration: a pre-v276 "New City" save regenerates with no kitchen record.
GOC_TEST(simrest8_pre_v276_save_regenerates_without_the_kitchen_keeper) {
    goc::core::SaveGenIdentity gi;
    gi.version = 275;
    EXPECT(goc::core::regen_pre_v276(gi));
    gi.version = 276;
    EXPECT(!goc::core::regen_pre_v276(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v276(gi));
    EXPECT_EQ(goc::core::current_save_version(), 304u);
}

// GOCS v276: the kitchens' record bytes ride a save; the load clears every kitchen's record before it
// applies the saved list, so a kitchen the save holds empty stays empty.
GOC_TEST(simrest8_savestate_v276_kitchen_keeper_round_trip) {
    if (!sr8_install()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<goc::core::CityGenResult> r;
    std::uint32_t seed = 0;
    for (seed = 1; seed <= 8; ++seed) {
        r = sr8_gen(seed, false);
        int k = 0;
        if (r)
            for (const Cell& c : r->grid.cells()) k += sr8_is_kitchen(r->grid, c);
        if (r && k >= 2) break;
        r.reset();
    }
    EXPECT(r.has_value());
    if (!r) return;
    World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::vector<std::size_t> ks;
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (sr8_is_kitchen(*w.grid(), cells[i])) ks.push_back(i);
    EXPECT(ks.size() >= 2);
    if (ks.size() < 2) return;
    cells[ks[0]].occ_hostility[1] = 77;
    cells[ks[0]].occ_fear[2] = 66;
    cells[ks[0]].occ_crime[3] = 55;
    cells[ks[0]].occ_tip_marks = 0x5;
    cells[ks[0]].occ_bribed = 0x2;
    cells[ks[1]].occupied = 0;   // a kitchen whose keeper is gone
    const std::string tmp = goctest::temp_fixture("goc_sr8_v276_kitchen");
    EXPECT(goc::core::save_world_state(w, "New City #" + std::to_string(seed), tmp));
    auto r2 = sr8_gen(seed, false);
    EXPECT(r2.has_value());
    if (!r2) return;
    World w2;
    EXPECT(w2.load_generated(std::move(r2->grid), std::move(r2->econ), std::move(r2->gangs),
                             std::move(r2->entities), r2->victory));
    EXPECT(goc::core::load_world_state(w2, "New City #" + std::to_string(seed), tmp));
    const auto& c2 = w2.grid()->cells();
    EXPECT_EQ(static_cast<int>(c2[ks[0]].occupied), 1);
    EXPECT_EQ(static_cast<int>(c2[ks[0]].occ_hostility[1]), 77);
    EXPECT_EQ(static_cast<int>(c2[ks[0]].occ_fear[2]), 66);
    EXPECT_EQ(static_cast<int>(c2[ks[0]].occ_crime[3]), 55);
    EXPECT_EQ(static_cast<int>(c2[ks[0]].occ_tip_marks), 5);
    EXPECT_EQ(static_cast<int>(c2[ks[0]].occ_bribed), 2);
    EXPECT_EQ(static_cast<int>(c2[ks[1]].occupied), 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x5A40E0 (vt+0x50 of every keeper on the city list +0x27C) drifts the +0x20 channel a quarter of
// the way toward the keeper baseline each week; the kitchen's keeper is on that list too.
GOC_TEST(simrest8_kitchen_keeper_crime_channel_drifts_weekly) {
    if (!sr8_install()) { std::printf("  (skipped: no install)\n"); return; }
    std::optional<goc::core::CityGenResult> r;
    for (std::uint32_t seed = 1; seed <= 8 && !r; ++seed) {
        r = sr8_gen(seed, false);
        int k = 0;
        if (r)
            for (const Cell& c : r->grid.cells()) k += sr8_is_kitchen(r->grid, c);
        if (k == 0) r.reset();
    }
    EXPECT(r.has_value());
    if (!r) return;
    World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::size_t ki = cells.size();
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (sr8_is_kitchen(*w.grid(), cells[i]) && cells[i].occupied) {
            ki = i;
            break;
        }
    EXPECT(ki < cells.size());
    if (ki >= cells.size()) return;
    cells[ki].runner_gang = -1;
    cells[ki].occ_crime[0] = 0;
    const int base = w.keeper_crime_baseline(cells[ki], 0, cells[ki].fine_col / 5u,
                                             cells[ki].fine_row / 5u);
    w.keeper_crime_drift();
    EXPECT_EQ(static_cast<int>(w.grid()->cells()[ki].occ_crime[0]), base / 4);
}
