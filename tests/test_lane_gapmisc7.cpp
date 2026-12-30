// Lane gapmisc round 7: (" round 7"). The legend's kind windows are
// the retail drop-down (type 4): the list box's press ids and thumb (0x6FEAE0 / 0x6FF460), the open /
// select / close presses, the 0x544000 rows, the 0x544350 typed search, the 0x544700 strip.
#include <string>
#include <vector>

#include "game/ui/legend_windows.h"
#include "test_framework.h"

using goc::game::ui::KindWin;
using goc::game::ui::LegendStrip;
using goc::game::ui::ScrollList;
using goc::game::ui::legend_prefix_search;
using goc::game::ui::legend_strip_press;
using goc::game::ui::legend_strip_run;

#define G7_REQUIRE(c) \
    do {              \
        EXPECT(c);    \
        if (!(c)) return; \
    } while (0)

namespace {
// 100 rows, 41 visible: the scroll bar (arrow 13 x 17), plain list at (400,70), row 10.
ScrollList tall_list() {
    ScrollList l;
    l.rows.assign(100, "x");
    l.x = 400;
    l.y = 70;
    l.w = 100;
    l.row_h = 10;
    l.place(480);
    return l;
}
int bar_x(const ScrollList& l) { return l.x + l.w - 1; }
}  // namespace

// 0x6FEAE0: the id under the pointer in the bar column: 403 / 404 the arrows (this[86] = 17 high),
// 405 / 406 the track above / below the thumb, 407 the thumb; the text column is 9.
GOC_TEST(gapmisc7_list_box_press_ids_0x6FEAE0) {
    ScrollList l = tall_list();
    int track = 0, ty = 0, th = 0;
    l.first = 30;
    l.thumb(track, ty, th);
    EXPECT_EQ(track, 410 - 34);
    EXPECT_EQ(l.hit_id(l.x + 5, l.y + 100), 9);
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + 16), 403);
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + 17), 405);   // v5 >= arrow_h passes the 403 test
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + 410 - 17), 406);   // H - arrow_h >= v5 passes the 404 test
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + 410 - 16), 404);
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + ty + 17), 407);   // v5 >= thumb + arrow_h
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + ty + 17 + th), 407);   // thumb + arrow_h + thumb_h >= v5
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + ty + 17 + th + 1), 406);
    EXPECT_EQ(l.hit_id(bar_x(l), l.y + ty + 16), 405);
    ScrollList s;
    s.rows.assign(3, "x");
    s.row_h = 10;
    s.place(480);
    EXPECT_EQ(s.hit_id(5, 5), 9);   // no bar: no ids
}

// 0x6FF460 (the edge branch of each id): a page is `visible` rows, clamped; the thumb press
// records the pointer and the thumb offset, and a held thumb drags the view by
// ((mouse + start - mouse start) << 8) / ((track << 8) / count), clamped to 0 .. count - visible.
GOC_TEST(gapmisc7_list_box_page_and_thumb_drag_0x6FF460) {
    ScrollList l = tall_list();
    l.first = 50;
    EXPECT(l.press(bar_x(l), l.y + 17));   // 405: above the thumb (thumb at 50 * 3 = ~)
    EXPECT_EQ(l.pressed, 405);
    EXPECT_EQ(l.first, 9);   // 50 - 41
    l.held(false, 0);
    EXPECT_EQ(l.pressed, 0);
    l.first = 30;
    int track = 0, ty = 0, th = 0;
    l.thumb(track, ty, th);
    EXPECT(l.press(bar_x(l), l.y + 410 - 17));   // 406
    EXPECT_EQ(l.first, 59);   // 30 + 41 = 71, clamped to 100 - 41
    l.held(false, 0);
    l.first = 10;
    EXPECT(l.press(bar_x(l), l.y + 17));   // 405 clamps at the top
    EXPECT_EQ(l.first, 0);
    l.held(false, 0);
    // The thumb: press at its middle, drag down by 40 px.
    l.first = 20;
    l.thumb(track, ty, th);
    const int py0 = l.y + 17 + ty + th / 2;
    EXPECT(l.press(bar_x(l), py0));
    EXPECT_EQ(l.pressed, 407);
    EXPECT(l.dragging);
    EXPECT_EQ(l.drag_y0, py0);
    EXPECT_EQ(l.drag_thumb0, ty);
    l.held(true, py0 + 40);
    const int scale = (track * 256) / 100;
    EXPECT_EQ(l.first, ((py0 + 40 + ty - py0) * 256) / scale);
    l.held(true, py0 + 4000);
    EXPECT_EQ(l.first, 59);   // clamped to count - visible
    l.held(true, py0 - 4000);
    EXPECT_EQ(l.first, 0);
    l.held(false, py0);
    EXPECT(!l.dragging);
    EXPECT_EQ(l.pressed, 0);
}

