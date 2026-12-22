// Lane GAPUI (2026-12-06) pins: the Set Up picker's type-ahead (0x5418D0 binary prefix search, 0x541B90, the
// edit box 0x5424B0(1) / 0x5FAAF0) and the Set Up footprint (0x756A60 Rooftop press, 0x4ED9B0 mode 6 City
// Plan press with 0x4EDEE0 / 0x4EE080, the order cell = the selection's mean 0x408454 = 0x411FF0).
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "game/setup_cover.h"
#include "game/ui/book/setup_picker.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using book::SetupCells;
using book::SetupPicker;
using book::SetupRow;

namespace {

SetupPicker picker_with(const std::vector<std::string>& names) {
    SetupPicker p;
    p.open = true;
    p.cat = 0;
    p.cat_state[0] = 1;
    for (std::size_t i = 0; i < names.size(); ++i)
        p.lists[0].push_back({names[i], static_cast<int>(i), 3, 1});
    return p;
}

std::vector<std::string> alphabet(int n) {
    std::vector<std::string> v;
    for (int i = 0; i < n; ++i) {
        std::string s = "A";
        s += static_cast<char>('a' + i / 10);
        s += static_cast<char>('a' + i % 10);
        v.push_back(s);
    }
    return v;
}

}  // namespace

// 0x5418D0: strncmp(typed, name, strlen(typed)) binary search, then the walk back that stops at index 1
// (entry 0 is never compared: GU18). Case-sensitive.
GOC_TEST(gapui_prefix_search_0x5418D0) {
    std::vector<SetupRow> rows;
    for (const char* n : {"Bar", "Bakery", "Bank", "Barber", "Cafe", "Casino", "Cinema"})
        rows.push_back({n, 0, 3, 1});
    int idx = -1;
    EXPECT(book::setup_prefix_search("Ca", rows, &idx));
    EXPECT_EQ(idx, 4);   // Cafe: the first of the run
    EXPECT(book::setup_prefix_search("Cas", rows, &idx));
    EXPECT_EQ(idx, 5);
    EXPECT(!book::setup_prefix_search("ca", rows, &idx));   // case-sensitive
    EXPECT(!book::setup_prefix_search("Z", rows, &idx));
    // A run that starts at entry 0: the walk back never tests entry 0, so it stops at 1.
    std::vector<SetupRow> r2;
    for (const char* n : {"Ba1", "Ba2", "Ba3", "Ba4", "Bb"}) r2.push_back({n, 0, 3, 1});
    EXPECT(book::setup_prefix_search("Ba", r2, &idx));
    EXPECT_EQ(idx, 1);
    EXPECT(book::setup_prefix_search("Ba1", r2, &idx));
    EXPECT_EQ(idx, 0);
}

// 0x541B90: trailing spaces cut (never the first character); found: the top and the chosen row are the
// entry, the top at most count - 11; the row is staged (0x542540); empty / absent: the chosen flag off.
GOC_TEST(gapui_type_ahead_0x541B90_scrolls_and_stages_the_row) {
    SetupPicker p = picker_with(alphabet(30));
    p.box.focus = true;
    EXPECT(book::setup_has_keyboard(p));
    // "Abc" = row 12 ("Abc": i = 12 -> 'a' + 1, 'a' + 2).
    EXPECT(book::setup_box_type(p, "Abc  ", 18, 0));   // the typed spaces are trimmed for the search
    EXPECT_EQ(p.sel, 12);
    EXPECT_EQ(p.scroll, 12);   // 12 + 11 <= 30: the top is the entry
    EXPECT_EQ(p.kind, 12);     // staged as a row press
    // Near the end the top stops at count - 11.
    p.box.text.clear();
    p.box.caret = 0;
    EXPECT(book::setup_box_type(p, "Acc", 18, 0));   // row 22
    EXPECT_EQ(p.sel, 22);
    EXPECT_EQ(p.scroll, 19);   // 30 - 11
    EXPECT_EQ(p.kind, 22);
    // Backspace posts message 9 too: "Ac" is the first of the run (row 20).
    EXPECT(book::setup_box_backspace(p, 0));
    EXPECT_EQ(p.sel, 20);
    // Not found: the chosen flag goes (sel -1), the staged type stays.
    EXPECT(!book::setup_box_type(p, "q", 18, 0));
    EXPECT_EQ(p.sel, -1);
    EXPECT_EQ(p.kind, 20);
}

GOC_TEST(gapui_box_filter_focus_and_tab_reset) {
    SetupPicker p = picker_with(alphabet(30));
    // 0x5FBB70: the new box takes the keyboard only while no other edit holds it.
    book::setup_claim_focus(p, true, 0);
    EXPECT(!p.box.focus);
    book::setup_claim_focus(p, false, 0);
    EXPECT(p.box.focus);
    EXPECT_EQ(p.box.blink_ms, 500u);
    // 0x5FB7A0's filter: a control character and a character outside the set are dropped.
    EXPECT(!book::setup_box_type(p, "\x01@~", 18, 0));
    EXPECT(p.box.text.empty());
    // The capacity (18 on the 640 rung): a full line refuses the insert.
    (void)book::setup_box_type(p, std::string(25, 'x'), 18, 0);
    EXPECT_EQ(p.box.text.size(), 18u);
    // 0x5419F0 (a tab change) empties the box.
    p.lists[1].push_back({"Other", 0, 3, 1});
    p.cat_state[1] = 0;
    book::setup_tab(p, 1);
    EXPECT(p.box.text.empty());
    EXPECT_EQ(p.box.caret, 0u);
}

