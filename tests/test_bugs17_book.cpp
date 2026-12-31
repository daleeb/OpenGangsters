// The planning book bugs of the 1.6 review (B102).
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

#include "game/ui/book/diplomacy_page.h"
#include "core/orders/orders.h"
#include "game/frame_context.h"
#include "platform/sdl/sdl_platform.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/captions.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/book/spread_chrome.h"
#include "game/ui/verb_picker.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;
using rev3::BookRig;
using rev3::PageSpace;
using rev3::press;
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;

constexpr const char* kSkip = "  (skipped: install or Scene1 absent)\n";

struct Shot {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Shot(int w, int h) : fc{fb, cam, 1, sel} {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{1, 2, 3, 255});
    }
};

std::size_t rival_of(BookRig& r, int tag) {
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang >= 0 && all[i].gang != r.human() &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

int differing(const std::vector<goc::assets::Rgba>& a, const std::vector<goc::assets::Rgba>& b) {
    int n = 0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (a[i].r != b[i].r || a[i].g != b[i].g || a[i].b != b[i].b) ++n;
    return n;
}

bool has(rev3::BookRig& r, const PageSpace& ps, int id) {
    rev3::WidgetList wl;
    r.screen->gang.layout(ps, wl);
    return rev3::find_widget(wl, id) != nullptr;
}

// One of the gang's hoods as its accountant (26) or lawyer (27).
std::size_t retain(BookRig& r, int tag) {
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    const int h = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h && all[i].raw_tag == 29) {
            r.ent(i).raw_tag = static_cast<std::uint8_t>(tag);
            auto& gd = gangs[static_cast<std::size_t>(h)];
            (tag == 26 ? gd.accountant_index1 : gd.attorney_index1) = static_cast<std::uint32_t>(i) + 1;
            return i;
        }
    return SIZE_MAX;
}
}  // namespace

// B97: the report's strip is on every right page while the gang page is on the left (0x471280),
// so the buttons that take the press (0x58FE00 asks them first) are the ones to be seen.
GOC_TEST(b97_the_reports_buttons_show_over_the_hoods_page) {
    BookRig r("b97");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Hoods;
    r.st.news = false;
    r.st.report_tab = -1;
    const auto strip = [&] {
        Shot s(640, 480);
        r.screen->draw(s.fc);
        rev3::WidgetList wl;
        r.st.report_tab = 2;   // the strip's places, whatever is open
        r.screen->gang.layout(ps, wl);
        std::vector<goc::assets::Rgba> px;
        const auto* w = rev3::find_widget(wl, book::kRepStripId0);
        EXPECT(w != nullptr);
        if (w)
            for (int y = 0; y < w->rect.h; ++y)
                for (int x = 0; x < w->rect.w; ++x)
                    px.push_back(s.fb.px[static_cast<std::size_t>(w->rect.y + y) * 640 +
                                         static_cast<std::size_t>(w->rect.x + x)]);
        return px;
    };
    const auto none = strip();
    r.st.report_tab = 2;
    const auto deaths = strip();
    r.st.report_tab = 4;
    const auto prisoners = strip();
    EXPECT(differing(none, deaths) > 100);
    EXPECT(differing(none, prisoners) > 100);
    std::printf("  shown over the page: %d and %d pixels, %d between the two\n", static_cast<int>(differing(none, deaths)),
                static_cast<int>(differing(none, prisoners)), static_cast<int>(differing(deaths, prisoners)));
}