// 0x6FF460's thumb in 8.8 (this[91] .. [93]): scale = (track << 8) / count, the thumb (visible *
// scale) >> 8 high at (first * scale) >> 8, the track's end when the last row shows.
GOC_TEST(gapmisc7_list_box_thumb_is_8_8) {
    ScrollList l = tall_list();
    int track = 0, ty = 0, th = 0;
    l.first = 7;
    l.thumb(track, ty, th);
    const int scale = (track * 256) / 100;
    EXPECT_EQ(th, (41 * scale) >> 8);
    EXPECT_EQ(ty, (7 * scale) >> 8);
    l.first = 59;
    l.thumb(track, ty, th);
    EXPECT_EQ(ty, track - th);
}

namespace {
ScrollList combo_list(int n) {
    KindWin w;
    std::vector<int> rec;
    std::vector<std::string> nm;
    for (int i = 0; i < n; ++i) {
        rec.push_back(i);
        nm.push_back("Name" + std::to_string(i));
    }
    w.y0 = 93;
    w.list.x = 400;
    w.list.y = 113;
    std::vector<int> counts(static_cast<std::size_t>(n), 4);
    w.set_rows(rec, nm, counts, nullptr, 11, 13, 17, 480,
               [](const std::string& t) { return 6 * static_cast<int>(t.size()); });
    return w.list;
}
}  // namespace

// 0x544000 -> 0x6FFAA0 / 0x6FEE40: six rows at most, the bar sticky, the list closed (one row) with
// the first row selected (0x6FF110(0)).
GOC_TEST(gapmisc7_dropdown_config_six_rows_sticky_bar_closed) {
    const ScrollList many = combo_list(20);
    EXPECT_EQ(many.visible, 6);
    EXPECT(many.scrolls);
    EXPECT(!many.open);
    EXPECT_EQ(many.sel, 0);
    EXPECT_EQ(many.height(), 11);
    EXPECT_EQ(many.total_h(), 66);
    EXPECT_EQ(many.pad, 3);
    const ScrollList few = combo_list(3);
    EXPECT_EQ(few.visible, 3);   // 0x6FEE40: this[89] = min(this[96], count)
    EXPECT(few.scrolls);         // this[88]: the bar stays on
    int track = 0, ty = 0, th = 0;
    few.thumb(track, ty, th);
    EXPECT_EQ(th, track - (track - ((3 * ((track * 256) / 3)) >> 8)));   // the whole track, less 8.8 loss
    EXPECT_EQ(ty, 0);
}

// 0x6FF460: a press opens the closed drop-down (the view at the selection); an open one's
// row press selects it and closes; the bar ids scroll without closing; a press elsewhere closes.
GOC_TEST(gapmisc7_dropdown_opens_selects_closes) {
    ScrollList l = combo_list(20);
    l.select(9);
    EXPECT_EQ(l.sel, 9);
    EXPECT_EQ(l.first, 9);   // 0x6FF110: the view's top at the row
    EXPECT(!l.press(l.x - 1, l.y));   // outside the widget
    EXPECT(l.press(l.x + 5, l.y + 5));
    EXPECT(l.open);
    EXPECT_EQ(l.first, 9);
    // The rows start 3 px in: row 2 is y + 3 + 2 * 11.
    EXPECT(l.press(l.x + 5, l.y + 3 + 2 * 11 + 1));
    EXPECT_EQ(l.sel, 11);
    EXPECT(!l.open);
    // Open again; the down arrow scrolls and stays open.
    EXPECT(l.press(l.x + 5, l.y + 5));
    EXPECT(l.open);
    const int bx = l.x + 3 + l.w - l.arrow_w + 2;
    const int f0 = l.first;
    EXPECT(l.press(bx, l.y + 3 + 66 - 3));   // 404
    EXPECT_EQ(l.pressed, 404);
    EXPECT_EQ(l.first, f0 + 1);
    EXPECT(l.open);
    l.held(false, 0);
    l.close();
    EXPECT(!l.open);
    EXPECT_EQ(l.first, 11);   // back at the selection
}

