// LASTWEEK pins: and.
// Retail's last-week node (0x437DC0) holds a copy of the WHOLE order (0x4011B3) and its
// person list (the 0x437DC0 a5 list; +0x4654 = its count on the page, 0x4ADB50).
//  - 0x4ADB50 -> 0x6C8710 -> 0x6C8EA0 puts the node's order area (order+0x24) into the map's
//    selection plane: an area order lights its area on Last Week's Orders.
//  - 0x4AF490 kind 7 / 0x12 / 0x13-without-a-target is live only with a non-empty node list;
//    0x4AF560 case 7 re-marks the order's blocks from each listed person's cell / 5.
//  - The Collect report 0x4CDDA0 builds that list (keepers whose shop was not
//    collected, other gangs' men).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/order_results.h"
#include "core/orders/orders.h"
#include "core/sim/save_state.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_map.h"
#include "game/ui/page_space.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::OrderArea;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using goc::game::ui::WidgetList;
using rev3::BookRig;

namespace {

constexpr const char* kSkip = "  (skipped: install or Scene1 absent)\n";

struct Rig {
    BookRig r;
    std::size_t mine = SIZE_MAX;
    explicit Rig(const char* tag) : r(tag) {}
    bool stage() {
        if (!r.load()) return false;
        const std::size_t row = r.roster_row_with_tag(28);
        if (row == SIZE_MAX) return false;
        mine = r.st.roster[row];
        r.st.roster_sel = static_cast<int>(row);
        r.st.left_mode = ui::BookLeft::Gang;
        r.st.right_mode = ui::BookRight::Map;
        r.st.book_open = false;
        r.st.report_tab = 1;
        return true;
    }
    goc::core::Entity& me() { return r.ent(mine); }
    void layout() {
        WidgetList wl;
        r.screen->gang.layout(goc::game::ui::page_space(640, 480), wl);
    }
    bool has(int id) {
        WidgetList wl;
        r.screen->gang.layout(goc::game::ui::page_space(640, 480), wl);
        for (const auto& w : wl.widgets())
            if (w.id == id) return true;
        return false;
    }
    bool press(int id) {
        WidgetList wl;
        r.screen->gang.layout(goc::game::ui::page_space(640, 480), wl);
        for (const auto& w : wl.widgets())
            if (w.id == id) {
                w.on_click();
                return true;
            }
        return false;
    }
    // The newest node of the human gang is the card shown.
    void show_last() {
        r.st.report_idx = 9999;   // report_card clamps to the last record
        r.st.book_open = false;
        r.st.report_tab = 1;
    }
    OrderArea blocks(std::initializer_list<std::pair<int, int>> bs) {
        OrderArea a;
        const auto* g = r.world.grid();
        a.resize(static_cast<std::uint16_t>(g->width()), static_cast<std::uint16_t>(g->height()));
        for (const auto& [x, y] : bs) a.set(x, y);
        return a;
    }
};

}  // namespace