// B98: 0x4AEC50 opens the order of the card itself for editing (0x4066E0, then 0x5B5340).
GOC_TEST(b98_edit_order_opens_the_order_on_the_card) {
    BookRig r("b98");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    const auto h = static_cast<std::uint32_t>(r.human());
    const std::size_t row = r.roster_row_with_tag(28);
    EXPECT(r.world.planning() && row != SIZE_MAX);
    if (!r.world.planning() || row == SIZE_MAX) return;
    const auto lead = static_cast<std::uint32_t>(r.st.roster[row]);
    const auto& es = r.world.week_plan(h).entries;
    const auto book_one = [&](std::uint32_t unit, OrderKind k, int c, int rr, std::uint32_t target1 = 0) {
        goc::core::Order o;
        o.kind = k;
        o.dest_col = static_cast<std::uint16_t>(c);
        o.dest_row = static_cast<std::uint16_t>(rr);
        o.target_index1 = target1;
        o.crew = 1;
        EXPECT(r.cmd.plan_book_dup({h, unit, o}).ok);
    };
    book_one(lead, OrderKind::GoTo, 40, 40);
    book_one(lead, OrderKind::GuardPosition, 60, 60);
    r.st.roster_sel = row == 0 && r.st.roster.size() > 1 ? 1 : 0;
    r.st.report_tab = 0;
    r.st.report_idx = 1;
    EXPECT(press(r.screen->gang, ps, book::kRepEditId));
    EXPECT(r.st.book_open);
    EXPECT_EQ(r.st.report_tab, -1);
    EXPECT_EQ(r.st.roster_sel, static_cast<int>(row));
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::GuardPosition));
    EXPECT(r.st.target_staged);
    EXPECT_EQ(static_cast<int>(r.st.target_fc), 60);
    EXPECT_EQ(es.size(), static_cast<std::size_t>(1));   // the edited order is off the plan
    if (es.size() == 1) EXPECT(es[0].order.kind == OrderKind::GoTo);

    // The accountant's Audit opens on his own page (setMode(7, 2)), the lawyer's on his (setMode(8, 2)).
    const std::size_t acc = retain(r, 26);
    EXPECT(acc != SIZE_MAX);
    if (acc == SIZE_MAX) return;
    book_one(static_cast<std::uint32_t>(acc), OrderKind::Audit, 0xFFFF, 0xFFFF, lead + 1);
    book::drop_job_card(r.st);
    r.st.book_open = false;
    r.st.report_tab = 0;
    r.st.report_idx = 1;
    EXPECT(press(r.screen->gang, ps, book::kRepEditId));
    EXPECT(r.st.left_mode == BookLeft::Accountant);
    EXPECT_EQ(r.st.acct_strip, book::BookState::kAcctStripOrders);
    EXPECT(r.st.acct_card);
    EXPECT_EQ(r.st.acct_card_target, static_cast<std::size_t>(lead));
    EXPECT_EQ(es.size(), static_cast<std::size_t>(1));

    const std::size_t law = retain(r, 27);
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    goc::core::Order b;
    b.kind = OrderKind::BribeOfficial;
    b.bkind = 0x21;   // the chief
    EXPECT(r.cmd.plan_book_dup({h, static_cast<std::uint32_t>(law), b}).ok);
    book::set_pages(r.st, r.confirm, BookLeft::Gang, BookRight::Map, true);
    r.st.report_tab = 0;
    r.st.report_idx = 1;
    EXPECT(press(r.screen->gang, ps, book::kRepEditId));
    EXPECT(r.st.left_mode == BookLeft::Lawyer);
    EXPECT(r.st.law_orders);
    EXPECT_EQ(r.st.law_order, 0);
    EXPECT_EQ(r.st.law_pick, 1);
    EXPECT_EQ(es.size(), static_cast<std::size_t>(1));
}

// B99: 0x4AF560 books the node's own order copy again, for the selected lieutenant; no card opens.
GOC_TEST(b99_retry_order_books_the_failed_order_as_it_was) {
    BookRig r("b99");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    const auto h = static_cast<std::uint32_t>(r.human());
    const std::size_t row = r.roster_row_with_tag(28);
    EXPECT(r.world.planning() && row != SIZE_MAX);
    if (!r.world.planning() || row == SIZE_MAX) return;
    const std::size_t lead = r.st.roster[row];
    r.st.roster_sel = static_cast<int>(row);
    // What the last card had.
    r.st.opt_priority = r.st.opt_wait = true;
    r.st.opt_crew = r.st.opt_crew_cap = 4;
    const auto& es = r.world.week_plan(h).entries;
    goc::core::Order o;
    o.kind = OrderKind::GuardLocation;
    o.dest_col = 50;
    o.dest_row = 51;
    o.flags = goc::core::kOrderReport | goc::core::kOrderWeeklyRepeat;
    o.set_phase(3);
    o.crew = 2;
    const auto file = [&](const goc::core::Order& f) {
        r.world.orders().log_order_result(lead, r.ent(lead), f.kind, f.dest_col, f.dest_row,
                                          goc::core::kResultFailed, {}, f.target_index1, &f.area, f.serial, true,
                                          goc::core::order_terms(f));
    };
    file(o);
    r.st.report_tab = 1;
    r.st.report_idx = 0;
    EXPECT(press(r.screen->gang, ps, book::kRepRetryId));
    EXPECT_EQ(es.size(), static_cast<std::size_t>(1));
    if (es.size() != 1) return;
    EXPECT_EQ(es[0].unit_index1, static_cast<std::uint32_t>(lead) + 1);
    EXPECT(es[0].order.kind == OrderKind::GuardLocation);
    EXPECT_EQ(static_cast<int>(es[0].order.dest_col), 50);
    EXPECT_EQ(static_cast<int>(es[0].order.crew), 2);
    EXPECT_EQ(es[0].order.flags & (goc::core::kTermFlags | goc::core::kOrderPhaseMask),
              static_cast<std::uint32_t>(goc::core::kOrderWeeklyRepeat));
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT(!r.st.book_open);
    EXPECT_EQ(r.st.report_tab, 1);

    // Pressed again: the question about an order he already has (0x5671B0); No takes it off again.
    EXPECT(press(r.screen->gang, ps, book::kRepRetryId));
    EXPECT(r.confirm.active);
    EXPECT_EQ(es.size(), static_cast<std::size_t>(2));
    if (r.confirm.active) {
        const auto no = r.confirm.on_no;
        r.confirm = book::BookConfirm{};
        no();
    }
    EXPECT_EQ(es.size(), static_cast<std::size_t>(1));

    // A Set Up Business comes back with its type, its way in and its price.
    goc::core::Order s;
    s.kind = OrderKind::SetUpBusiness;
    s.dest_col = 52;
    s.dest_row = 53;
    s.setup_mode = 1;
    s.bkind = 4;
    s.money = 500;
    file(s);
    r.st.report_idx = 1;
    EXPECT(has(r, ps, book::kRepRetryId));
    r.refusals.clear();
    EXPECT(press(r.screen->gang, ps, book::kRepRetryId));
    EXPECT(es.size() == 2 || !r.refusals.empty());   // booked, or refused by the team's own check
    if (es.size() == 2) {
        EXPECT(es[1].order.kind == OrderKind::SetUpBusiness);
        EXPECT_EQ(static_cast<int>(es[1].order.setup_mode), 1);
        EXPECT_EQ(static_cast<int>(es[1].order.bkind), 4);
        EXPECT_EQ(es[1].order.money, 500);
    }
    // A save from before v308 does not know the type: no Retry.
    r.world.orders().log_order_result(lead, r.ent(lead), OrderKind::SetUpBusiness, 54, 55, goc::core::kResultFailed);
    r.st.report_idx = 2;
    EXPECT(!has(r, ps, book::kRepRetryId));
}