// 0x6FF460: the hovered row of an open drop-down, at most the last visible one.
GOC_TEST(gapmisc7_dropdown_hover_row) {
    ScrollList l = combo_list(20);
    l.hover_at(l.x + 5, l.y + 5);
    EXPECT_EQ(l.hover, -1);   // closed
    l.open = true;
    l.hover_at(l.x + 5, l.y + 3 + 3 * 11);
    EXPECT_EQ(l.hover, 3);
    l.hover_at(l.x + 5, l.y + 3 + 66 + 1);   // below the rows (inside the widget's padding)
    EXPECT_EQ(l.hover, 5);
}

// 0x544000: each row is the record name, ten 0x01 and the count (aS_62 = 0x79D2A8); no rows gives the
// one NONE row (aNone = 0x79D290) and 0x5445F0 returns -1; the first row is selected at once.
GOC_TEST(gapmisc7_kind_rows_name_ten_tabs_count_or_none) {
    KindWin w;
    w.list.x = 400;
    w.list.y = 113;
    const std::function<int(const std::string&)> m = [](const std::string& t) {
        return 6 * static_cast<int>(t.size());
    };
    w.set_rows({5, 2}, {"Bar", "Cafe"}, {0, 0, 7, 0, 0, 3}, nullptr, 11, 13, 17, 480, m);
    G7_REQUIRE(w.list.rows.size() == 2);
    EXPECT_EQ(w.list.rows[0], std::string("Bar") + std::string(10, '\x01') + "3");
    EXPECT_EQ(w.list.rows[1], std::string("Cafe") + std::string(10, '\x01') + "7");
    EXPECT_EQ(w.pick(), 5);
    EXPECT_EQ(w.list.w, 4 * 6 + 8 + 6 + 4 + 13);
    w.set_rows({0, 1}, {"Bar", "Acupuncture Clinic"}, {153, 1}, nullptr, 11, 13, 17, 480, m);
    EXPECT_EQ(w.list.w, m("Acupuncture Clinic") + 8 + m("153") + 4 + 13);
    w.set_rows({}, {}, {}, nullptr, 11, 13, 17, 480, m);
    G7_REQUIRE(w.list.rows.size() == 1);
    EXPECT_EQ(w.list.rows[0], std::string("--------NONE--------"));
    EXPECT_EQ(w.pick(), -1);
}

// 0x544350: strncmp (case-sensitive) binary search; the back-walk never tests entry 0; trailing
// spaces cut down to index 1; empty / absent leave the selection.
GOC_TEST(gapmisc7_typed_search_0x544350) {
    const std::vector<std::string> n = {"Alpha", "Bar", "Barber", "Bark", "Cafe", "Cinema", "Dock"};
    EXPECT_EQ(legend_prefix_search("Ca", n), 4);
    EXPECT_EQ(legend_prefix_search("Cafe   ", n), 4);   // trailing spaces cut
    EXPECT_EQ(legend_prefix_search("Bar", n), 1);   // the walk back stops at 1: Bar, Barber, Bark
    EXPECT_EQ(legend_prefix_search("Barb", n), 2);
    EXPECT_EQ(legend_prefix_search("Dock", n), 6);
    EXPECT_EQ(legend_prefix_search("Zed", n), -1);
    EXPECT_EQ(legend_prefix_search("", n), -1);
    EXPECT_EQ(legend_prefix_search("   ", n), -1 + 0 * 1);   // index 0 stays: a lone space is not ""
    // Case-sensitive (strncmp): "ca" is below "Cafe" in ASCII, so the search walks left and fails.
    EXPECT_EQ(legend_prefix_search("ca", n), -1);
    // Entry 0 is never compared by the walk back: a match at 0 and 1 gives 1.
    const std::vector<std::string> z = {"Bar", "Bar", "Dock"};
    EXPECT_EQ(legend_prefix_search("Bar", z), 1);
    EXPECT_EQ(legend_prefix_search("x", {}), -1);
}

// 0x544500 (message 9): typed text selects the row; the box text is searched as it stands.
GOC_TEST(gapmisc7_box_text_selects_the_row) {
    KindWin w;
    w.list.x = 400;
    w.list.y = 113;
    const std::function<int(const std::string&)> m = [](const std::string& t) {
        return 6 * static_cast<int>(t.size());
    };
    w.set_rows({0, 1, 2, 3}, {"Bar", "Cafe", "Cinema", "Dock"}, {1, 1, 1, 1}, nullptr, 11, 13, 17,
               480, m);
    w.box = "Ci";
    w.search();
    EXPECT_EQ(w.list.sel, 2);
    EXPECT_EQ(w.pick(), 2);
    w.box = "Q";
    w.search();
    EXPECT_EQ(w.list.sel, 2);   // absent: unchanged
    // 0x408193 after a recount: the retained name finds its row again.
    w.set_rows({0, 1, 2, 3}, {"Bar", "Cafe", "Cinema", "Dock"}, {1, 1, 1, 1}, nullptr, 11, 13, 17,
               480, m);
    EXPECT_EQ(w.list.sel, 0);
    const std::string keep = "Dock";
    w.set_rows({0, 1, 2, 3}, {"Bar", "Cafe", "Cinema", "Dock"}, {1, 1, 1, 1}, &keep, 11, 13, 17, 480,
               m);
    EXPECT_EQ(w.list.sel, 3);
}