// An area order's last-week entry carries the order's area and lights it; the map does not move (no camera move in 0x4ADB50 / 0x6C8710).
GOC_TEST(pr4lw_area_order_entry_centres_on_its_area) {
    Rig g("pr4lw_area");
    if (!g.stage()) {
        std::printf(kSkip);
        return;
    }
    const auto* grid = g.r.world.grid();
    const int fw = static_cast<int>(grid->fine_width());
    const int fh = static_cast<int>(grid->fine_height());
    const OrderArea a = g.blocks({{10, 10}, {12, 12}});
    auto& ol = g.r.world.orders();
    ol.log_order_result(g.mine, g.me(), OrderKind::Explore, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &a);
    const goc::core::OrderResult& n = ol.result_log().back();
    EXPECT(goc::core::same_order_area(n.area, a));
    EXPECT(n.dest_col == 0xFFFF);
    const auto f = goc::core::order_result_focus(n, fw);
    EXPECT_EQ(f.first, 57);   // the box (10..12) middle block 11 -> its centre cell 5 * 11 + 2
    EXPECT_EQ(f.second, 57);
    const auto cx0 = g.r.st.map_cx, cy0 = g.r.st.map_cy;
    g.show_last();
    g.layout();
    EXPECT(g.r.st.rep_map_key >= 0);
    EXPECT_EQ(g.r.st.rep_hl.size(), static_cast<std::size_t>(fw) * fh);
    const auto lit = [&](int c, int r) {
        return g.r.st.rep_hl.size() == static_cast<std::size_t>(fw) * fh &&
               g.r.st.rep_hl[static_cast<std::size_t>(r) * fw + c] != 0;
    };
    EXPECT(lit(50, 50) && lit(54, 54) && lit(60, 60) && lit(64, 64));   // blocks (10,10), (12,12)
    EXPECT(!lit(55, 55) && !lit(0, 0));                                  // block (11,11) is no part
    EXPECT_EQ(g.r.st.map_cx, cx0);   // retail lights the area; it does not scroll to it
    EXPECT_EQ(g.r.st.map_cy, cy0);
    // (re-pinned by lane choices; 0x437DC0 @0x437E3A-@0x437E5A): the node's key
    // is the order's serial, not the reporter / kind / area: one order's copies (one serial, the
    // same area width) merge into one node; another order is a new node.
    const std::size_t n0 = ol.result_log().size();
    ol.log_order_result(g.mine, g.me(), OrderKind::Explore, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &a, 501);
    EXPECT_EQ(ol.result_log().size(), n0 + 1);
    ol.log_order_result(g.mine, g.me(), OrderKind::Explore, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &a, 501);
    EXPECT_EQ(ol.result_log().size(), n0 + 1);
    const OrderArea b = g.blocks({{20, 20}});
    ol.log_order_result(g.mine, g.me(), OrderKind::Explore, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &b, 502);
    EXPECT_EQ(ol.result_log().size(), n0 + 2);
    // A cell order lights its own cell (the map stays put).
    ol.log_order_result(g.mine, g.me(), OrderKind::BombBusiness, 50, 51, goc::core::kResultFailed);
    g.show_last();
    g.layout();
    EXPECT(g.r.st.rep_hl.size() == static_cast<std::size_t>(fw) * fh &&
           g.r.st.rep_hl[static_cast<std::size_t>(51) * fw + 50] != 0);
    EXPECT_EQ(g.r.st.map_cx, cx0);
    // Closing the tab drops the plane.
    g.r.st.report_tab = -1;
    g.layout();
    EXPECT(g.r.st.rep_hl.empty());
}