// B100: 0x601390, the kidnapped bit first; the plate is empty again once he is free.
GOC_TEST(b100_a_kidnapped_lieutenant_sits_on_the_chair) {
    BookRig r("b100");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    const std::size_t row = r.roster_row_with_tag(28);
    const std::size_t rival = rival_of(r, 28);
    EXPECT(row != SIZE_MAX && rival != SIZE_MAX);
    if (row == SIZE_MAX || rival == SIZE_MAX) return;
    const std::size_t lead = r.st.roster[row];
    r.st.roster_sel = static_cast<int>(row);
    const auto shot = [&] {
        Shot s(640, 480);
        r.screen->gang.draw(book::BookPaint{s.fb, ps, r.assets}, -1.0f, -1.0f);
        std::vector<goc::assets::Rgba> px;
        const int x0 = ps.BX(ui::kBCaptivity), y0 = ps.BY(ui::kBCaptivity);
        for (int y = 0; y < 30; ++y)
            for (int x = 0; x < 30; ++x)
                px.push_back(s.fb.px[static_cast<std::size_t>(y0 + y) * 640 + static_cast<std::size_t>(x0 + x)]);
        return px;
    };
    const auto free_man = shot();
    r.ent(lead).arrested = true;
    const auto jailed = shot();
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(rival) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(lead) + 1;
    ab.held = true;
    r.world.orders().abductions_mutable().push_back(ab);
    const auto kidnapped = shot();
    r.ent(lead).arrested = false;
    r.world.orders().abductions_mutable().back().status = 1;   // let go
    const auto let_go = shot();
    EXPECT(differing(free_man, jailed) > 0);
    EXPECT(differing(jailed, kidnapped) > 0);
    EXPECT_EQ(differing(free_man, let_go), 0);
}

// B101: the Bribe Officials card takes its clipboard down with it (0x5B1B60(0) -> 0x405A24(0)).
GOC_TEST(b101_the_bribe_cards_clipboard_goes_with_it) {
    BookRig r("b101");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    if (retain(r, 27) == SIZE_MAX) return;
    book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map, true);
    for (int way = 0; way < 2; ++way) {
        EXPECT(press(r.screen->lawyer, ps, book::kLawTogOrdersId));
        EXPECT(press(r.screen->lawyer, ps, book::kLawOrderId0));
        EXPECT(r.st.cb.open);
        EXPECT(press(r.screen->lawyer, ps, way == 0 ? book::kLawCancelId : book::kLawTogReportsId));
        EXPECT_EQ(r.st.law_order, -1);
        EXPECT(!r.st.cb.open);
    }
}

// B83: the clipboard of the Audit card goes with the card, however the card is left.
GOC_TEST(b83_the_audit_cards_clipboard_goes_with_it) {
    BookRig r("b83");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    if (retain(r, 26) == SIZE_MAX) return;
    book::set_pages(r.st, r.confirm, BookLeft::Accountant, BookRight::Map, true);
    for (int way = 0; way < 2; ++way) {
        if (r.st.acct_strip != book::BookState::kAcctStripOrders) EXPECT(press(r.screen->accountant, ps, book::kAcctOrdersTogId));
        EXPECT(press(r.screen->accountant, ps, book::kAcctAuditOrderId));
        EXPECT(r.st.acct_card && r.st.cb.open);
        EXPECT(press(r.screen->accountant, ps, way == 0 ? book::kAcctCardCancelId : book::kAcctReportsTogId));
        EXPECT(!r.st.acct_card);
        EXPECT(!r.st.cb.open);
    }
}

// B85: the week's book is built anew (0x5FC8F0 -> 0x74E8D0): no offer of last week is left, no tab of a dead snitch.
GOC_TEST(b85_a_new_week_has_no_old_offer) {
    BookRig r("b85");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    r.st.dip_gang = 6;
    r.st.dip_snitch = 0;
    r.st.dip_price = 100;
    r.st.dip_unattached = r.st.dip_list = true;
    r.st.dip_tray = 1;
    r.st.dip_scroll = 8;
    r.st.dip_tab_spy = {4000000, 4000001, 4000002};
    book::diplomacy_begin(r.st, r.world);
    EXPECT_EQ(r.st.dip_gang, r.human());
    EXPECT_EQ(r.st.dip_snitch, -1);
    EXPECT_EQ(r.st.dip_price, 0);
    EXPECT(!r.st.dip_unattached && !r.st.dip_list);
    EXPECT_EQ(r.st.dip_tray, 0);
    EXPECT_EQ(r.st.dip_scroll, 0);
    const auto& all = r.world.entities().all();
    for (const std::uint32_t spy1 : r.st.dip_tab_spy) EXPECT(spy1 == 0 || (spy1 <= all.size() && all[spy1 - 1].alive));
}

