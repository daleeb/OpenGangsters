// L48 (ui_book LAY-1..LAY-8): the book's hit boxes and layouts on retail's own
// records (0x62A6C0 / 0x62A940 / 0x62ACA0 -> 0x6A1420; ui_book-13 / ui_book-14 specs).
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "game/ui/book/court_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/book/text_box.h"
#include "game/ui/book_layout.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::game::ui::PageSpace;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;
using goc::game::ui::WidgetRect;
using rev3::BookRig;
using rev3::find_widget;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

bool is_rect(const Widget* w, int x, int y, int ww, int h) {
    return w != nullptr && w->rect.x == x && w->rect.y == y && w->rect.w == ww && w->rect.h == h;
}
bool is_rect(const Widget* w, const PageSpace& ps, int cx, int cy, int ww, int h) {
    return is_rect(w, ps.ox + cx, ps.oy + cy, ww, h);
}

}  // namespace

// LAY-2 (0x58F100, record + hotspot): both curls on the rung's own face, tested before the tab
// strips and every page, and out of the tail. Merge-55 re-pin (lane/w51l50, 0x58F100):
// the curls are no kCurlId widgets any more - the bottom one is widget 400 only while planning and the
// top one is the Help toggle answered by help_live / help_click - so the geometry is read through those.
GOC_TEST(w51l48_curls_are_the_retail_boxes_and_come_first) {
    BookRig r("w51l48a");
    if (!r.load()) { std::printf(kSkip); return; }
    const PageSpace p6 = ui::page_space(640, 480), p8 = ui::page_space(1024, 768);
    r.st.left_mode = ui::BookLeft::Gang;
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    EXPECT(r.world.planning());
    for (const PageSpace* ps : {&p6, &p8}) {
        WidgetList curls, tail;
        r.screen->chrome.curls().layout(*ps, curls);
        r.screen->chrome.tail().layout(*ps, tail);
        EXPECT(find_widget(tail, book::kCurlId) == nullptr);
        EXPECT(find_widget(tail, book::kHitStreetsId) == nullptr);
        EXPECT_EQ(curls.size(), static_cast<std::size_t>(1));
        const Widget* bot = find_widget(curls, book::kHitStreetsId);
        EXPECT(bot != nullptr);
        if (ps == &p6) {
            EXPECT(is_rect(bot, *ps, 600, 427, 41, 53));   // fr123 hot (1,0)
        } else {
            EXPECT(is_rect(bot, *ps, 748, 542, 52, 58));
        }
    }
    // The 640 masks: (597, 0) is an opaque pixel of the top curl (fr121 hot (-1,0)), the old 42-wide
    // box's extra column is not; the bottom curl's top-left triangle is transparent (mask rows
    // 427..434 are empty except (600,427)).
    EXPECT(r.screen->chrome.help_live(p6, static_cast<float>(p6.ox + 597), static_cast<float>(p6.oy + 0)));
    EXPECT(!r.screen->chrome.help_live(p6, static_cast<float>(p6.ox + 639), static_cast<float>(p6.oy + 10)));
    WidgetList c6;
    r.screen->chrome.curls().layout(p6, c6);
    EXPECT(c6.at(p6.ox + 610, p6.oy + 430) == nullptr);
}