namespace {

// A block holding a keeper's shop (type 3 / 9, occupied, no gang runs it) whose Collect report
// lists nothing once every shop of the block counts as collected (order_flags bit 0).
struct CollectBlock {
    int bx = -1, by = -1;
    std::uint16_t col = 0, row = 0;   // the keeper's master cell
    bool ok() const { return bx >= 0; }
};

CollectBlock find_collect_block(Rig& g, OrderArea& area) {
    CollectBlock out;
    auto* grid = const_cast<goc::core::CityGrid*>(g.r.world.grid());
    const int gang = g.me().gang;
    for (int by = 0; by < static_cast<int>(grid->height()) && !out.ok(); ++by)
        for (int bx = 0; bx < static_cast<int>(grid->width()) && !out.ok(); ++bx) {
            area = g.blocks({{bx, by}});
            // Every shop of the block collected: the report lists none (a rival's men would).
            std::vector<std::pair<goc::core::Cell*, std::uint16_t>> saved;
            std::uint16_t kc = 0, kr = 0;
            bool keeper = false;
            for (int y = by * 5; y < by * 5 + 5; ++y)
                for (int x = bx * 5; x < bx * 5 + 5; ++x) {
                    auto* c = grid->at_mutable(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
                    if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
                    if (c->type != 3 && c->type != 9) continue;
                    saved.emplace_back(c, c->order_flags);
                    c->order_flags = 1;
                    if (c->occupied && c->runner_gang < 0 && !keeper) {
                        keeper = true;
                        kc = c->fine_col;
                        kr = c->fine_row;
                    }
                }
            const bool quiet = g.r.world.orders().collect_report_cells(gang, area).empty();
            for (auto& [c, fl] : saved) c->order_flags = fl;
            if (keeper && quiet) {
                out.bx = bx;
                out.by = by;
                out.col = kc;
                out.row = kr;
            }
        }
    return out;
}

}  // namespace

// Collect's Retry (0x4AF490 kind 7): live only with a person list; Retry re-issues the order
// over the listed shops' blocks (0x4AF560 case 7).
GOC_TEST(pr4lw_collect_retry_follows_the_person_list) {
    Rig g("pr4lw_collect");
    if (!g.stage()) {
        std::printf(kSkip);
        return;
    }
    OrderArea area;
    const CollectBlock cb = find_collect_block(g, area);
    EXPECT(cb.ok());
    if (!cb.ok()) return;
    auto* grid = const_cast<goc::core::CityGrid*>(g.r.world.grid());
    auto& ol = g.r.world.orders();
    const int fw = static_cast<int>(grid->fine_width());
    const int fh = static_cast<int>(grid->fine_height());
    auto* shop = grid->at_mutable(cb.col, cb.row);
    // 1. The shop was collected: nothing listed, a failed Collect has nothing to retry.
    for (int y = cb.by * 5; y < cb.by * 5 + 5; ++y)
        for (int x = cb.bx * 5; x < cb.bx * 5 + 5; ++x) {
            auto* c = grid->at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (c && c->master_col == 0xFFFF && c->master_row == 0xFFFF &&
                (c->type == 3 || c->type == 9))
                c->order_flags = 1;
        }
    ol.log_order_result(g.mine, g.me(), OrderKind::CollectProtection, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &area);
    EXPECT(ol.result_log().back().list_cells.empty());
    g.show_last();
    EXPECT(!g.has(book::kRepRetryId));
    // A completed order never retries (0x4AF490 L24).
    // 2. The shop refused (flags & 0xA): listed, Retry live.
    shop->order_flags = 2;
    OrderArea area2 = g.blocks({{cb.bx, cb.by}});
    ol.log_order_result(g.mine, g.me(), OrderKind::CollectProtection, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &area2);
    // Same key as node 1 (same reporter, kind, dest, area): the list is appended to it.
    EXPECT(ol.result_log().back().list_cells.size() == 1);
    EXPECT(ol.result_log().back().list_cells[0] ==
           std::make_pair(static_cast<std::uint16_t>(cb.col), static_cast<std::uint16_t>(cb.row)));
    g.show_last();
    EXPECT(g.has(book::kRepRetryId));
    // 3. Retry re-issues the same order: Collect, over the listed shop's block, staged.
    EXPECT(g.press(book::kRepRetryId));
    EXPECT(g.r.st.book_open);
    EXPECT_EQ(g.r.st.report_tab, -1);
    EXPECT_EQ(g.r.st.order_pending, static_cast<int>(OrderKind::CollectProtection));
    EXPECT(g.r.st.target_staged);
    EXPECT_EQ(g.r.st.area_sel_kind, static_cast<int>(OrderKind::CollectProtection));
    EXPECT_EQ(g.r.st.area_sel.size(), static_cast<std::size_t>(fw) * fh);
    std::size_t lit = 0;
    bool in_block = true;
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < fw; ++x)
            if (g.r.st.area_sel.size() > static_cast<std::size_t>(y) * fw + x &&
                g.r.st.area_sel[static_cast<std::size_t>(y) * fw + x]) {
                ++lit;
                if (x / 5 != cb.bx || y / 5 != cb.by) in_block = false;
            }
    EXPECT_EQ(lit, static_cast<std::size_t>(25));
    EXPECT(in_block);
    // 4. A node of an old save (no list) stays grey, as before the lane.
    g.r.st.book_open = false;
    ol.log_order_result(g.mine, g.me(), OrderKind::CollectProtection, 7, 8,
                        goc::core::kResultFailed);
    g.show_last();
    EXPECT(!g.has(book::kRepRetryId));
}