// B84 and GitHub issue 12: the fifth tab (the white hat) lists the hoods you know who belong to no gang, and their cards
// stand on the right page.
GOC_TEST(b84_the_white_hat_tab_shows_the_hoods_without_a_gang) {
    BookRig r("b84");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    book::reset_session(r.st);
    r.st.open = true;
    r.st.left_mode = BookLeft::Diplomacy;
    r.st.right_mode = BookRight::Diplomacy;
    r.st.dip_gang = r.human();
    auto& all = r.world.entities_mutable().all_mutable();
    const auto bit = static_cast<std::uint8_t>(1u << r.human());
    std::vector<std::size_t> three;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive || all[i].gang >= 0 || all[i].raw_tag != 29) continue;
        all[i].identity_known_mask &= static_cast<std::uint8_t>(~bit);
        if (three.size() == 3 || all[i].detached) continue;
        all[i].identity_known_mask |= bit;   // what the informant tells
        three.push_back(i);
    }
    EXPECT_EQ(three.size(), std::size_t{3});
    EXPECT(press(r.screen->diplomacy, ps, book::kDiploTabId0 + 4));
    const auto rows = book::clipboard_diplomacy_rows(r.bx());
    auto cards = r.screen->diplomacy.card_rows();
    std::sort(cards.begin(), cards.end());
    EXPECT_EQ(rows.size(), std::size_t{3});
    EXPECT(cards == three);
    for (const auto i : three) {
        const std::string name = r.wq->person_line(i);
        const std::string last = name.substr(name.rfind(' ') + 1);
        EXPECT(std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row.text.find(last) != std::string::npos; }));
    }
    // The names are drawn: the rows' part of the page is not what it is without them.
    rev3::WidgetList wl;
    r.screen->diplomacy.layout(ps, wl);
    const auto* first = rev3::find_widget(wl, book::kClipRowId0);
    EXPECT(first != nullptr);
    if (!first) return;
    const auto shot = [&] {
        Shot s(640, 480);
        r.screen->diplomacy.draw(book::BookPaint{s.fb, ps, r.assets}, -1.0f, -1.0f);
        return s.fb.px;
    };
    const auto with = shot();
    for (const auto i : three) all[i].identity_known_mask &= static_cast<std::uint8_t>(~bit);
    const auto without = shot();
    int drawn = 0;
    for (int y = first->rect.y; y < first->rect.y + first->rect.h; ++y)
        for (int x = first->rect.x; x < first->rect.x + first->rect.w; ++x) {
            const auto k = static_cast<std::size_t>(y) * 640 + static_cast<std::size_t>(x);
            drawn += with[k].r != without[k].r || with[k].g != without[k].g || with[k].b != without[k].b;
        }
    std::printf("  %zu rows, %zu cards, %d points of the first name\n", rows.size(), cards.size(), drawn);
    EXPECT(drawn > 20);
}

// B87: 0x50F050 on page 14: the buildings of the row's name light on the map, and one alone moves it there.
GOC_TEST(b87_a_building_of_the_list_shows_on_the_map) {
    BookRig r("b87");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Diplomacy;
    r.st.right_mode = BookRight::Map;
    r.st.dip_gang = r.human();
    r.st.dip_list = true;
    r.st.dip_tray = 1;
    const auto rows = book::clipboard_diplomacy_rows(r.bx());
    EXPECT(!rows.empty());
    int moved = 0;
    for (int i = 0; i < static_cast<int>(rows.size()) && i < 11; ++i) {
        r.st.map_cx = r.st.map_cy = 1;
        r.st.cb.highlight.clear();
        EXPECT(press(r.screen->diplomacy, ps, book::kClipRowId0 + i));
        const auto lit = std::count(r.st.cb.highlight.begin(), r.st.cb.highlight.end(), 1);
        EXPECT(lit > 0);
        EXPECT_EQ(r.st.dip_place, rows[static_cast<std::size_t>(i)].text);
        moved += r.st.map_cx != 1 || r.st.map_cy != 1;
    }
    EXPECT(moved > 0);
    std::printf("  %d rows, the map moved for %d\n", static_cast<int>(rows.size()), moved);
}

// B102: 0x5B85F0: one target. A person picked on the clipboard takes the place of the marked area.
GOC_TEST(b102_a_picked_person_replaces_the_marked_area) {
    BookRig r("b102");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    const std::size_t rival = rival_of(r, 29);
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    r.ent(rival).identity_known_mask |= static_cast<std::uint8_t>(1u << r.human());
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    r.st.order_pending = static_cast<int>(OrderKind::IntimidatePerson);
    r.st.book_open = true;
    book::clipboard_open(r.bx());
    r.st.area_sel.assign(static_cast<std::size_t>(r.world.grid()->fine_width()) * r.world.grid()->fine_height(), 0);
    r.st.area_sel[1000] = r.st.area_sel[1001] = 1;
    book::ClipRow row;
    row.ent = rival;
    row.text = "x";
    r.st.cb.rows = {row};
    r.st.cb.scroll = 0;
    EXPECT(press(r.screen->gang, ps, book::kClipRowId0));
    EXPECT(r.st.target_staged);
    EXPECT_EQ(r.st.target_victim, rival);
    EXPECT_EQ(std::count(r.st.area_sel.begin(), r.st.area_sel.end(), 1), 0);
}