// LAY-1 (0x62A940, GL1): the eight tabs + the plate, retail's inclusive boxes; an empty tab only clicks;
// Resources gates on +15184.
GOC_TEST(w51l48_roster_tabs_are_the_strip_hit) {
    BookRig r("w51l48b");
    if (!r.load()) { std::printf(kSkip); return; }
    EXPECT(r.st.roster.size() >= 3);
    if (r.st.roster.size() < 3) return;
    r.st.left_mode = ui::BookLeft::Gang;
    const PageSpace p6 = ui::page_space(640, 480), p8 = ui::page_space(1024, 768);
    WidgetList t6, t8;
    r.screen->chrome.tail().layout(p6, t6);
    r.screen->chrome.tail().layout(p8, t8);
    for (int i = 0; i < 7; ++i)
        EXPECT(is_rect(find_widget(t6, book::kRosterId0 + i), p6, 16, 47 + 52 * i, 29, 53));
    EXPECT(is_rect(find_widget(t6, book::kRosterId0 + 7), p6, 16, 411, 29, 46));
    EXPECT(is_rect(find_widget(t6, book::kRosterPlateId), p6, 11, 41, 34, 416));
    const int y8[8] = {52, 116, 182, 247, 312, 377, 442, 507};
    for (int i = 0; i < 8; ++i)
        EXPECT(is_rect(find_widget(t8, book::kRosterId0 + i), p8, 13, y8[i], 44, 64));
    EXPECT(is_rect(find_widget(t8, book::kRosterPlateId), p8, 11, 48, 46, 533));
    // Press points: the shared row (16, 99) is tab 0's at 640 (lower index wins); the plate gap at
    // 1024 (canvas (20, 181)) is the swallow; canvas x 57 is off the plate.
    EXPECT(t6.at(p6.ox + 20, p6.oy + 99)->id == book::kRosterId0);
    EXPECT(t8.at(p8.ox + 20, p8.oy + 181)->id == book::kRosterPlateId);
    EXPECT(t8.at(p8.ox + 57, p8.oy + 130) == nullptr);
    // An empty tab (5 of a short roster) only clicks.
    r.st.roster.resize(3);
    r.st.roster_sel = 1;
    r.cues.rows.clear();
    WidgetList g;
    r.screen->chrome.tail().layout(p8, g);
    const Widget* empty = find_widget(g, book::kRosterId0 + 5);
    EXPECT(empty != nullptr && empty->live && empty->on_click);
    if (empty && empty->on_click) empty->on_click();
    EXPECT_EQ(r.st.roster_sel, 1);
    EXPECT_EQ(r.cues.rows.size(), static_cast<std::size_t>(1));
    // Resources: no strip while the target is not the lieutenant (+15184 != 0); with it the empty
    // tabs are state 2 (11: no sound, cursor 9).
    book::ResourcesPage::enter_weapons(r.st, r.confirm);
    r.st.res_target = 1;
    WidgetList rs;
    r.screen->chrome.tail().layout(p6, rs);
    EXPECT(find_widget(rs, book::kRosterId0) == nullptr);
    r.st.res_target = 0;
    WidgetList rs0;
    r.screen->chrome.tail().layout(p6, rs0);
    const Widget* dead = find_widget(rs0, book::kRosterId0 + 5);
    EXPECT(dead != nullptr && !dead->live && !dead->on_click);
}

// LAY-7 / LAY-8: the bookmark clips on their strip record, state 2 with no lieutenant.
GOC_TEST(w51l48_bookmarks_are_the_strip_hit_and_dead_clips_swallow) {
    BookRig r("w51l48c");
    if (!r.load()) { std::printf(kSkip); return; }
    r.st.left_mode = ui::BookLeft::Gang;
    const PageSpace p6 = ui::page_space(640, 480), p8 = ui::page_space(1024, 768);
    WidgetList t6, t8;
    r.screen->chrome.tail().layout(p6, t6);
    r.screen->chrome.tail().layout(p8, t8);
    EXPECT(is_rect(find_widget(t6, book::kBmVehId), p6, 264, 370, 29, 29));
    EXPECT(is_rect(find_widget(t6, book::kBmWpnId), p6, 264, 402, 29, 29));
    EXPECT(is_rect(find_widget(t8, book::kBmVehId), p8, 328, 460, 40, 40));
    EXPECT(find_widget(t8, book::kBmPlateId) != nullptr);
    // The inclusive edge: canvas (291, 365) on 640 is clip 0 (the old half-open rect ended at 290).
    const Widget* pool = find_widget(t6, book::kBmPoolId);
    if (pool) EXPECT(t6.at(p6.ox + 291, p6.oy + 365)->id == book::kBmPoolId);
    // No lieutenant: 740 / 741 are state 2, laid out dead (swallow, cursor 9).
    r.st.roster.clear();
    WidgetList e;
    r.screen->chrome.tail().layout(p8, e);
    const Widget* veh = find_widget(e, book::kBmVehId);
    const Widget* wpn = find_widget(e, book::kBmWpnId);
    EXPECT(veh != nullptr && !veh->live && !veh->on_click);
    EXPECT(wpn != nullptr && !wpn->live && !wpn->on_click);
}

