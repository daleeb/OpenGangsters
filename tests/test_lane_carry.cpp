// Lane carry (1.4 rows 2026-12-09).
//
//  GU28. The gang page's skills toggle keeps its MODE (+17913) apart from the selected tab's
//     sheet (rec +50, lit +5203 == 1). 'g' (0x5E5E70 case 103) reads the light and writes
//     both; the roster tab 0x5EE200 re-opens the sheet from the mode, except with the
//     Reports column on report 5 (the list, +5203 := 0, the mode kept); Orders
//     ('w', 0x417780(1) L446) drops the sheet and keeps the mode; entering left 3 (0x600EF0)
//     re-opens it from the mode.
//  GU24. Each roster tab's record keeps its squad row L[+40] (0x601A70 zeroes it, a row
//     press 121-129 writes it, 0x5E5E70); the zone-219 portrait (rec +1428,
//     0x58F810, 0x5E6C20) drags that row's man with payload 3 while the
//     list or the row's sheet is up, unless a job card is armed (+11828).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "core/entity/entity.h"
#include "core/sim/world.h"
#include "core/rng/rng.h"
#include "game/sound_events.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/spread_chrome.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;
using goc::game::ui::PageSpace;
using rev3::press;

namespace {

// The tab `row`'s lieutenant gets `n` of the human gang's hoods (none taken from another
// staged team); returns them. The gang / map spread is up on him.
std::vector<std::size_t> carry_stage_team(rev3::BookRig& r, std::size_t row, std::size_t n,
                                          const std::vector<std::size_t>& taken = {}) {
    std::vector<std::size_t> hoods;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && i != lead &&
            all[i].crew_leader_index1 == static_cast<std::uint32_t>(lead) + 1)
            r.ent(i).crew_leader_index1 = 0;
    for (std::size_t i = 0; i < all.size() && hoods.size() < n; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != lead &&
            std::find(taken.begin(), taken.end(), i) == taken.end()) {
            r.ent(i).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
            r.ent(i).head_index1 = 0;   // a +0x1A0 hood: the rows list in index order
            hoods.push_back(i);
        }
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    return hoods;
}

}  // namespace

GOC_TEST(carry_gu28_g_writes_the_mode_and_report5_tab_keeps_the_list) {
    rev3::BookRig r("carry_gu28a");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const std::size_t lt = r.roster_row_with_tag(28);
    if (r.st.roster.size() < 2 || lt == SIZE_MAX) {
        std::puts("  (no lieutenant and second roster tab - skip)");
        return;
    }
    const int other = lt == 0 ? 1 : 0;
    carry_stage_team(r, lt, 0);
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::GangPage& gang = r.screen->gang;
    // 'g' with the light off: +17913 := 1, 0x417390(1) puts the sheet up.
    EXPECT(press(gang, ps, book::kCardBtnId0 + 3));
    EXPECT(r.st.show_skills);
    EXPECT(r.st.skills_mode);
    // The roster tab with report 5 on (+5217 == 1, +5324 == 5): the list, the mode kept.
    r.st.report_tab = 5;
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + other));
    EXPECT_EQ(r.st.roster_sel, other);
    EXPECT(!r.st.show_skills);
    EXPECT(r.st.skills_mode);
    // Report 5 off: the next tab re-opens the sheet from the mode (0x5EE200).
    r.st.report_tab = -1;
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + static_cast<int>(lt)));
    EXPECT(r.st.show_skills);
    // 'g' with the light on: +17913 := 0 and the list (0x417780(1)); a tab keeps the list.
    EXPECT(press(gang, ps, book::kCardBtnId0 + 3));
    EXPECT(!r.st.show_skills);
    EXPECT(!r.st.skills_mode);
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + other));
    EXPECT(!r.st.show_skills);
}