// The long match test: an order that names a person keeps no newspaper or union number in a save, so its result must not
// remember one either (the copy loaded from the save was no longer the same as the game that went on).
GOC_TEST(b142_a_result_remembers_what_a_save_keeps) {
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BuyPremises;
    o.target_org = 7;
    EXPECT_EQ(static_cast<int>(goc::core::order_terms(o).target_org), 0);
    o.target_place = 1;
    EXPECT_EQ(static_cast<int>(goc::core::order_terms(o).target_org), 7);
}

GOC_TEST(rc18_diplomacy_changes_reach_the_planner_once_after_the_paper) {
    BookRig r("rc18_diplomacy");
    if (!r.load()) { std::printf(kSkip); return; }
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    EXPECT(r.human() == 0 && gangs.size() >= 4);
    if (r.human() != 0 || gangs.size() < 4) return;
    r.world.enter_planning();
    gangs[1].name = "Rival One";
    gangs[2].name = "Rival Two";
    gangs[1].stance[0] = goc::core::kStanceWar;
    gangs[2].stance[0] = goc::core::kStancePeace;
    book::diplomacy_begin(r.st, r.world);
    EXPECT(r.st.dip_changes.empty());
    gangs[0].stance[1] = goc::core::kStancePeace;
    gangs[2].stance[1] = goc::core::kStanceWar;
    book::diplomacy_begin(r.st, r.world);
    EXPECT(r.st.dip_changes.empty());
    gangs[1].stance[0] = goc::core::kStanceCeaseFire;
    gangs[2].stance[0] = goc::core::kStanceWar;
    gangs[3].active = false;
    gangs[3].stance[0] = goc::core::kStanceAlliance;
    book::diplomacy_begin(r.st, r.world);
    EXPECT_EQ(r.st.dip_changes.size(), std::size_t{2});
    Shot s(640, 480);
    ui::DragLatch latch;
    goc::platform::InputFrame in{};
    r.st.news = true;
    const auto input = [&] { r.screen->input(s.fc, in, latch, r.drag); };
    input();
    EXPECT(!r.confirm.active);
    r.st.news = false;
    r.confirm.active = true;
    r.confirm.text = "Other dialog";
    input();
    EXPECT(r.confirm.text == "Other dialog");
    r.confirm = {};
    input();
    EXPECT(r.confirm.active && r.confirm.buttons == 0 && r.confirm.text == "DIPLOMACY");
    EXPECT(r.confirm.diplomacy_lines == std::vector<std::string>({"Rival One offered you a ceasefire!",
                                                               "Rival Two declared war on you!"}));
    EXPECT(r.st.dip_changes.empty());
    for (const int w : {640, 800, 1024}) {
        Shot snap(w, w * 3 / 4);
        r.screen->draw(snap.fc);
        const auto ps = ui::page_space(w, w * 3 / 4);
        const auto& ink = snap.fb.px[static_cast<std::size_t>(ps.Y(230)) * w + ps.X(185)];
        EXPECT(ink.r > 170 && ink.g > 160 && ink.b > 125);
    }
    r.confirm = {};
    input();
    EXPECT(!r.confirm.active);
    book::diplomacy_begin(r.st, r.world);
    EXPECT(r.st.dip_changes.empty());
    book::reset_session(r.st);
    gangs[1].stance[0] = goc::core::kStanceAlliance;
    book::diplomacy_begin(r.st, r.world);
    EXPECT(r.st.dip_changes.empty());
}

