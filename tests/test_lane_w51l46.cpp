// L46 (book UI, 2026-12-04)... Each pin names the
// retail address it reads.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "game/cell_info.h"
#include "core/sim/save_state.h"
#include "game/spr_font.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/graph_surface.h"
#include "game/ui/book/graphs_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::assets::Rgba;
using rev3::BookRig;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

// The Clipboard open on the gang / map spread (Scene1), 640 page space.
bool open_clip(BookRig& r) {
    if (!r.load()) return false;
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    book::clipboard_open(r.bx());
    return r.st.cb.open;
}

}  // namespace

// 0x5FAAF0 the press places the caret at the first column whose start x
// is at or past the press; the next key inserts there (0x5FB110).
GOC_TEST(w51_289_clip_press_places_caret_at_column) {
    BookRig r("w51_289a");
    if (!open_clip(r)) { std::printf(kSkip); return; }
    const ui::PageSpace ps = ui::page_space(640, 480);
    book::clipboard_type(r.bx(), "abcdef", false);
    EXPECT(r.st.cb.search == "abcdef");
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(6));
    const goc::game::SprFont* f = &*r.assets.ui_font;
    const float x3 = static_cast<float>(f->text_width(std::string("abc"), ps.ts));
    book::clipboard_search_press(r.bx(), f, x3 + 1.0f, ps.ts, false);
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(4));   // first column at or past x3 + 1
    book::clipboard_search_press(r.bx(), f, x3, ps.ts, false);
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(3));
    book::clipboard_type(r.bx(), "X", false);
    EXPECT(r.st.cb.search == "abcXdef");
    book::clipboard_search_press(r.bx(), f, 5000.0f, ps.ts, false);   // past the box
    EXPECT_EQ(r.st.cb.caret, r.st.cb.search.size());
}

// 0x5FAAF0 0x5FB280 / 0x5FB400.
GOC_TEST(w51_289_clip_caret_keys_and_delete) {
    BookRig r("w51_289b");
    if (!open_clip(r)) { std::printf(kSkip); return; }
    book::clipboard_type(r.bx(), "abc", false);
    book::clipboard_key(r.bx(), book::EditKey::Home, false);
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(0));
    book::clipboard_backspace(r.bx());   // nothing at column 0
    EXPECT(r.st.cb.search == "abc");
    book::clipboard_key(r.bx(), book::EditKey::Right, false);
    book::clipboard_key(r.bx(), book::EditKey::Delete, false);   // removes 'b'
    EXPECT(r.st.cb.search == "ac");
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(1));
    book::clipboard_key(r.bx(), book::EditKey::End, false);
    book::clipboard_key(r.bx(), book::EditKey::Right, false);   // stops at the length
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(2));
    book::clipboard_key(r.bx(), book::EditKey::Delete, false);   // nothing at the end
    EXPECT(r.st.cb.search == "ac");
    book::clipboard_key(r.bx(), book::EditKey::Left, false);
    EXPECT_EQ(r.st.cb.caret, static_cast<std::size_t>(1));
}

// The press takes the keyboard from the team line (0x62EDC0); the blink starts
// hidden for 500 ms of the book clock and any key shows it (0x5FA5A0, 0x5FAAF0).
GOC_TEST(w51_289_clip_press_takes_keyboard_and_blink) {
    BookRig r("w51_289c");
    if (!open_clip(r)) { std::printf(kSkip); return; }
    EXPECT(!r.st.cb.caret_on);
    EXPECT_EQ(r.st.cb.blink_ms, r.st.clock_ms + 500u);
    r.st.clock_ms += 200;
    book::clipboard_type(r.bx(), "a", false);
    EXPECT(r.st.cb.caret_on);
    EXPECT_EQ(r.st.cb.blink_ms, r.st.clock_ms + 500u);
    book::clipboard_return(r.bx());
    r.st.team_focus = true;
    const ui::PageSpace ps = ui::page_space(640, 480);
    EXPECT(rev3::press(r.screen->gang, ps, book::kClipSearchId));
    EXPECT(!r.st.team_focus && r.st.cb.focus);
    EXPECT(r.st.cb.search_held);   // +148 latched at 9 while the button is down
}

