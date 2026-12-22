// Lane uirest round 2 (stage 1): the census's racket words and totals (0x669390), the
// legend's counts and row filter (0x543630), the strip rule (0x544700), GOCS v214.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/legend_windows.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

std::unique_ptr<goc::core::World> legend_scene1() {
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) return nullptr;
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes dec = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    auto w = std::make_unique<goc::core::World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

goc::core::CityGrid& legend_grid(goc::core::World& w) {
    return const_cast<goc::core::CityGrid&>(*w.grid());
}

// The first legal business master with no racket.
goc::core::Cell* legend_free_shop(goc::core::World& w) {
    for (goc::core::Cell& c : legend_grid(w).cells_mutable())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.racket_gang < 0 && c.runner_gang < 0 && c.runner_entity == 0)
            return &c;
    return nullptr;
}

}  // namespace

// 0x544700: run == 0 disables Owned (a lit Owned falls back to All and recounts), a
// non-zero run re-enables it; the same for Protected on prot; a lit face whose total moved recounts.
GOC_TEST(uirest_legend_strip_rule_0x544700) {
    using goc::game::ui::LegendStrip;
    using goc::game::ui::legend_strip_step;
    LegendStrip s;
    // 0x543630 stores the totals at every count: the strip's `seen` words are those.
    s.seen_run = 3;
    s.seen_prot = 2;
    EXPECT(!legend_strip_step(s, 3, 2));
    EXPECT(s.all == 1 && s.owned == 0 && s.prot == 0);
    // The gang runs nothing and protects nothing: both faces disabled, no recount once the totals
    // are counted (All is lit, and a lit All recounts when a total moved: 0x544700).
    EXPECT(legend_strip_step(s, 0, 0));
    s.seen_run = 0;
    s.seen_prot = 0;
    EXPECT(!legend_strip_step(s, 0, 0));
    EXPECT(s.owned == 2 && s.prot == 2);
    // Back: re-enabled (All lit, the totals moved: a recount).
    EXPECT(legend_strip_step(s, 1, 1));
    s.seen_run = 1;
    s.seen_prot = 1;
    EXPECT(s.owned == 0 && s.prot == 0);
    // Owned lit, its total moved since the count: recount.
    s.all = 0;
    s.owned = 1;
    s.seen_run = 1;
    EXPECT(!legend_strip_step(s, 1, 1));
    EXPECT(legend_strip_step(s, 2, 1));
    // Owned lit and the run total drops to 0: All lit again, Owned disabled, recount.
    s.seen_run = 2;
    EXPECT(legend_strip_step(s, 0, 1));
    EXPECT(s.all == 1 && s.owned == 2);
    // Protected lit and prot drops to 0: the same.
    s.prot = 1;
    s.seen_prot = 1;
    EXPECT(legend_strip_step(s, 1, 0));
    EXPECT(s.all == 1 && s.prot == 2);
}

// 0x669390: a master cell whose racket (vt+0xB0) is gang g's adds one to its record's racket word
// (+0x78 + 2g) and to the racket total; its occupier gang to the run total. The legend counts
// (0x543630) read them: All = racket, Owned = run, Protected = racket - run, and the row filter.
GOC_TEST(uirest_census_racket_words_and_legend_counts) {
    auto w = legend_scene1();
    if (!w) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    goc::core::Cell* shop = legend_free_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    const int kind = shop->biz_kind;
    w->debug_run_ownership_census();
    const auto* econ = w->econ_state();
    EXPECT(econ != nullptr);
    if (!econ) return;
    const int before = econ->records[static_cast<std::size_t>(kind)].racket_per_gang[2];
    const int tot_before = w->census_racket_total(2);
    const int run_before = w->census_run_total(2);
    shop->racket_gang = 2;
    w->debug_run_ownership_census();
    EXPECT_EQ(static_cast<int>(econ->records[static_cast<std::size_t>(kind)].racket_per_gang[2]),
              before + 1);
    EXPECT_EQ(w->census_racket_total(2), tot_before + 1);
    EXPECT_EQ(w->census_run_total(2), run_before);
    // Run by gang 2 too: the run total follows (and the run word +0x70, the existing census).
    shop->runner_gang = 2;
    w->debug_run_ownership_census();
    EXPECT_EQ(w->census_run_total(2), run_before + 1);
    const auto& rec = econ->records[static_cast<std::size_t>(kind)];
    const auto all = w->legend_counts(2, 0, 0);
    const auto own = w->legend_counts(2, 1, 0);
    const auto prot = w->legend_counts(2, 2, 0);
    EXPECT_EQ(all[static_cast<std::size_t>(kind)], static_cast<int>(rec.racket_per_gang[2]));
    EXPECT_EQ(own[static_cast<std::size_t>(kind)], static_cast<int>(rec.owned_per_gang[2]));
    EXPECT_EQ(prot[static_cast<std::size_t>(kind)],
              static_cast<int>(rec.racket_per_gang[2]) - static_cast<int>(rec.owned_per_gang[2]));
    EXPECT(w->legend_row_listed(kind, 2, 0));
    EXPECT(w->legend_row_listed(kind, 2, 1));
    EXPECT_EQ(w->legend_row_listed(kind, 2, 2), prot[static_cast<std::size_t>(kind)] > 0);
    // Gang 0xFF: every row; legal counts NumberPresent >> 6; the Empty Land row is the type-1 cells
    // plus the type-2 cells the local gang does not know.
    const auto any = w->legend_counts(0xFF, 0, 0);
    EXPECT(w->legend_row_listed(kind, 0xFF, 1));
    EXPECT_EQ(any[static_cast<std::size_t>(kind)], rec.number_present >> 6);
    int lots = 0;
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.type == 1 || (c.type == 2 && !c.known_to(0))) ++lots;
    EXPECT_EQ(any[static_cast<std::size_t>(econ->empty_land_index())], lots);
    EXPECT_EQ(any.size(), econ->records.size() + econ->illegal_records.size());
}

// GOCS v214: the racket words and both totals round-trip.
GOC_TEST(uirest_v214_racket_census_round_trip) {
    auto w = legend_scene1();
    if (!w) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    goc::core::Cell* shop = legend_free_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    const int kind = shop->biz_kind;
    shop->racket_gang = 1;
    w->debug_run_ownership_census();
    const int word = w->econ_state()->records[static_cast<std::size_t>(kind)].racket_per_gang[1];
    const int tot = w->census_racket_total(1);
    const int run = w->census_run_total(3);
    EXPECT(word > 0 && tot > 0);
    const std::string path = goctest::temp_fixture("uirest_v214");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = legend_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(static_cast<int>(
                  w2->econ_state()->records[static_cast<std::size_t>(kind)].racket_per_gang[1]),
              word);
    EXPECT_EQ(w2->census_racket_total(1), tot);
    EXPECT_EQ(w2->census_run_total(3), run);
    fs::remove(path);
}