// LAY-3 / LAY-4: the gang page's card buttons and toggles on their records' fr0 faces; REPORTS first;
// no ORDERS without a lieutenant.
GOC_TEST(w51l48_gang_buttons_and_toggles_are_the_record_faces) {
    BookRig r("w51l48d");
    if (!r.load()) { std::printf(kSkip); return; }
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    const PageSpace p6 = ui::page_space(640, 480), p8 = ui::page_space(1024, 768);
    WidgetList g6, g8;
    r.screen->gang.layout(p6, g6);
    r.screen->gang.layout(p8, g8);
    EXPECT(is_rect(find_widget(g6, book::kTogReportsId), p6, 268, 42, 29, 28));
    EXPECT(is_rect(find_widget(g6, book::kTogOrdersId), p6, 243, 41, 29, 29));
    EXPECT(is_rect(find_widget(g8, book::kTogReportsId), p8, 337, 50, 37, 37));
    EXPECT(is_rect(find_widget(g8, book::kTogOrdersId), p8, 306, 49, 36, 39));
    // The overlap (640 x 268..271) is REPORTS'.
    const Widget* hit = g6.at(p6.ox + 270, p6.oy + 50);
    EXPECT(hit != nullptr && hit->id == book::kTogReportsId);
    EXPECT(g6.at(p6.ox + 270, p6.oy + 50)->id == book::kTogReportsId);
    // Card buttons: 640 fr6 28x25 then 26x25; 1024 fr6 38x34 then 37x34.
    EXPECT(is_rect(find_widget(g6, book::kCardBtnId0), p6, 54, 132, 28, 25));
    EXPECT(is_rect(find_widget(g6, book::kCardBtnId0 + 1), p6, 85, 132, 26, 25));
    EXPECT(is_rect(find_widget(g8, book::kCardBtnId0), p8, 62, 165, 38, 34));
    EXPECT(is_rect(find_widget(g8, book::kCardBtnId0 + 1), p8, 101, 165, 37, 34));
    // Canvas (97, 180) at 1024 (fr6 col 35 row 15, opaque) reaches the Sack button.
    const Widget* sack = g8.at(p8.ox + 97, p8.oy + 180);
    EXPECT(sack != nullptr && sack->id == book::kCardBtnId0);
    // No lieutenant: ORDERS is state 2 - no widget, the press falls through.
    r.st.roster.clear();
    WidgetList e;
    r.screen->gang.layout(p8, e);
    EXPECT(find_widget(e, book::kTogOrdersId) == nullptr);
    EXPECT(find_widget(e, book::kTogReportsId) != nullptr);
    for (int i = 0; i < 5; ++i) EXPECT(find_widget(e, book::kCardBtnId0 + i) == nullptr);
}