// Message 9 (the search) runs per key, inserted or not (0x5FAAF0).
GOC_TEST(w51_289_clip_text_draws_at_window_top_640) {
    BookRig r("w51_289d");
    if (!open_clip(r)) { std::printf(kSkip); return; }
    book::clipboard_type(r.bx(), "Wi", false);
    r.st.cb.focus = false;   // no caret in the compare
    const ui::PageSpace ps = ui::page_space(640, 480);
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(640u * 480u, Rgba{9, 9, 9, 255});
    const book::BookPaint p{fb, ps, r.assets};
    book::clipboard_draw(r.bx(), p, 0, 0);
    const int bx0 = book::clipboard_search_x(ps);
    goc::present::Framebuffer ref;
    ref.w = 180;
    ref.h = 15;
    ref.px.assign(180u * 15u, (*r.assets.pal)[245]);
    r.assets.ui_font->draw(ref, 0, 0, "Wi", (*r.assets.pal)[87], ps.ts);
    int bad = 0;
    for (int y = 0; y < 15; ++y)
        for (int x = 0; x < 180; ++x) {
            const Rgba a = fb.px[static_cast<std::size_t>(271 + y) * 640u + static_cast<std::size_t>(bx0 + x)];
            const Rgba b = ref.px[static_cast<std::size_t>(y) * 180u + static_cast<std::size_t>(x)];
            if (a.r != b.r || a.g != b.g || a.b != b.b) ++bad;
        }
    EXPECT_EQ(bad, 0);
}

// 0x50F3C0 - a person in a building recentres on the cell's top-left corner (Rooftop
// 96*x, City Plan 480*(x/5)) when the map is up; a street cell paints and moves nothing.
GOC_TEST(w51_290_clip_person_row_recentres_on_cell_corner) {
    BookRig r("w51_290a");
    if (!open_clip(r)) { std::printf(kSkip); return; }
    const auto& all = r.world.entities().all();
    std::size_t pick = SIZE_MAX, street = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (!e.on_map() || (e.raw_tag >= 26 && e.raw_tag <= 31)) continue;
        const auto* c = r.world.grid()->at(static_cast<std::uint32_t>(e.fine_col),
                                           static_cast<std::uint32_t>(e.fine_row));
        if (!c) continue;
        if (pick == SIZE_MAX && c->kind_code >= 1 && c->kind_code <= 10) pick = i;
        if (street == SIZE_MAX && (c->kind_code < 1 || c->kind_code > 10)) street = i;
    }
    if (pick == SIZE_MAX || street == SIZE_MAX) { std::printf("  (no people found - skip)\n"); return; }
    const ui::PageSpace ps = ui::page_space(640, 480);
    const auto run = [&](std::size_t who) {
        book::ClipRow row;
        row.ent = who;
        row.text = "x";
        r.st.cb.rows = {row};
        r.st.cb.scroll = 0;
        r.st.cb.highlight.clear();
        EXPECT(rev3::press(r.screen->gang, ps, book::kClipRowId0));
    };
    r.st.map_zoom = ui::kBookMapRoofLevel;
    r.st.map_cx = 1234.0f;
    r.st.map_cy = 4321.0f;
    run(pick);
    const auto& e = all[pick];
    EXPECT_EQ(r.st.map_cx, 96.0f * static_cast<float>(e.fine_col));
    EXPECT_EQ(r.st.map_cy, 96.0f * static_cast<float>(e.fine_row));
    EXPECT(!r.st.cb.highlight.empty());
    r.st.map_zoom = ui::kBookMapPlanLevel;
    run(pick);
    EXPECT_EQ(r.st.map_cx, 480.0f * static_cast<float>(e.fine_col / 5));
    EXPECT_EQ(r.st.map_cy, 480.0f * static_cast<float>(e.fine_row / 5));
    // A person on a street cell: nothing painted, centre unchanged.
    r.st.map_cx = 1234.0f;
    r.st.map_cy = 4321.0f;
    run(street);
    EXPECT_EQ(r.st.map_cx, 1234.0f);
    EXPECT_EQ(r.st.map_cy, 4321.0f);
    EXPECT(r.st.cb.highlight.empty());
    // No map child up: no recentre.
    r.st.right_mode = ui::BookRight::Ledger;
    r.st.left_mode = ui::BookLeft::Gang;
    run(pick);
    EXPECT_EQ(r.st.map_cx, 1234.0f);
}