GOC_TEST(carry_gu28_orders_drops_the_sheet_and_the_page_enter_reopens_it) {
    rev3::BookRig r("carry_gu28b");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const std::size_t lt = r.roster_row_with_tag(28);
    if (lt == SIZE_MAX) {
        std::puts("  (no lieutenant - skip)");
        return;
    }
    carry_stage_team(r, lt, 0);
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::GangPage& gang = r.screen->gang;
    EXPECT(press(gang, ps, book::kCardBtnId0 + 3));
    EXPECT(r.st.show_skills);
    // 'w' (Orders) runs 0x417780(1): the sheet down, +17913 kept.
    EXPECT(press(gang, ps, book::kTogOrdersId));
    EXPECT(r.st.book_open);
    EXPECT(!r.st.show_skills);
    EXPECT(r.st.skills_mode);
    // 'v' (Reports) re-opens nothing (0x5E5E70).
    EXPECT(press(gang, ps, book::kTogReportsId));
    EXPECT(!r.st.book_open);
    EXPECT(!r.st.show_skills);
    // Leaving left 3 and coming back runs 0x600EF0: +17913 ? the sheet up.
    book::set_pages(r.st, r.confirm, BookLeft::Map, BookRight::Map);
    book::set_pages(r.st, r.confirm, BookLeft::Gang, BookRight::Map);
    EXPECT(r.st.show_skills);
    // Mode off: the enter runs 0x417780(1), the list, a row's sheet down.
    r.st.skills_mode = false;
    r.st.team_sel = 7;
    book::set_pages(r.st, r.confirm, BookLeft::Map, BookRight::Map);
    book::set_pages(r.st, r.confirm, BookLeft::Gang, BookRight::Map);
    EXPECT(!r.st.show_skills);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
}

GOC_TEST(carry_gu24_hood_port_drags_the_records_row_drawn_or_not) {
    rev3::BookRig r("carry_gu24");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    if (r.st.roster.size() < 2) {
        std::puts("  (fewer than two roster tabs - skip)");
        return;
    }
    const std::vector<std::size_t> b = carry_stage_team(r, 1, 2);
    const std::vector<std::size_t> a = carry_stage_team(r, 0, 2, b);
    EXPECT_EQ(a.size(), std::size_t{2});
    EXPECT_EQ(b.size(), std::size_t{2});
    if (a.size() < 2 || b.size() < 2) return;
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::GangPage& gang = r.screen->gang;
    // The ctor's L[+40] is 0: the first row's man, his portrait not drawn (the list is up).
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT_EQ(book::hood_port_person(r.st, r.world), a[0]);
    // Row 2 (id 122): L[+40] := 1, his sheet up; the zone drags him.
    EXPECT(press(gang, ps, book::kTeamRowId0 + 1));
    EXPECT_EQ(r.st.team_sel, a[1]);
    EXPECT_EQ(book::hood_port_person(r.st, r.world), a[1]);
    // 107 takes the sheet down; the record keeps its row, the zone still drags him.
    EXPECT(press(gang, ps, book::kSheetBackId));
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT_EQ(book::hood_port_person(r.st, r.world), a[1]);
    // Another tab has its own record (row 0 there).
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + 1));
    EXPECT_EQ(book::hood_port_person(r.st, r.world), b[0]);
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + 0));
    EXPECT_EQ(book::hood_port_person(r.st, r.world), a[1]);
    // Not while the skills sheet is up (neither rec +62 nor row +32), nor with a job card
    // armed (0x5E6C20 L361, +11828).
    r.st.show_skills = true;
    EXPECT_EQ(book::hood_port_person(r.st, r.world), SIZE_MAX);
    r.st.show_skills = false;
    r.st.order_pending = 0;
    EXPECT_EQ(book::hood_port_person(r.st, r.world), SIZE_MAX);
}

// ---- Round 2 ---------------------------------------------------------------------------------
//  d.6. The hood arm counts +0xC5 on every update the 0x6AC6D0 test passes (0x6F22D0
//     f.4002-f.4003); 0x6A89D0 asks one row per update by the action / set, the
//     count down only when the ask succeeds.
//  GU27 stale cards. 0x418230 changes +14072 and asks setMode(0, 6); with right 6 already up
//     0x414BA0 runs no fill (only on a page change), so the cards stay the old
//     type's until the next fill (a type tab, an arrow, a page entry, a hire's rebuild).