// LAY-7: the hire arrows' record (fr7 / fr10 at record + hotspot).
GOC_TEST(w51l48_hire_arrows_are_the_record_faces) {
    BookRig r("w51l48e");
    if (!r.assets_ok) { std::printf(kSkip); return; }
    const PageSpace p6 = ui::page_space(640, 480), p8 = ui::page_space(1024, 768);
    const auto& a = r.assets;
    const auto u6 = book::piece_hit(p6, book::book_bank(a, false, a.mg_spres), book::kBHireUp,
                                    book::kHireUpFr, ui::PageRect{584, 188, 27, 46});
    const auto d6 = book::piece_hit(p6, book::book_bank(a, false, a.mg_spres), book::kBHireDown,
                                    book::kHireDownFr, ui::PageRect{584, 244, 27, 46});
    EXPECT(u6.rect.x == p6.ox + 579 && u6.rect.y == p6.oy + 188 && u6.rect.w == 27 && u6.rect.h == 46);
    EXPECT(d6.rect.x == p6.ox + 579 && d6.rect.y == p6.oy + 244 && d6.rect.w == 27 && d6.rect.h == 46);
    const auto u8 = book::piece_hit(p8, book::book_bank(a, true, a.mg_spres), book::kBHireUp,
                                    book::kHireUpFr, ui::PageRect{584, 188, 27, 46});
    const auto d8 = book::piece_hit(p8, book::book_bank(a, true, a.mg_spres), book::kBHireDown,
                                    book::kHireDownFr, ui::PageRect{584, 244, 27, 46});
    EXPECT(u8.rect.x == p8.ox + 723 && u8.rect.y == p8.oy + 163 && u8.rect.w == 24 && u8.rect.h == 57);
    EXPECT(d8.rect.x == p8.ox + 723 && d8.rect.y == p8.oy + 232 && d8.rect.w == 24 && d8.rect.h == 59);
}

// LAY-6: the retail text widget wraps at a word boundary, never truncates, never ".."; a word wider
// than the box widens it by 10.
GOC_TEST(w51l48_text_box_wraps_and_widens_never_truncates) {
    const auto m = [](const std::string& s) { return static_cast<int>(s.size()) * 6; };
    const auto a = book::text_box_layout(m, "aaaa bbbb cccc dddd", 60, 10);   // 10 chars per line
    EXPECT_EQ(a.lines.size(), static_cast<std::size_t>(2));
    EXPECT(a.lines[0] == "aaaa bbbb" && a.lines[1] == "cccc dddd");
    for (const std::string& l : a.lines) EXPECT(l.find("..") == std::string::npos);
    const auto fit = book::text_box_layout(m, "aaaa bbbb cccc dddd", 200, 10);
    EXPECT_EQ(fit.lines.size(), static_cast<std::size_t>(1));
    // A 30-glyph word in a 40 px box widens in 10-px steps to the smallest that fits (180).
    const auto w = book::text_box_layout(m, std::string(30, 'x'), 40, 10);
    EXPECT_EQ(w.lines.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(w.width, 180);
}

// LAY-5: the Most Wanted's per-slot text records and the page corner.
GOC_TEST(w51l48_most_wanted_records_and_corner) {
    BookRig r("w51l48f");
    if (!r.load()) { std::printf(kSkip); return; }
    // 0x7A8770: only the 640 slot-1 surname breaks the 69 pitch; widths by slot.
    EXPECT_EQ(book::kWantedText[1][2].b.y6, 159);
    EXPECT_EQ(book::kWantedText[4][0].w6, 141);
    EXPECT_EQ(book::kWantedText[3][2].w6, 114);
    for (int i = 0; i < 6; ++i)
        for (int k = 0; k < 3; ++k) {
            EXPECT_EQ(book::kWantedText[i][k].b.x8, 569);
            EXPECT_EQ(book::kWantedText[i][k].w8, 146);
            EXPECT_EQ(book::kWantedText[i][k].b.y8, 69 + 86 * i + (k == 0 ? 0 : k == 1 ? 19 : 39));
        }
    const PageSpace p6 = ui::page_space(640, 480), p8 = ui::page_space(1024, 768);
    r.st.left_mode = ui::BookLeft::Lawyer;
    r.st.right_mode = ui::BookRight::Court;
    r.st.law_report = 0;
    WidgetList c6, c8;
    r.screen->court.layout(p6, c6);
    r.screen->court.layout(p8, c8);
    EXPECT(is_rect(find_widget(c6, book::kMwCornerId), p6, 578, 40, 22, 21));
    EXPECT(is_rect(find_widget(c8, book::kMwCornerId), p8, 718, 48, 29, 25));
    // Only while the right page is 8.
    r.st.right_mode = ui::BookRight::Map;
    WidgetList none;
    r.screen->court.layout(p6, none);
    EXPECT(none.empty());
}