// 0x6C7390 - every card asks for its person's portrait; the nickname line prints
// "`'" for an empty nickname (always printed).
GOC_TEST(w51_291_most_wanted_portrait_hook_and_nick_quotes) {
    BookRig r("w51_291");
    if (!r.load()) { std::printf(kSkip); return; }
    auto& all = r.world.entities_mutable().all_mutable();
    std::size_t n = 0;
    for (auto& e : all)
        if (e.raw_tag == 31 && n < 3) { e.suspicion = 50; ++n; }
    r.world.rebuild_top_six();
    const auto rows = r.screen->court.most_wanted();
    if (rows.empty()) { std::printf("  (no suspects - skip)\n"); return; }
    std::vector<std::size_t> asked;
    r.screen->court.set_portrait([&](std::size_t e) -> const goc::assets::Sprite* {
        asked.push_back(e);
        return nullptr;
    });
    const ui::PageSpace ps = ui::page_space(640, 480);
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(640u * 480u, Rgba{0, 0, 0, 255});
    const book::BookPaint p{fb, ps, r.assets};
    r.st.law_report = book::kLawRepMostWanted;
    r.screen->court.draw(p);
    EXPECT(asked == rows);
    bool nick_ink = false;
    for (int y = 73; y < 87 && !nick_ink; ++y)
        for (int x = 460; x < 500; ++x)
            if (fb.px[static_cast<std::size_t>(y) * 640u + static_cast<std::size_t>(x)].r != 0) {
                nick_ink = true;
                break;
            }
    EXPECT(nick_ink);
}