namespace {

// A draw happened between two copies of the same stream.
bool carry_drew(const goc::core::DefaultRng& before, goc::core::DefaultRng after) {
    goc::core::DefaultRng b = before;
    return b.next_u32() != after.next_u32();
}

}  // namespace

GOC_TEST(carry_460d6_event_row_table_0x6A89D0) {
    namespace g = goc::game;
    goc::core::DefaultRng rng(20261209);
    bool burst = false;
    for (int k = 0; k < 16; ++k) {
        const int kick = g::person_event_row(12, 0, false, rng, burst);
        EXPECT(kick == 67 || kick == 68);
        const int fists = g::person_event_row(15, 0, false, rng, burst);
        EXPECT(fists == 48 || fists == 64);
        const int knife = g::person_event_row(16, 11, false, rng, burst);
        EXPECT(knife == 65 || knife == 66);
        const int club = g::person_event_row(8, 4, false, rng, burst);
        EXPECT(club == 49 || club == 50);
        const int tommy = g::person_event_row(7, 3, false, rng, burst);
        EXPECT(tommy == 42 || tommy == 60);
        EXPECT(burst);
    }
    // No draw: the fixed rows and the refusals.
    const goc::core::DefaultRng before = rng;
    EXPECT_EQ(g::person_event_row(14, 0, false, rng, burst), 45);   // the coup
    EXPECT_EQ(g::person_event_row(11, 5, false, rng, burst), 48);
    EXPECT_EQ(g::person_event_row(9, 1, false, rng, burst), 62);
    EXPECT_EQ(g::person_event_row(9, 2, false, rng, burst), 44);
    EXPECT_EQ(g::person_event_row(7, 9, false, rng, burst), 45);
    EXPECT_EQ(g::person_event_row(7, 10, false, rng, burst), 41);
    EXPECT_EQ(g::person_event_row(15, 4, false, rng, burst), -1);   // a club strike: no row
    EXPECT_EQ(g::person_event_row(8, 4, true, rng, burst), -1);     // slot busy: no ask, no draw
    EXPECT_EQ(g::person_event_row(2, 0, false, rng, burst), -1);
    EXPECT(!carry_drew(before, rng));
}

// Re-read: Close Page (165, setMode(0, 1)) leaves page 6, and the tear-down (0x414BA0
// @0x415A6E) clears the report selection, so report 5 opens the market again in ONE click; the
// previous right page (stashed at the entry, @0x416219) is the map it came from.
GOC_TEST(carry_ob18_close_page_clears_the_report_selection_and_report5_reopens) {
    rev3::BookRig r("carry_ob18_close");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    goc::core::Entity e;
    e.id = 0xFB700100u;
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = 26;
    e.gang = -1;
    e.fine_col = 10;
    e.fine_row = 10;
    r.world.entities_mutable().add(e);
    r.world.debug_list_recruit(goc::game::human_gang_slot(r.world),
                               static_cast<std::uint32_t>(r.world.entities().size()));
    if (r.st.roster.empty()) return;
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    r.st.prev_right = BookRight::Hoods;   // a stale stash from an earlier visit
    const book::GangPage& gang = r.screen->gang;
    EXPECT(press(gang, ps, book::kRepTabId0 + 5));
    EXPECT(r.st.right_mode == BookRight::Personnel);
    EXPECT_EQ(r.st.report_tab, 5);
    EXPECT(r.st.prev_right == BookRight::Map);
    EXPECT(press(r.screen->hire, ps, book::kHpCloseId));
    EXPECT(r.st.right_mode == BookRight::Map);
    EXPECT_EQ(r.st.report_tab, -1);
    EXPECT(press(gang, ps, book::kRepTabId0 + 5));
    EXPECT(r.st.right_mode == BookRight::Personnel);
    EXPECT_EQ(r.st.report_tab, 5);
}

