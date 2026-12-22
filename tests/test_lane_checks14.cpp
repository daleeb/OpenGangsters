// Lane checks14 (1.4): two checks found during 1.4 work.
//  - GOAL-TIMER-CADENCE: retail matches the recode (a goal timer runs down once per person
//    update, i.e. every other sim tick); the pin is the tightened check in
//    test_lane_police2.cpp police2_employ_police_squad_stands_beside_the_lawyer (50 ticks take 25).
//  - JT1-CONSTABLE-BEAT: no day-one beat quota at the load (seed_police_duty).
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;

namespace {

std::optional<goc::core::World> c14_scene(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / name, std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// JT1-CONSTABLE-BEAT: a stock scene's department is the file's (0x450F80 -> vt+0xC 0x44D4F0:
// the squad lists, then the constable pool +0x1B8; no draw). A constable gets street duty only
// from the formers of 0x56D5E0 step 11, whose patrol / beat squads make their man a tag-18 head.
// So at the load every tag-17 man stacked on his station is a pool man: reserve, no order. The
// recode used to roll a 2 + rand(5) "day-one beat" quota per station on the sim stream and send
// that many out on a Patrol.
GOC_TEST(checks14_stock_scene_load_sends_no_pool_constable_on_a_beat) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    for (const char* scene : {"Scene1.dat", "Scene2.dat"}) {
        auto w = c14_scene(scene);
        EXPECT(w.has_value());
        if (!w) continue;
        const auto& all = w->entities().all();
        int stacked = 0, on_beat = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 17) continue;
            const auto dv = w->police_duty_view(i);
            if (dv.station < 0 || dv.authored) continue;   // off-station men: not this rule
            ++stacked;
            const auto* q = w->orders().queue(i);
            if (dv.role != 0 || (q && q->has_current() && q->current()->kind == OrderKind::Patrol))
                ++on_beat;
        }
        std::printf("  %s: %d stacked pool constables, %d on a beat\n", scene, stacked, on_beat);
        EXPECT(stacked > 0);
        EXPECT_EQ(on_beat, 0);
    }
}

// SAVE-LATCHES (GOCS v223): an order that became current since the slot's last exec still owes
// its first-exec work: the squad dispatch (hold_for_squad's clone_to_squad on a generation
// change) and the "about to start" report. A queue's generation is not saved and the load used
// to anchor both latches closed, so a save in that window skipped the clone and the replay drew
// differently from the continuous game (savestate_v17_expansion_window_replays_continuous at 750
// ticks; the base failed at 700 / 800). The save now carries the open latches.
GOC_TEST(checks14_save_keeps_an_orders_open_first_exec_latches) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = c14_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t man = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 28 &&
            all[i].on_map())
            man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    EXPECT_EQ(w->orders().debug_open_latches(man), 0);
    goc::core::Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = all[man].fine_col;
    go.dest_row = static_cast<std::uint16_t>(all[man].fine_row + 2);
    w->orders().assign(man, go);
    const int open = w->orders().debug_open_latches(man);
    EXPECT_EQ(open & 3, 3);   // dispatch and report both owed: no exec has run
    const std::string tmp = goctest::temp_fixture("goc_checks14_latches");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = c14_scene("Scene1.dat");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->orders().debug_open_latches(man), open);
    fs::remove(tmp, ec);
}

// SAVE-TRAM-RUN (GOCS v223): a tram's run (axis, fixed row / column, rail sub) is fixed at its
// first resolve and the save now carries it. The load used to re-resolve it from the cell the
// tram stood on, and a tram on a crossing cell read the other axis (the savestate_v17 replay at
// 700 ticks: four trams on row 137 swapped sub x / y on the first tick).
GOC_TEST(checks14_save_keeps_a_trams_run_across_a_crossing) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto w = c14_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& rail = w->rail();
    const auto* grid = w->grid();
    EXPECT(grid != nullptr);
    if (!grid) return;
    // A tram whose run crosses a median of the other axis: stand it on that crossing cell.
    std::size_t k = 0;
    std::uint32_t idx = 0;
    bool vert = false, found = false;
    int fixed = 0, rl = 0, cc = 0, cr = 0;
    for (; k < rail.tram_count() && !found; ++k) {
        if (!rail.debug_tram_run(k, idx, vert, fixed, rl)) continue;
        const int span = static_cast<int>(vert ? grid->fine_height() : grid->fine_width());
        for (int a = 0; a < span && !found; ++a) {
            const int c = vert ? fixed : a, r = vert ? a : fixed;
            // resolve_tram_run off a median: the row's shape-37 count against the column's
            // shape-38 count; the cell flips the axis when the other line holds more.
            int row_n = 0, col_n = 0;
            for (std::uint32_t b = 0; b < grid->fine_width(); ++b)
                if (const auto* x = grid->at(b, static_cast<std::uint32_t>(r)))
                    if (x->type == 0 && x->shape == 37) ++row_n;
            for (std::uint32_t b = 0; b < grid->fine_height(); ++b)
                if (const auto* x = grid->at(static_cast<std::uint32_t>(c), b))
                    if (x->type == 0 && x->shape == 38) ++col_n;
            const bool flips = vert ? !(col_n > row_n) : (col_n > row_n);
            const auto* own = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            if (own && !(own->type == 0 && (own->shape == 37 || own->shape == 38)) && flips &&
                (row_n > 0 || col_n > 0)) {
                cc = c;
                cr = r;
                found = true;
            }
        }
    }
    EXPECT(found);
    if (!found) return;
    --k;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    ents.all_mutable()[idx].fine_col = static_cast<std::uint16_t>(cc);
    ents.all_mutable()[idx].fine_row = static_cast<std::uint16_t>(cr);
    const std::string tmp = goctest::temp_fixture("goc_checks14_tram");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = c14_scene("Scene1.dat");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    std::uint32_t idx2 = 0;
    bool vert2 = !vert;
    int fixed2 = -1, rl2 = -1;
    EXPECT(w2->rail().debug_tram_run(k, idx2, vert2, fixed2, rl2));
    std::printf("  tram %zu (entity %u) on (%d,%d): vertical %d fixed %d rail %d -> %d %d %d\n", k, idx,
                cc, cr, vert ? 1 : 0, fixed, rl, vert2 ? 1 : 0, fixed2, rl2);
    EXPECT_EQ(idx2, idx);
    EXPECT(vert2 == vert);
    EXPECT_EQ(fixed2, fixed);
    EXPECT_EQ(rl2, rl);
    fs::remove(tmp, ec);
}