// 0x544700: a press on 100 / 101 / 102 acts only on a face in state 0 (a lit or disabled one
// does nothing), lights it and puts a lit other face to 0.
GOC_TEST(gapmisc7_strip_press_rules) {
    LegendStrip s;   // All lit
    EXPECT(!legend_strip_press(s, 0));   // already lit
    EXPECT(legend_strip_press(s, 1));
    EXPECT(s.all == 0 && s.owned == 1 && s.prot == 0);
    EXPECT(legend_strip_press(s, 2));
    EXPECT(s.all == 0 && s.owned == 0 && s.prot == 1);
    EXPECT(legend_strip_press(s, 0));
    EXPECT(s.all == 1 && s.owned == 0 && s.prot == 0);
    s.owned = 2;   // disabled: ignored
    EXPECT(!legend_strip_press(s, 1));
    EXPECT(s.all == 1 && s.owned == 2);
    s.prot = 2;
    EXPECT(!legend_strip_press(s, 2));
}

// 0x544700: the Protected and All recounts re-find the selected name (0x408193), the Owned
// one does not; a disabled lit face falls back to All first (no retention).
GOC_TEST(gapmisc7_strip_run_retention_per_branch) {
    std::vector<bool> calls;
    const auto cb = [&](bool r) { calls.push_back(r); };
    LegendStrip s;
    s.all = 0;
    s.owned = 1;
    s.seen_run = 4;
    s.seen_prot = 0;
    legend_strip_run(s, 5, 0, cb);   // Owned lit, its total moved; protected disabled
    G7_REQUIRE(calls.size() == 1);
    EXPECT(!calls[0]);
    calls.clear();
    LegendStrip p;
    p.all = 0;
    p.prot = 1;
    p.seen_run = 1;
    p.seen_prot = 2;
    legend_strip_run(p, 1, 3, cb);   // Protected lit, its total moved
    G7_REQUIRE(calls.size() == 1);
    EXPECT(calls[0]);
    calls.clear();
    LegendStrip a;
    a.seen_run = 1;
    a.seen_prot = 1;
    legend_strip_run(a, 2, 1, cb);   // All lit, a total moved
    G7_REQUIRE(calls.size() == 1);
    EXPECT(calls[0]);
    calls.clear();
    LegendStrip q;
    q.all = 0;
    q.owned = 1;
    q.seen_run = 2;
    legend_strip_run(q, 0, 0, cb);   // the run drops to 0: All lit again (no retention), Owned off
    EXPECT(q.all == 1 && q.owned == 2 && q.prot == 2);
    G7_REQUIRE(calls.size() >= 1);
    EXPECT(!calls[0]);
}

// ---- 0x5420B0 -------------------------------------------------------
#include "game/ui/book/setup_picker.h"

namespace {
goc::game::ui::book::SetupPicker key_picker(int n) {
    using namespace goc::game::ui::book;
    SetupPicker p;
    p.open = true;
    p.cat = 0;
    p.cat_state[0] = 1;
    for (int i = 0; i < n; ++i) p.lists[0].push_back({"Row" + std::to_string(i), 100 + i, 3, 1});
    return p;
}
}  // namespace

// Down (byte_8FCCE0): the row + 1 and the chosen flag on; the view's top + 1 only when the row leaves
// the view (top + 11 <= row); at the end the top is count - 11 and the row stops at the last.
GOC_TEST(fixes_picker_short_list) {
    using namespace goc::game::ui::book;
    SetupPicker p = key_picker(3);
    for (int i = 0; i < 9; ++i) setup_keys(p, true, false, false, false, true);
    EXPECT_EQ(p.sel, 2);
    EXPECT_EQ(p.sel_raw, 2);
    EXPECT_EQ(p.scroll, 0);
    EXPECT_EQ(p.kind, 102);
}