GOC_TEST(carry_gu27_report5_on_page6_keeps_the_old_cards) {
    rev3::BookRig r("carry_gu27");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    for (const std::uint8_t tag : {std::uint8_t{26}, std::uint8_t{27}}) {
        goc::core::Entity e;
        e.id = 0xFB700000u + tag;
        e.kind = goc::core::EntityKind::Person;
        e.raw_tag = tag;
        e.gang = -1;
        e.fine_col = 10;
        e.fine_row = 10;
        r.world.entities_mutable().add(e);
        r.world.debug_list_recruit(goc::game::human_gang_slot(r.world),
                                   static_cast<std::uint32_t>(r.world.entities().size()));
    }
    r.st.pers_dirty = true;   // carry r16: the lists are the 0x602230 snapshot; the new panel's rebuild (+14084) takes them
    const std::vector<std::size_t> acc = book::personnel_rows(r.st, r.world, 0);
    const std::vector<std::size_t> law = book::personnel_rows(r.st, r.world, 1);
    EXPECT_EQ(acc.size(), std::size_t{1});
    EXPECT_EQ(law.size(), std::size_t{1});
    if (acc.size() != 1 || law.size() != 1 || r.st.roster.empty()) return;
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    const book::GangPage& gang = r.screen->gang;
    // Report 5: 0x418230 picks the accountants and enters right 6 (a fill).
    EXPECT(press(gang, ps, book::kRepTabId0 + 5));
    EXPECT(r.st.right_mode == BookRight::Personnel);
    EXPECT_EQ(r.st.pers_tab, 0);
    EXPECT(book::hire_page_rows(r.st, r.world) == acc);
    // The lawyers' tab 744 (0x5E7E50: +14072 := 1, a fill).
    EXPECT(press(r.screen->hire, ps, book::kHpStripId0 + 1));
    EXPECT_EQ(r.st.pers_tab, 1);
    EXPECT(book::hire_page_rows(r.st, r.world) == law);
    // Re-read (0x5E5E70 @0x5E6774-@0x5E6930): report 5 again while it is the selected report
    // is setMode(0, 1) (the previous right page) with the selection cleared (@0x5E6907-@0x5E6920):
    // it never reaches 0x418230. Page 6 does not survive a switch to another report either
    // (0x417FB0 ends in setMode(0, 2)).
    EXPECT_EQ(r.st.report_tab, 5);
    EXPECT(press(gang, ps, book::kRepTabId0 + 5));
    EXPECT(r.st.right_mode == BookRight::Map);
    EXPECT_EQ(r.st.report_tab, -1);
    // The only way back into page 6 with the old cards shape: leaving page 6 clears +5324
    // (0x414BA0 @0x415A6E); a restore into it (Close Page, a book return) fills the cards for
    // the tab byte and leaves no report selected, so report 5 reaches 0x418230 with right 6 up
    // (setMode(0, 6) = no change, no fill): +14072 := 0, the old cards stay.
    book::set_pages(r.st, r.confirm, BookLeft::Keep, BookRight::Personnel);
    r.st.pers_tab = 1;
    r.st.pers_card_tab = -1;
    r.st.report_tab = 5;
    book::set_pages(r.st, r.confirm, BookLeft::Keep, BookRight::Map);
    EXPECT_EQ(r.st.report_tab, -1);
    book::set_pages(r.st, r.confirm, BookLeft::Keep, BookRight::Restore);
    EXPECT(r.st.right_mode == BookRight::Personnel);
    EXPECT_EQ(r.st.report_tab, -1);
    EXPECT(book::hire_page_rows(r.st, r.world) == law);
    EXPECT(press(gang, ps, book::kRepTabId0 + 5));
    EXPECT(r.st.right_mode == BookRight::Personnel);
    EXPECT_EQ(r.st.report_tab, 5);
    EXPECT_EQ(r.st.pers_tab, 0);
    EXPECT(book::hire_page_rows(r.st, r.world) == law);
    // 743 on the lit tab does nothing (0x5E7E50 L83: id - +14072 == 743): still stale.
    EXPECT(press(r.screen->hire, ps, book::kHpStripId0 + 0));
    EXPECT(book::hire_page_rows(r.st, r.world) == law);
    // A page change fills for the tab byte (0x414BA0).
    book::set_pages(r.st, r.confirm, BookLeft::Keep, BookRight::Map);
    book::set_pages(r.st, r.confirm, BookLeft::Keep, BookRight::Personnel);
    EXPECT(book::hire_page_rows(r.st, r.world) == acc);
}