// GOCS v192: the node's area and list cells round-trip; a pre-v192 save loads them empty.
GOC_TEST(pr4lw_v192_round_trip_and_old_save_empty) {
    Rig g("pr4lw_save");
    if (!g.stage()) {
        std::printf(kSkip);
        return;
    }
    const OrderArea a = g.blocks({{14, 9}, {15, 9}});
    auto& ol = g.r.world.orders();
    ol.log_order_result(g.mine, g.me(), OrderKind::Explore, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &a);
    // A Collect node with a list: stage the refused shop as above.
    OrderArea area;
    const CollectBlock cb = find_collect_block(g, area);
    EXPECT(cb.ok());
    if (!cb.ok()) return;
    auto* grid = const_cast<goc::core::CityGrid*>(g.r.world.grid());
    grid->at_mutable(cb.col, cb.row)->order_flags = 2;
    ol.log_order_result(g.mine, g.me(), OrderKind::CollectProtection, 0xFFFF, 0xFFFF,
                        goc::core::kResultFailed, {}, 0, &area);
    const auto want_log = ol.result_log();
    EXPECT(!want_log.back().list_cells.empty() && !want_log.front().area.empty());
    const std::string path = goctest::temp_fixture("goc_savestate_v192_pr4lw");
    EXPECT(goc::core::save_world_state(g.r.world, "Scene1", path));
    EXPECT(goc::core::current_save_version() >= 192u);
    {
        Rig g2("pr4lw_save2");
        EXPECT(g2.r.load());
        EXPECT(goc::core::load_world_state(g2.r.world, "Scene1", path));
        const auto& got = g2.r.world.orders().result_log();
        EXPECT_EQ(got.size(), want_log.size());
        for (std::size_t i = 0; i < got.size() && i < want_log.size(); ++i) {
            EXPECT(goc::core::same_order_area(got[i].area, want_log[i].area));
            EXPECT(got[i].list_cells == want_log[i].list_cells);
            EXPECT(got[i].kind == want_log[i].kind);
        }
    }
    // Pre-v192: the tail cut off and the stamp lowered to v190: nodes load with both empty.
    std::size_t img = 0, e190 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(g.r.world, &img))
        if (name == "v190") e190 = end;
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(e190 > 0 && img > e190 && b.size() >= img - e190);
    if (e190 == 0 || img <= e190 || b.size() < img - e190) return;
    b.resize(b.size() - (img - e190));
    EXPECT(goctest::downgrade_gocs_image(b, 190));
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    {
        Rig g3("pr4lw_save3");
        EXPECT(g3.stage());
        EXPECT(goc::core::load_world_state(g3.r.world, "Scene1", path));
        const auto& got = g3.r.world.orders().result_log();
        EXPECT_EQ(got.size(), want_log.size());
        for (const auto& n : got) {
            EXPECT(n.area.empty());
            EXPECT(n.list_cells.empty());
        }
        // The Collect node's Retry is grey, exactly as it was.
        g3.show_last();
        EXPECT(!g3.has(book::kRepRetryId));
    }
    std::filesystem::remove(path);
}

GOC_TEST(pr4lw_distinct_orders_stay_reachable_after_reload_and_a_shorter_list) {
    Rig g("pr4lw_cards");
    if (!g.stage()) { std::printf(kSkip); return; }
    auto& os = g.r.world.orders();
    os.clear_result_log();
    auto a = g.blocks({{5, 6}});
    auto b = g.blocks({{8, 9}});
    const auto report = [&](std::uint16_t serial, const OrderArea& area) {
        os.log_order_result(g.mine, g.me(), OrderKind::Explore, 0xFFFF, 0xFFFF,
                            goc::core::kResultCompleted, {}, 0, &area, serial);
    };
    report(51, a);
    report(51, b);
    report(52, a);
    report(53, a);
    EXPECT_EQ(os.result_log().size(), 3u);
    const auto path = goctest::temp_fixture("pr4lw_card_sequence");
    EXPECT(goc::core::save_world_state(g.r.world, "Scene1", path));
    Rig restored("pr4lw_cards_reload");
    EXPECT(restored.stage());
    EXPECT(goc::core::load_world_state(restored.r.world, "Scene1", path));
    const auto& log = restored.r.world.orders().result_log();
    EXPECT_EQ(log.size(), 3u);
    if (log.size() != 3) return;
    EXPECT(log[0].area.test(5, 6) && log[0].area.test(8, 9));
    EXPECT(!log[1].area.test(8, 9));
    // A previous longer list left the cursor beyond the visible last card.
    restored.r.st.report_idx = 7;
    for (int i = 2; i >= 0; --i) {
        restored.layout();
        EXPECT_EQ(restored.r.st.rep_map_key, i);
        EXPECT_EQ(log[static_cast<std::size_t>(i)].serial, 51 + i);
        EXPECT_EQ(restored.has(book::kRepNextId), i < 2);
        EXPECT_EQ(restored.press(book::kRepPrevId), i > 0);
    }
    EXPECT(restored.press(book::kRepNextId));
    restored.layout();
    EXPECT_EQ(restored.r.st.rep_map_key, 1);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