GOC_TEST(gapmisc7_picker_down_key_0x5420B0) {
    using namespace goc::game::ui::book;
    SetupPicker p = key_picker(30);
    EXPECT(setup_keys(p, true, false, false, false));
    EXPECT_EQ(p.sel, 1);   // the hidden row was 0
    EXPECT_EQ(p.scroll, 0);
    EXPECT_EQ(p.kind, 101);   // 0x541F70: the staged type follows
    for (int i = 0; i < 9; ++i) setup_keys(p, true, false, false, false);
    EXPECT_EQ(p.sel, 10);
    EXPECT_EQ(p.scroll, 0);
    setup_keys(p, true, false, false, false);   // row 11 leaves the view of rows 0..10
    EXPECT_EQ(p.sel, 11);
    EXPECT_EQ(p.scroll, 1);
    for (int i = 0; i < 40; ++i) setup_keys(p, true, false, false, false);
    EXPECT_EQ(p.scroll, 19);   // count - 11
    EXPECT_EQ(p.sel, 29);      // top + 10
    EXPECT_EQ(p.kind, 129);
}

// PgDn (byte_8FCCE1): top += 11, the row := the top; past the end both count - 11. PgUp (byte_8FCCD9):
// top -= 11, the row := the top, 0 when negative. Up (byte_8FCCD8): the row - 1, never below 0, the
// top - 1 when the row leaves the view.
GOC_TEST(gapmisc7_picker_page_and_up_keys_0x5420B0) {
    using namespace goc::game::ui::book;
    SetupPicker p = key_picker(30);
    setup_keys(p, false, true, false, false);
    EXPECT_EQ(p.scroll, 11);
    EXPECT_EQ(p.sel, 11);
    setup_keys(p, false, true, false, false);
    EXPECT_EQ(p.scroll, 19);   // 22 + 11 > 30: count - 11
    EXPECT_EQ(p.sel, 19);
    setup_keys(p, false, false, true, false);
    EXPECT_EQ(p.sel, 18);
    EXPECT_EQ(p.scroll, 18);   // the row left the view: top - 1
    setup_keys(p, false, false, false, true);
    EXPECT_EQ(p.scroll, 7);
    EXPECT_EQ(p.sel, 7);
    setup_keys(p, false, false, false, true);
    EXPECT_EQ(p.scroll, 0);
    EXPECT_EQ(p.sel, 0);
    setup_keys(p, false, false, true, false);   // Up at row 0: -1 -> 0
    EXPECT_EQ(p.sel, 0);
    EXPECT_EQ(p.scroll, 0);
    EXPECT(!setup_keys(p, false, false, false, false));   // nothing held, nothing done
}

// The key bytes are a level (0x765000 writes the buffered key bytes, nothing clears them): a held key
// acts on every update; a short list (3 rows) lets Down run past the end up to row 11 (0x5420B0
// tests only the view), where the top := count - 11 (CHOICE: shown as 0) and the row is the
// last one.
GOC_TEST(gapmisc7_picker_held_key_repeats_and_short_list) {
    using namespace goc::game::ui::book;
    SetupPicker p = key_picker(30);
    for (int i = 0; i < 5; ++i) setup_keys(p, true, false, false, false);
    EXPECT_EQ(p.sel, 5);   // one step per update
    SetupPicker s = key_picker(3);
    for (int i = 0; i < 5; ++i) setup_keys(s, true, false, false, false);
    EXPECT_EQ(s.sel, 5);   // past the end: retail only fixes it once the row leaves the 11-row view
    EXPECT_EQ(s.kind, 102);   // rows 3..5 are past the list: nothing staged, the last real row stays
    for (int i = 0; i < 6; ++i) setup_keys(s, true, false, false, false);
    EXPECT_EQ(s.scroll, 0);
    EXPECT_EQ(s.sel, 2);
}

// BOOK-03 (1.6, Fix original bugs): sorted without case, the search must compare without case too: every
// name is found by its own spelling, by its lower case, and by its first letter.
GOC_TEST(gapmisc7_any_case_search_finds_every_name) {
    const std::vector<std::string> n = {"Abattoir", "Accountants", "Bar", "Upholsterers", "US Post", "Vets"};
    EXPECT_EQ(legend_prefix_search("Upholsterers", n), -1);   // the original's own miss
    for (std::size_t i = 0; i < n.size(); ++i) {
        std::string low = n[i];
        for (char& ch : low) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        EXPECT_EQ(legend_prefix_search(n[i], n, true), static_cast<int>(i));
        EXPECT_EQ(legend_prefix_search(low, n, true), static_cast<int>(i));
    }
    EXPECT_EQ(legend_prefix_search("a", n, true), 0);
    EXPECT_EQ(legend_prefix_search("u", n, true), 3);
    EXPECT_EQ(legend_prefix_search("Zed", n, true), -1);
}