// 0x756A60 / 0x4EE080: the footprints.
GOC_TEST(gapui_setup_footprint_shapes_and_mean_cell) {
    // size 1: the pointer cell.
    EXPECT(book::setup_footprint(1, 12, 13) == (SetupCells{{12, 13}}));
    // size 3, block (2, 2) = cells 10..14 x 10..14: (2,1) and (2,3) take the row, (1,2) and (3,2) the column.
    EXPECT(book::setup_footprint(3, 12, 11) == (SetupCells{{11, 11}, {12, 11}, {13, 11}}));
    EXPECT(book::setup_footprint(3, 12, 13) == (SetupCells{{11, 13}, {12, 13}, {13, 13}}));
    EXPECT(book::setup_footprint(3, 11, 12) == (SetupCells{{11, 11}, {11, 12}, {11, 13}}));
    EXPECT(book::setup_footprint(3, 13, 12) == (SetupCells{{13, 11}, {13, 12}, {13, 13}}));
    // Any other cell of the block selects nothing (the corner (1,1), the centre (2,2), the edge (0,2)).
    EXPECT(book::setup_footprint(3, 11, 11).empty());
    EXPECT(book::setup_footprint(3, 12, 12).empty());
    EXPECT(book::setup_footprint(3, 10, 12).empty());
    // size 8: the inner 3x3 less the centre; size 9: the whole inner 3x3, wherever in the block it is.
    const SetupCells ring = book::setup_footprint(8, 14, 10);
    EXPECT_EQ(ring.size(), 8u);
    for (const auto& [x, y] : ring) {
        EXPECT(x >= 11 && x <= 13 && y >= 11 && y <= 13);
        EXPECT(!(x == 12 && y == 12));
    }
    EXPECT_EQ(book::setup_footprint(9, 10, 14).size(), 9u);
    // 0x408454 = 0x411FF0: the order's cell is the mean, a ring's block centre.
    EXPECT(book::setup_mean_cell(ring) == (std::pair<int, int>{12, 12}));
    EXPECT(book::setup_mean_cell(book::setup_footprint(9, 14, 14)) == (std::pair<int, int>{12, 12}));
    EXPECT(book::setup_mean_cell(book::setup_footprint(3, 12, 13)) == (std::pair<int, int>{12, 13}));
    EXPECT(book::setup_mean_cell(book::setup_footprint(1, 7, 9)) == (std::pair<int, int>{7, 9}));
}

// 0x756A60 acts only where the hover 0x756790 is valid: the row's mask at the cell (a size 3 also needs a
// side-middle cell); 0x4ED9B0 mode 6 picks a block whose mask count equals the size (8 / 9 always).
GOC_TEST(gapui_setup_press_rules_rooftop_and_city_plan) {
    SetupPicker p = picker_with({"Shop"});
    p.sites.s1.reset(20, 20);
    p.sites.s3.reset(20, 20);
    p.sites.s8.reset(20, 20);
    p.sites.s9.reset(20, 20);
    p.sites.ill.reset(20, 20);
    p.sites.full.reset(20, 20);
    p.kind = 0;
    p.mode = 3;
    // Size 3 through the middle of block (2, 2): (11..13, 11).
    p.size = 3;
    for (int x = 11; x <= 13; ++x) p.sites.s3.set(x, 11);
    EXPECT_EQ(book::setup_rooftop_pick(p, 12, 11).size(), 3u);
    EXPECT(book::setup_rooftop_pick(p, 11, 11).empty());   // in the mask, but not the side middle
    EXPECT(book::setup_rooftop_pick(p, 12, 13).empty());   // side middle, not in the mask
    int ac = -1, ar = -1;
    EXPECT(book::setup_plan_pick(p, 10, 14, &ac, &ar));    // any cell of the block: the count is 3
    EXPECT_EQ(ac, 12);                                     // 0x4EDEE0: (2,1) is tried first
    EXPECT_EQ(ar, 11);
    // A block whose count is not the size is message 22: the Rooftop zooms to the block centre.
    p.sites.s3.set(11, 12);
    EXPECT(!book::setup_plan_pick(p, 10, 14, &ac, &ar));
    EXPECT_EQ(ac, 12);
    EXPECT_EQ(ar, 12);
    // Size 1: the count must be one; the anchor is the first mask cell, columns outer.
    p.size = 1;
    p.sites.s1.set(13, 10);
    p.sites.s1.set(11, 13);
    EXPECT(!book::setup_plan_pick(p, 12, 12, &ac, &ar));   // two cells
    p.sites.s1.clear(13, 10);
    EXPECT(book::setup_plan_pick(p, 12, 12, &ac, &ar));
    EXPECT_EQ(ac, 11);
    EXPECT_EQ(ar, 13);
    // Size 8 / 9: always picked (0x4ED9B0 L206), the anchor is the block's (1, 1).
    p.size = 8;
    EXPECT(book::setup_plan_pick(p, 14, 14, &ac, &ar));
    EXPECT_EQ(ac, 11);
    EXPECT_EQ(ar, 11);
    p.sites.s8.set(11, 11);
    EXPECT_EQ(book::setup_rooftop_pick(p, 11, 11).size(), 8u);
}