GOC_TEST(rc18_death_report_draws_the_logged_grave_on_both_maps) {
    BookRig r("rc18_grave");
    if (!r.load()) { std::printf(kSkip); return; }
    EXPECT(r.assets.hq_bank && r.assets.hq_bank->size() > 7);
    if (!r.assets.hq_bank || r.assets.hq_bank->size() <= 7) return;
    const auto& icon = (*r.assets.hq_bank)[7];
    const auto victim = rival_of(r, 29);
    EXPECT(victim != SIZE_MAX && !r.st.roster.empty());
    if (victim == SIZE_MAX || r.st.roster.empty()) return;
    auto& e = r.ent(victim);
    auto& log = r.world.orders();
    log.clear_dead_log();
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    r.st.book_open = false;
    r.st.map_layers = 0;
    r.st.report_tab = 2;
    r.st.report_gang = r.world.gangs()[static_cast<std::size_t>(e.gang)].colour_index;
    goc::core::DeadLogNode n;
    n.index1 = static_cast<std::uint32_t>(victim + 1);
    n.col = 71;
    n.row = 42;
    log.restore_dead_log_node(n);
    e.alive = false;
    e.fine_col = e.fine_row = 0xFFFF; // body has since been removed
    const auto ps = ui::page_space(640, 480);
    Shot s(640, 480);
    const auto draw = [&] {
        rev3::WidgetList wl;
        r.screen->gang.layout(ps, wl);
        r.screen->map.draw(book::BookPaint{s.fb, ps, r.assets}, -1.0f, -1.0f);
    };
    for (const int zoom : {ui::kBookMapPlanLevel, ui::kBookMapRoofLevel}) {
        r.st.map_zoom = zoom;
        r.st.rep_map_key = -1;
        draw();
        const auto pj = book::book_map_proj(r.st, ps, r.world.grid());
        const bool roof = zoom == ui::kBookMapRoofLevel;
        const int x0 = (roof ? 71 * 20 + icon.hotspot_x : 14 * 32 + 6) - pj.cam_x;
        const int y0 = (roof ? 42 * 20 + icon.hotspot_y : 8 * 32 + 6) - pj.cam_y;
        const auto matches = [&] {
            int opaque = 0;
            for (int y = 0; y < icon.h; ++y) for (int x = 0; x < icon.w; ++x) {
                const auto ink = icon.pixels[static_cast<std::size_t>(y) * icon.w + x];
                if (!ink.a) continue;
                if (x0 + x < 0 || y0 + y < 0 || x0 + x >= r.st.map.w || y0 + y >= r.st.map.h) return false;
                const auto px = r.st.map.px[static_cast<std::size_t>(y0 + y) * r.st.map.w + x0 + x];
                if (px.r != ink.r || px.g != ink.g || px.b != ink.b) return false;
                ++opaque;
            }
            return opaque > 0;
        };
        EXPECT(matches());
        const int selected = r.st.report_gang;
        EXPECT(press(r.screen->gang, ps, book::kRepStripId0 + (selected + 1) % 4));
        EXPECT_EQ(r.st.report_gang, selected);
        e.alive = true; // the same report cell for a deserter
        draw();
        EXPECT(!matches());
        e.alive = false;
        draw();
        EXPECT(matches());
        r.st.report_tab = -1;
        draw();
        EXPECT(!matches());
        r.st.report_tab = 2;
    }
    log.clear_dead_log();
    n.hidden = static_cast<std::uint8_t>(1u << r.human());
    log.restore_dead_log_node(n);
    draw();
    EXPECT(r.st.rep_hl.empty());
}

// GitHub #12: every report with a place marks it and moves the map there: the order sheet 0x6C8710, a death 0x4ADD10 and
// a sighting 0x4ADFD0 all end in 0x5B79B0.
GOC_TEST(g12_a_report_shows_its_place_on_the_map) {
    BookRig r("g12_map");
    if (!r.load()) { std::printf(kSkip); return; }
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    r.st.book_open = false;
    const std::size_t rival = rival_of(r, 29);
    EXPECT(rival != SIZE_MAX && !r.st.roster.empty());
    if (rival == SIZE_MAX || r.st.roster.empty()) return;
    auto& ol = r.world.orders();
    const std::size_t fw = r.world.grid()->fine_width();
    const int colour = r.world.gangs()[static_cast<std::size_t>(r.ent(rival).gang)].colour_index;
    const auto shows = [&](int c, int row) {
        rev3::WidgetList wl;
        r.screen->gang.layout(ps, wl);
        const std::size_t at = static_cast<std::size_t>(row) * fw + static_cast<std::size_t>(c);
        const bool roofs = r.st.map_zoom >= ui::kBookMapRoofLevel;
        const auto want = [&](int k) { return static_cast<float>(roofs ? 96 * k : 480 * (k / 5)); };
        const int slack = roofs ? 96 * 3 : 480;   // the middle of the building the cell is part of
        return at < r.st.rep_hl.size() && r.st.rep_hl[at] != 0 && std::abs(r.st.map_cx - want(c)) <= slack &&
               std::abs(r.st.map_cy - want(row)) <= slack;
    };
    for (const int zoom : {ui::kBookMapPlanLevel, ui::kBookMapRoofLevel}) {
        r.st.map_zoom = zoom;
        r.st.report_tab = -1;
        rev3::WidgetList wl;
        r.screen->gang.layout(ps, wl);
        goc::core::DeadLogNode dead;
        dead.index1 = static_cast<std::uint32_t>(rival) + 1;
        dead.col = 71;
        dead.row = 42;
        ol.restore_dead_log_node(dead);
        r.st.report_tab = 2;
        r.st.report_gang = colour;
        r.st.report_idx = 9999;
        EXPECT(shows(71, 42));
        goc::core::SeenRival seen;
        seen.looker_index1 = static_cast<std::uint32_t>(r.st.roster[0]) + 1;
        seen.seen_index1 = static_cast<std::uint32_t>(rival) + 1;
        seen.col = 31;
        seen.row = 87;
        ol.book_seen_rival(seen);
        r.st.report_tab = 3;
        r.st.report_idx = 9999;
        EXPECT(shows(31, 87));
        ol.log_order_result(r.st.roster[0], r.ent(r.st.roster[0]), OrderKind::BombBusiness, 50, 51, goc::core::kResultFailed);
        r.st.report_tab = 1;
        r.st.report_idx = 9999;
        EXPECT(shows(50, 51));
        r.st.map_cx = 700.0f;   // the player may scroll away: the report moves the map once, not all the time
        r.screen->gang.layout(ps, wl);
        EXPECT_EQ(r.st.map_cx, 700.0f);
    }
}