// 0x43FE60's step table and (v << 7) / step normalisation.
GOC_TEST(w51_295_scale_step_table) {
    std::vector<std::array<int, 8>> rows(1), norm;
    rows[0] = {237, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(book::graph_scale(rows, 1, 21, 0, norm), 20);   // ceil(237 / 21) = 12 -> 20
    rows[0] = {10, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(book::graph_scale(rows, 1, 21, 5, norm), 5);    // Suspicion: the table starts at 5
    rows[0] = {0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(book::graph_scale(rows, 1, 21, 0, norm), 1);    // range 0 -> 1
    rows[0] = {100, -50, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(book::graph_scale(rows, 2, 21, 0, norm), 10);   // range 150 -> ceil 8 -> 10
    EXPECT_EQ(norm[0][0], 1280);
    EXPECT_EQ(norm[0][1], -640);
}

// 0x43E730's geometry from the TooltipFont, the y labels, the week labels, the
// rotated title and the 3-px line.
GOC_TEST(w51_295_surface_geometry_labels_title_and_line) {
    BookRig r("w51_295");
    if (!r.assets_ok || !r.assets.tip_font) { std::printf(kSkip); return; }
    const goc::game::SprFont& f = *r.assets.tip_font;
    book::GraphInput in;
    in.font = &f;
    in.series = 1;
    in.week = 3;
    in.count = 2;
    in.rows[3] = {0, 237, 0, 0, 0, 0, 0, 0};
    in.colour = {188, 8, 227, 209, 188};
    book::GraphSurface s = book::render_graph_surface(in);
    const int fh = f.line_height(1);
    EXPECT_EQ(s.x0, f.measure_6a31e0("9999") + fh + 4);
    EXPECT_EQ(s.pw, 480 - s.x0 - 1);
    EXPECT_EQ(s.ph, 266 - fh - (2 * fh + 4) - 1);
    EXPECT_EQ(s.tick, s.ph / 21);
    EXPECT_EQ(s.col, s.pw >> 3);
    EXPECT_EQ(s.step, 20);
    EXPECT_EQ(s.y_labels.size(), static_cast<std::size_t>(21));
    EXPECT(s.y_labels.front() == "0" && s.y_labels.back() == "400");
    EXPECT(s.week_labels.front() == "1" && s.week_labels.back() == "8");
    // The y axis column x0 is index 1 down to ph + 1; the x axis row ph + 1.
    EXPECT_EQ(static_cast<int>(s.px[static_cast<std::size_t>(5) * 480u + static_cast<std::size_t>(s.x0)]), 1);
    EXPECT_EQ(static_cast<int>(s.px[static_cast<std::size_t>(s.ph + 1) * 480u + static_cast<std::size_t>(s.x0 + 2 * s.col + 3)]), 1);
    // The title is rotated into columns 0 .. fh - 1 and reads bottom to top.
    int top = 9999, bot = -1;
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < fh; ++x)
            if (s.px[static_cast<std::size_t>(y) * 480u + static_cast<std::size_t>(x)]) {
                top = std::min(top, y);
                bot = std::max(bot, y);
            }
    const int tw = f.measure_6a31e0("Assets ($)");
    EXPECT(top >= (s.ph - tw) >> 1 && bot < ((s.ph - tw) >> 1) + tw);
    // Slot 3's line starts at column x0 + 1 on the baseline ph + 1 and climbs.
    EXPECT_EQ(static_cast<int>(s.px[static_cast<std::size_t>(s.ph + 1) * 480u + static_cast<std::size_t>(s.x0 + 1)]), 209);
    EXPECT_EQ(static_cast<int>(s.px[static_cast<std::size_t>(s.ph - 1) * 480u + static_cast<std::size_t>(s.x0 + 1)]), 209);
    // week 12 labels 5 .. 12; Power caps its labels at 100 (11 of them at step 10).
    in.week = 12;
    in.series = 0;
    in.rows[3] = {0, 100, 0, 0, 0, 0, 0, 0};
    s = book::render_graph_surface(in);
    EXPECT(s.week_labels.front() == "5" && s.week_labels.back() == "12");
    EXPECT_EQ(s.step, 5);
    EXPECT(s.y_labels.size() == 21 || s.y_labels.back() == "100");
    // 5K / 0.6M label forms.
    in.series = 1;
    in.rows[3] = {0, 100000, 0, 0, 0, 0, 0, 0};
    s = book::render_graph_surface(in);
    EXPECT_EQ(s.step, 5000);
    EXPECT(s.y_labels[1] == "5K");
    in.rows[3] = {0, 4000000, 0, 0, 0, 0, 0, 0};
    s = book::render_graph_surface(in);
    EXPECT_EQ(s.step, 200000);
    EXPECT(s.y_labels[3] == "0.6M");
}

// Fewer than two samples kill the Line icon's hit (0x440390 L250).
GOC_TEST(w51_295_line_icon_dead_below_two_samples) {
    BookRig r("w51_295b");
    if (!r.load()) { std::printf(kSkip); return; }
    std::size_t n = 0;
    for (const auto& h : r.world.history())
        if (!h.gang_power.empty()) ++n;
    if (n >= 2) { std::printf("  (history already has samples - skip)\n"); return; }
    const ui::PageSpace ps = ui::page_space(640, 480);
    ui::WidgetList wl;
    r.screen->graphs.layout(ps, wl);
    EXPECT(rev3::find_widget(wl, book::kGraphIconId0 + 7) == nullptr);
    EXPECT(rev3::find_widget(wl, book::kGraphIconId0 + 8) != nullptr);
}

// 0x704E30 prints the stored briefing as is, "XXX" included.
GOC_TEST(w51_297_briefing_verbatim) {
    BookRig r("w51_297");
    if (!r.load()) { std::printf(kSkip); return; }
    const std::string text = "Objective: Kill all your opponents, or be the first Gang Leader to control XXX blocks.";
    r.world.set_description(text);
    EXPECT(r.screen->objectives.briefing() == text);
    auto v = r.world.victory();
    v.target_blocks = 40;
    r.world.set_victory(v);
    EXPECT(r.screen->objectives.briefing() == text);
}

// 0x74EDA0 - tab k is the command of the gang whose colour is k; a dead command greys
// the tab (+17104 + k = 2, 0x62ACA0 answers 11: no switch); 713 is live on the people tray only.
GOC_TEST(w51_292_dead_command_tab_has_no_widget_and_713_follows_the_tray) {
    BookRig r("w51_292");
    if (!r.load()) { std::printf(kSkip); return; }
    const ui::PageSpace ps = ui::page_space(640, 480);
    const auto& gangs = r.world.gangs();
    ui::WidgetList wl;
    r.screen->diplomacy.layout(ps, wl);
    int victim = -1;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        const int tab = gangs[g].colour_index & 3;
        EXPECT(rev3::find_widget(wl, book::kDiploTabId0 + tab) != nullptr);
        if (victim < 0 && r.world.designated_boss_index1(g) != 0) victim = static_cast<int>(g);
    }
    // 713 on the people tray.
    r.st.dip_tray = 0;
    wl = ui::WidgetList{};
    r.screen->diplomacy.layout(ps, wl);
    EXPECT(rev3::find_widget(wl, book::kDiploTabId0 + 4) != nullptr);
    r.st.dip_tray = 1;
    wl = ui::WidgetList{};
    r.screen->diplomacy.layout(ps, wl);
    EXPECT(rev3::find_widget(wl, book::kDiploTabId0 + 4) == nullptr);
    r.st.dip_tray = 0;
    if (victim < 0) return;
    const std::uint32_t b1 = r.world.designated_boss_index1(static_cast<std::size_t>(victim));
    auto& boss = r.ent(b1 - 1);
    boss.alive = false;
    boss.burning = false;
    wl = ui::WidgetList{};
    r.screen->diplomacy.layout(ps, wl);
    EXPECT(rev3::find_widget(wl, book::kDiploTabId0 + (gangs[static_cast<std::size_t>(victim)].colour_index & 3)) == nullptr);
    // 0x74EDA0 L64: a falling command (state 1) still has a tab.
    boss.falling = true;
    wl = ui::WidgetList{};
    r.screen->diplomacy.layout(ps, wl);
    EXPECT(rev3::find_widget(wl, book::kDiploTabId0 + (gangs[static_cast<std::size_t>(victim)].colour_index & 3)) != nullptr);
    boss.falling = false;
    // A burning command (life state 4) stays live.
    boss.burning = true;
    wl = ui::WidgetList{};
    r.screen->diplomacy.layout(ps, wl);
    EXPECT(rev3::find_widget(wl, book::kDiploTabId0 + (gangs[static_cast<std::size_t>(victim)].colour_index & 3)) != nullptr);
}

// The eliminated gang's slot command is saved (GOCS v166) and read back.
GOC_TEST(w51_292_gocs_slot_command_tail_round_trips) {
    BookRig r("w51_292b");
    if (!r.load()) { std::printf(kSkip); return; }
    const std::size_t g = 2;
    EXPECT_EQ(r.world.gang_slot_command_index1(g), r.world.designated_boss_index1(g));
    r.world.debug_set_gang_elim_cmd1(g, 77);
    // A living command wins over the stored one; with no command the stored one answers.
    const std::string tmp = goctest::temp_fixture("w51l46_slot");  // per-pid: parallel lane suites shared the fixed name
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    BookRig r2("w51_292c");
    if (!r2.load()) return;
    EXPECT(goc::core::load_world_state(r2.world, "Scene1", tmp));
    EXPECT_EQ(r2.world.gang_slot_command_index1(g), r2.world.designated_boss_index1(g));
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}