// r2: 0x414BA0 (@0x416219): when the resolved right page differs from the
// current one, +288 := +280 for EVERY page (no exclusion list). The same page leaves it alone.
GOC_TEST(capfix_right_stash_takes_every_previous_right_page_0x416219) {
    book::BookState st;
    book::BookConfirm cf;
    st.left_mode = BookLeft::Gang;
    st.right_mode = BookRight::Map;
    st.prev_right = BookRight::Hoods;   // stale
    book::set_pages(st, cf, BookLeft::Keep, BookRight::Personnel);
    EXPECT(st.prev_right == BookRight::Map);        // Map is stored
    book::set_pages(st, cf, BookLeft::Keep, BookRight::TargetMap);
    EXPECT(st.prev_right == BookRight::Personnel);
    book::set_pages(st, cf, BookLeft::Keep, BookRight::Hoods);
    EXPECT(st.prev_right == BookRight::TargetMap);  // TargetMap is stored
    book::set_pages(st, cf, BookLeft::News, BookRight::Blank);
    EXPECT(st.prev_right == BookRight::Hoods);
    book::set_pages(st, cf, BookLeft::SaveLoad, BookRight::SaveLoad);
    EXPECT(st.prev_right == BookRight::Blank);
    book::set_pages(st, cf, BookLeft::Gang, BookRight::Map);
    EXPECT(st.prev_right == BookRight::SaveLoad);   // SaveLoad is stored
}

GOC_TEST(capfix_right_stash_is_untouched_when_the_right_page_does_not_change_0x416219) {
    book::BookState st;
    book::BookConfirm cf;
    st.left_mode = BookLeft::Gang;
    st.right_mode = BookRight::Map;
    st.prev_right = BookRight::Hoods;
    book::set_pages(st, cf, BookLeft::Keep, BookRight::Map);        // same page
    EXPECT(st.prev_right == BookRight::Hoods);
    book::set_pages(st, cf, BookLeft::SaveLoad, BookRight::Map);    // left only
    EXPECT(st.prev_right == BookRight::Hoods);
    EXPECT(st.right_mode == BookRight::Map);
}

// The newspaper's close is setMode(1, 1) (0x5E4500 case 0xb, id 100): the right half comes back
// from the stash, which now holds the Map the paper was opened over.
GOC_TEST(capfix_newspaper_close_restores_the_map_it_was_opened_over_0x5E4500) {
    book::BookState st;
    book::BookConfirm cf;
    st.left_mode = BookLeft::Gang;
    st.right_mode = BookRight::Map;
    st.prev_right = BookRight::Personnel;   // an earlier visit
    book::set_pages(st, cf, BookLeft::News, BookRight::Blank);
    EXPECT(st.right_mode == BookRight::Blank);
    book::set_pages(st, cf, BookLeft::Restore, BookRight::Restore);
    EXPECT(st.left_mode == BookLeft::Gang);
    EXPECT(st.right_mode == BookRight::Map);
}

// Restore resolves before the stash (read +288, then @0x416219 writes it): after a
// restore the stash holds the page just left.
GOC_TEST(capfix_restore_swaps_the_stash_0x414BA0) {
    book::BookState st;
    book::BookConfirm cf;
    st.left_mode = BookLeft::Gang;
    st.right_mode = BookRight::Hoods;
    st.prev_right = BookRight::Map;
    book::set_pages(st, cf, BookLeft::Keep, BookRight::Restore);
    EXPECT(st.right_mode == BookRight::Map);
    EXPECT(st.prev_right == BookRight::Hoods);
}