// GitHub #13: under "Order: ..." an order over an area names no shop (0x6C8710, pages 4, 9, 10, 15, 23, 26), an order on a
// building names it, known or not (vt+248), and a place torn down since by what stood there (0x6689F0).
GOC_TEST(g13_the_order_sheet_names_what_the_original_names) {
    BookRig r("g13");
    if (!r.load()) { std::printf(kSkip); return; }
    const goc::core::Cell* shop = nullptr;
    std::size_t at = 0;
    const auto& cells = r.world.grid()->cells();
    for (std::size_t i = 0; i < cells.size() && !shop; ++i)
        if (cells[i].type == 3 && cells[i].master_col == 0xFFFF && cells[i].master_row == 0xFFFF && cells[i].occupied &&
            !cells[i].known_to(r.human()) && !r.wq->biz_ours(&cells[i])) {
            shop = &cells[i];
            at = i;
        }
    const std::size_t rival = rival_of(r, 28);
    EXPECT(shop != nullptr && rival != SIZE_MAX);
    if (!shop || rival == SIZE_MAX) return;
    const std::string name = r.wq->cell_get_name(*shop);
    const auto sheet = [&](OrderKind k, std::uint32_t target1, int money) {
        goc::core::Order o;
        o.kind = k;
        o.dest_col = static_cast<std::uint16_t>(shop->fine_col);
        o.dest_row = static_cast<std::uint16_t>(shop->fine_row);
        o.target_index1 = target1;
        o.money = money;
        std::pair<std::string, std::string> two;
        book::order_sheet_lines(*r.wq, r.world, o, two.first, two.second);
        return two;
    };
    EXPECT(!name.empty() && name != "Unknown");
    for (const OrderKind k : {OrderKind::ExtortBusiness, OrderKind::IntimidatePerson, OrderKind::CollectProtection,
                              OrderKind::Patrol, OrderKind::Explore, OrderKind::Ambush})
        EXPECT(sheet(k, 0, 0).first.empty());
    for (const OrderKind k : {OrderKind::BombBusiness, OrderKind::TorchBusiness, OrderKind::SmashUpBusiness, OrderKind::Raid})
        EXPECT_EQ(sheet(k, 0, 0).first, name);
    const auto r1 = static_cast<std::uint32_t>(rival) + 1;
    const std::string him = r.wq->person_line(rival);
    EXPECT(!him.empty() && him.find('"') == std::string::npos);
    for (const OrderKind k : {OrderKind::KillPerson, OrderKind::Kidnap, OrderKind::AssaultPerson, OrderKind::IntimidatePerson})
        EXPECT_EQ(sheet(k, r1, 0).first, him);
    EXPECT_EQ(sheet(OrderKind::BribePerson, r1, 450).first, him);
    EXPECT_EQ(sheet(OrderKind::BribePerson, r1, 450).second, std::string("With $450"));
    EXPECT_EQ(sheet(OrderKind::BuyPremises, 0, 1200).first, std::string("Cost $1200"));
    r.world.debug_memo_razed_building(at);
    const_cast<goc::core::CityGrid*>(r.world.grid())->cells_mutable()[at].type = 1;
    const_cast<goc::core::CityGrid*>(r.world.grid())->cells_mutable()[at].kind_code = 1;
    EXPECT(r.wq->cell_get_name(*shop) != name);   // the lot itself has forgotten it
    EXPECT_EQ(sheet(OrderKind::BombBusiness, 0, 0).first, name);
    // GitHub #15: the paper's words for the place, used by the list of the dead (0x5954E0 asks 0x668A30 first).
    EXPECT(r.world.news_context_line(shop->fine_col, shop->fine_row, 2).find("Empty Land") == std::string::npos);
}

// GitHub #12: every tab of the Clipboard names itself, and so do the book's other buttons (0x62A6C0 / 0x62A940 write
// the record's tooltip id; Tooltips.dat).
GOC_TEST(g12_every_control_of_the_book_names_itself) {
    BookRig r("g12tips");
    if (!r.load() || r.assets.tooltips.size() < 480) { std::printf(kSkip); return; }
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    std::uint32_t ms = 5000;
    // The caption that comes up over control `id` of a page.
    const auto text = [&](const auto& page, int id) -> std::string {
        ui::WidgetList wl;
        book::BookScreen::page_layout(page, ps, wl, -1.0f, -1.0f);
        for (const ui::Widget& w : wl.widgets()) {
            if (w.id != id) continue;
            for (int dy = 1; dy < w.rect.h; dy += 3)
                for (int dx = 1; dx < w.rect.w; dx += 3) {
                    const auto x = static_cast<float>(w.rect.x + dx), y = static_cast<float>(w.rect.y + dy);
                    const ui::Widget* top = wl.at(x, y);
                    if (top == nullptr || top->id != id) continue;
                    r.st.clock_ms = ms += 40;
                    r.screen->set_pointer(x, y);
                    r.screen->draw(s.fc);
                    return r.st.tip_posted.text;
                }
        }
        return "(not there)";
    };
    r.st.left_mode = BookLeft::Gang;
    r.st.cb.open = true;
    r.st.cb.cat = 0;
    r.st.cb.sub = 0;
    r.st.cb.mode = 3;   // the bribed
    EXPECT_EQ(text(r.screen->gang, book::kClipSubId0), std::string("Mayor"));
    EXPECT_EQ(text(r.screen->gang, book::kClipSubId0 + 1), std::string("Police Chief"));
    EXPECT_EQ(text(r.screen->gang, book::kClipSubId0 + 4), std::string("DAs"));
    EXPECT_EQ(text(r.screen->gang, book::kClipCatId0), std::string("Bribed Dignitaries"));
    EXPECT_EQ(text(r.screen->gang, book::kClipCloseId), std::string("Close Clipboard"));
    r.st.cb.mode = 0;
    EXPECT_EQ(text(r.screen->gang, book::kClipSubId0), std::string("The Mayor"));
    r.st.cb.mode = 1;
    EXPECT_EQ(text(r.screen->gang, book::kClipCatId0 + 5), std::string("Illegal"));
    r.st.cb.open = false;
    r.st.right_mode = BookRight::Hoods;
    EXPECT_EQ(text(r.screen->hire, book::kHpStripId0 + 3), std::string("Firearms"));
    EXPECT_EQ(text(r.screen->hire, book::kHpCloseId), std::string("Close Page"));
    // The strips' own words on every screen: the captions are where the original's records put them.
    const auto& t = r.assets.tooltips;
    const auto row = [&](const book::Caption& c) { return c.row < 0 ? std::string() : t[static_cast<std::size_t>(c.row)]; };
    r.st.right_mode = BookRight::Map;
    EXPECT_EQ(row(book::left_caption(r.st, book::kTrayIssueId)), std::string("Confirm Order"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kJcPrioId)), std::string("Priority Order"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kJcMenId)), std::string("Manpower"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kRepRetryId)), std::string("Retry Order"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kHoodBtnId0 + 1)), std::string("Sack Hood"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kPayClipUpId)), std::string("Increase Pay"));
    r.st.left_mode = BookLeft::Lawyer;
    EXPECT_EQ(row(book::left_caption(r.st, book::kLawReportId0 + 5)), std::string("Employed Police"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kLawOrderId0 + 3)), std::string("Run for Office"));
    r.st.left_mode = BookLeft::Accountant;
    EXPECT_EQ(row(book::left_caption(r.st, book::kAcctEvadeId)), std::string("Evade Tax"));
    r.st.left_mode = BookLeft::Diplomacy;
    r.st.dip_snitch = -1;
    EXPECT_EQ(row(book::left_caption(r.st, book::kDiploStanceId0 + 2)), std::string("Cease Fire"));
    EXPECT_EQ(row(book::left_caption(r.st, book::kDiploTabId0)), std::string("Red Gang"));
    r.st.second_gangs = true;   // colours 5 to 8 have no words of their own
    EXPECT_EQ(row(book::left_caption(r.st, book::kDiploTabId0)), std::string());
    r.st.second_gangs = false;
    r.st.right_mode = BookRight::Resources;
    r.st.res_section = book::kResBlackMarket;
    EXPECT_EQ(row(book::right_caption(r.st, book::kResBackId)), std::string("Go to Weapon Pool"));
    r.st.res_section = book::kResVehiclePool;
    EXPECT_EQ(row(book::right_caption(r.st, book::kResMoveId0)), std::string("Move/Sell Vehicle"));
}

GOC_TEST(audit_report_draws_takings_declared_and_shortfall) {
    BookRig r("audit_amounts");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const auto acct = retain(r, 26);
    const auto& all = r.world.entities().all();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].alive && all[i].gang == r.human() && all[i].raw_tag == 28 && all[i].type_index == 31) {
            lt = i;
            break;
        }
    }
    EXPECT(acct != SIZE_MAX && lt != SIZE_MAX);
    if (acct == SIZE_MAX || lt == SIZE_MAX) return;
    book::set_pages(r.st, r.confirm, BookLeft::Accountant, BookRight::Map);
    r.st.news = false;
    r.st.acct_audit = true;
    r.ent(acct).audit_target1 = static_cast<std::uint32_t>(lt + 1);
    for (int w : {640, 800}) {
        const int h = w * 3 / 4;
        const PageSpace ps = ui::page_space(w, h);
        const auto rows = [&](int gross, int cut) {
            r.ent(lt).audit_takings = gross;
            r.ent(lt).skim_kept = cut;
            Shot s(w, h);
            r.screen->accountant.draw(book::BookPaint{s.fb, ps, r.assets}, -1.0f, -1.0f);
            std::array<std::vector<goc::assets::Rgba>, 3> out;
            for (int k = 0; k < 3; ++k) {
                const int x = w == 640 ? 146 : 184;
                const int y = w == 640 ? 309 + 39 * k : 385 + 64 * k;
                for (int j = 0; j < 14; ++j) {
                    const auto start = s.fb.px.begin() + (y + j) * w + x;
                    out[static_cast<std::size_t>(k)].insert(out[static_cast<std::size_t>(k)].end(), start, start + 88);
                }
            }
            return out;
        };
        const auto zero = rows(0, 0);
        const auto full = rows(1000, 0);
        const auto skim = rows(1000, 746);
        const auto declared = rows(254, 0);
        EXPECT(differing(zero[0], full[0]) > 0);
        EXPECT(differing(zero[1], full[1]) > 0);
        EXPECT_EQ(differing(full[0], skim[0]), 0);
        EXPECT(differing(full[1], skim[1]) > 0);
        EXPECT_EQ(differing(declared[1], skim[1]), 0);
        EXPECT(differing(full[2], skim[2]) > 0);
    }
}
