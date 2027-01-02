// Player reports on 1.5 (2026-12-27, -10): the Recruit tab and the
// lawyer page at the start of a game.
#include <algorithm>
#include <cstdio>
#include <vector>

#include "core/orders/orders.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book/spread_chrome.h"
#include "game/ui/book_map.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::core::EntityKind;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;
using rev3::BookRig;
using rev3::PageSpace;
using rev3::press;
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;

constexpr const char* kSkip = "  (no install - skip)\n";

const rev3::Widget* laid_out(rev3::WidgetList& wl, const book::LawyerPage& page, int id) {
    wl = {};
    page.layout(ui::page_space(640, 480), wl);
    return rev3::find_widget(wl, id);
}

// One of the human's hoods becomes his lawyer.
std::size_t give_lawyer(BookRig& r) {
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    const int h = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h && all[i].raw_tag == 29) {
            r.ent(i).raw_tag = 27;
            gangs[static_cast<std::size_t>(h)].attorney_index1 = static_cast<std::uint32_t>(i) + 1;
            return i;
        }
    return SIZE_MAX;
}
void no_lawyer(BookRig& r) {
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    gangs[static_cast<std::size_t>(r.human())].attorney_index1 = 0;
}
bool vehicles_clip_live(BookRig& r) {
    rev3::WidgetList wl;
    r.screen->chrome.tail().layout(ui::page_space(640, 480), wl);
    const rev3::Widget* w = rev3::find_widget(wl, book::kBmPoolId + 1);
    return w && w->live && w->on_click;
}

}  // namespace

// 0x5FD8A0 0x602230: +15049 := 2 while the hire list is empty.
GOC_TEST(reports16_the_recruit_tab_is_grey_until_somebody_is_listed) {
    BookRig r("rep16_recruit");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Gang;
    r.st.right_mode = BookRight::Map;
    EXPECT(r.world.human_listed(r.human()).empty());
    EXPECT(!book::gang_report_enabled(r.bx(), nullptr, 5));
    (void)press(r.screen->gang, ps, book::kRepTabId0 + 5);
    EXPECT_EQ(r.st.report_tab, -1);   // the names stay up
    EXPECT(r.st.right_mode == BookRight::Map);

    goc::core::Entity e;
    e.id = 0xFB716001u;
    e.kind = EntityKind::Person;
    e.raw_tag = 26;
    e.gang = -1;
    e.fine_col = 10;
    e.fine_row = 10;
    r.world.entities_mutable().add(e);
    const std::size_t man = r.world.entities().size() - 1;
    r.world.debug_list_recruit(goc::game::human_gang_slot(r.world), static_cast<std::uint32_t>(man) + 1);
    r.st.pers_dirty = true;   // +14084: the week's new panel
    EXPECT(book::gang_report_enabled(r.bx(), nullptr, 5));
    EXPECT(press(r.screen->gang, ps, book::kRepTabId0 + 5));
    EXPECT_EQ(r.st.report_tab, 5);
    EXPECT(r.st.right_mode == BookRight::Personnel);

    // The last man off the list: the page closes and the tab is grey again.
    r.ent(man).kind = EntityKind::Vehicle;
    r.st.pers_dirty = true;
    rev3::WidgetList wl;
    r.screen->hire.layout(ps, wl);
    EXPECT(r.st.right_mode == BookRight::Map);
    EXPECT_EQ(r.st.report_tab, -1);
    EXPECT(!book::gang_report_enabled(r.bx(), nullptr, 5));
}

// 0x6011B0 0x475570: no lawyer - the Most Wanted report open and not to be closed,
// no Orders column, the empty chair instead of the card.
GOC_TEST(reports16_the_lawyer_page_without_a_lawyer) {
    BookRig r("rep16_nolawyer");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    no_lawyer(r);
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Gang;
    r.st.law_orders = true;   // left over from a lawyer who is gone
    r.st.law_order = 3;
    book::set_pages(r.st, r.confirm, ui::kLeftTabPages[2].left, ui::kLeftTabPages[2].right,
                    book::page_specialist_retained(r.world, BookLeft::Lawyer));
    EXPECT(r.st.right_mode == BookRight::Court);
    EXPECT(!r.st.law_orders);
    EXPECT_EQ(r.st.law_order, -1);
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepMostWanted));
    rev3::WidgetList wl;
    for (const int id : {book::kLawTogOrdersId, book::kLawTogReportsId, book::kLawOrderId0 + 2,
                         book::kLawOrderId0 + 3, book::kLawSackId, book::kLawKillId, book::kLawPayId})
        EXPECT(laid_out(wl, r.screen->lawyer, id) == nullptr);
    EXPECT(press(r.screen->lawyer, ps, book::kLawReportId0));
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepMostWanted));
    EXPECT(r.st.right_mode == BookRight::Court);
    EXPECT(!vehicles_clip_live(r));

    // The chair: the 64 px box where the portrait goes changes with that picture alone.
    const auto box = [&] {
        goc::present::Framebuffer fb;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        r.screen->lawyer.draw(book::BookPaint{fb, ps, r.assets});
        std::vector<goc::assets::Rgba> px;
        for (int y = 66; y < 122; ++y)
            for (int x = 51; x < 107; ++x) px.push_back(fb.px[static_cast<std::size_t>(y) * fb.w + x]);
        return px;
    };
    EXPECT(r.assets.mg_al1 && r.assets.mg_al1->size() > 3);
    const auto with = box();
    auto bank = std::move(r.assets.mg_al1);
    r.assets.mg_al1.reset();
    const auto without = box();
    r.assets.mg_al1 = std::move(bank);
    std::size_t diff = 0;
    for (std::size_t i = 0; i < with.size(); ++i)
        diff += with[i].r != without[i].r || with[i].g != without[i].g || with[i].b != without[i].b;
    EXPECT(diff > with.size() / 2);
}

// 0x600940: the campaign waits for the race's phases 1..4, going straight for the gate
// 0x761B00; a grey icon takes no press. It is laid out all the same, dead, for its caption (0x62ACA0 writes the caption
// before it asks for the state). The Confirm asks nothing (0x5B8DC0 cases 0x1B / 0x1C).
GOC_TEST(reports16_go_straight_and_the_campaign_wait_for_their_conditions) {
    BookRig r("rep16_orders");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    EXPECT(give_lawyer(r) != SIZE_MAX);
    const PageSpace ps = ui::page_space(640, 480);
    const auto human = static_cast<std::size_t>(r.human());
    auto& pol = r.world.politics();
    pol.campaigning[human] = false;
    r.st.left_mode = BookLeft::Gang;
    book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map, true);
    EXPECT(r.st.right_mode == BookRight::Map);
    EXPECT_EQ(r.st.law_report, -1);
    EXPECT(vehicles_clip_live(r));
    EXPECT(press(r.screen->lawyer, ps, book::kLawTogOrdersId));
    EXPECT(r.st.law_orders);
    for (int phase = 0; phase <= 7; ++phase) {
        pol.race_phase = static_cast<std::uint8_t>(phase);
        const bool open = phase >= 1 && phase <= 4;
        EXPECT_EQ(r.screen->lawyer.order_states()[3], open ? 0 : 2);
        rev3::WidgetList wl;
        const rev3::Widget* w = laid_out(wl, r.screen->lawyer, book::kLawOrderId0 + 3);
        EXPECT(w != nullptr);
        if (!w) return;
        EXPECT_EQ(w->live, open);
        EXPECT_EQ(static_cast<bool>(w->on_click), open);
        EXPECT(!w->on_release);
    }
    pol.race_phase = 0;
    pol.campaigning[human] = true;   // Withdraw stays there
    EXPECT_EQ(r.screen->lawyer.order_states()[3], 0);
    pol.campaigning[human] = false;
    const bool gate = r.world.go_straight_gate(human) == goc::core::World::StraightGate::kOk;
    EXPECT(!gate);   // the start of a game: under $250,000
    EXPECT_EQ(r.screen->lawyer.order_states()[2], 2);
    rev3::WidgetList grey;
    const rev3::Widget* straight = laid_out(grey, r.screen->lawyer, book::kLawOrderId0 + 2);
    EXPECT(straight && !straight->live && !straight->on_click && !straight->on_release);
    (void)press(r.screen->lawyer, ps, book::kLawOrderId0 + 2);   // a dead hit: nothing is picked
    EXPECT_EQ(r.st.law_order, -1);
    EXPECT_EQ(r.screen->lawyer.order_states()[0], 0);
    EXPECT_EQ(r.screen->lawyer.order_states()[1], 0);

    pol.race_phase = 1;   // a race, too few blocks: refused, and no question box
    EXPECT(press(r.screen->lawyer, ps, book::kLawOrderId0 + 3));
    EXPECT_EQ(r.st.law_order, 3);
    EXPECT(press(r.screen->lawyer, ps, book::kLawConfirmId));
    EXPECT(!r.confirm.active);
    EXPECT(!pol.campaigning[human]);
    EXPECT_EQ(r.st.law_order, 3);
}

// 0x6011B0: a held lawyer - the Reports column only, no Orders, no kill button, no vehicles.
// 0x6821F0 / 0x682290: sacked or killed, the book goes to the gang page.
GOC_TEST(reports16_a_held_lawyer_and_a_sacked_one) {
    BookRig r("rep16_held");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const std::size_t law = give_lawyer(r);
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = BookLeft::Gang;
    book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map, true);
    r.st.law_orders = true;
    r.st.law_order = 0;
    r.ent(law).arrested = true;
    EXPECT(!book::page_specialist_free(r.world, BookLeft::Lawyer));
    rev3::WidgetList wl;
    EXPECT(laid_out(wl, r.screen->lawyer, book::kLawSackId) != nullptr);
    EXPECT(laid_out(wl, r.screen->lawyer, book::kLawTogReportsId) != nullptr);
    EXPECT(laid_out(wl, r.screen->lawyer, book::kLawTogOrdersId) == nullptr);
    EXPECT(laid_out(wl, r.screen->lawyer, book::kLawKillId) == nullptr);
    EXPECT(!r.st.law_orders);
    EXPECT(!vehicles_clip_live(r));
    r.ent(law).arrested = false;
    EXPECT(laid_out(wl, r.screen->lawyer, book::kLawTogOrdersId) != nullptr);
    EXPECT(laid_out(wl, r.screen->lawyer, book::kLawKillId) != nullptr);
    EXPECT(press(r.screen->lawyer, ps, book::kLawSackId));
    EXPECT(r.confirm.active && r.confirm.on_yes);
    if (!r.confirm.on_yes) return;
    auto yes = std::move(r.confirm.on_yes);
    r.confirm = {};
    yes();
    EXPECT(r.st.left_mode == BookLeft::Gang);
    EXPECT(r.st.right_mode == BookRight::Map);
}

// 0x735820 0x4ED310 / 0x4ED4F0: a drag starts on the map and then follows the mouse
// anywhere; only the city's edge stops it. The report: "I can select a couple of blocks max".
GOC_TEST(parity17_map_drag_offsets_both_ends_at_each_scale) {
    for (float scale : {1.0f, 1.5f, 2.0f}) {
        for (int level : {ui::kBookMapPlanLevel, ui::kBookMapRoofLevel}) {
            ui::BookMapProj pj;
            pj.zoom = ui::book_map_zoom(level);
            pj.s = scale;
            const bool plan = level == ui::kBookMapPlanLevel;
            const int cells = plan ? 5 : 1;
            const float step = plan ? 32.0f : 20.0f;
            for (int row : {2, 1}) {
                const float y = (row * step - 2.0f) * scale;
                EXPECT_EQ(pj.cell_y(y), row * cells - 1);
                EXPECT_EQ(pj.band_y(y), row * cells);
            }
        }
    }
}

GOC_TEST(reports16_a_drag_follows_the_mouse_out_of_the_map) {
    BookRig r("rep16_drag");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    r.st.book_open = true;
    const PageSpace ps = ui::page_space(640, 480);
    const int kind = static_cast<int>(goc::core::OrderKind::ExtortBusiness);
    const auto& gang = r.world.gangs()[static_cast<std::size_t>(r.human())];
    const int fw = static_cast<int>(r.world.grid()->fine_width());
    const auto run = [&](int zoom, float dx, bool start_on_map) {
        r.st.order_pending = -1;
        r.st.area_sel.clear();
        book::arm_job_card(r.st, kind);
        r.st.map_zoom = zoom;
        r.st.map_cx = ui::book_cell_world(gang.hq_col);
        r.st.map_cy = ui::book_cell_world(gang.hq_row);
        r.st.map_dirty = true;
        goc::present::Framebuffer fb;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(640u * 480u, goc::assets::Rgba{0, 0, 0, 255});
        auto& map = r.screen->map;
        map.draw({fb, ps, r.assets}, -1.0f, -1.0f);
        const auto wr = book::book_map_wrect(r.st, ps);
        const auto pj = book::book_map_proj(r.st, ps, r.world.grid());
        const float x0 = static_cast<float>(wr.x) + (start_on_map ? static_cast<float>(wr.w) * 0.75f : -30.0f);
        const float y0 = static_cast<float>(wr.y) + static_cast<float>(wr.h) * 0.25f;
        const float x1 = static_cast<float>(wr.x) + dx;
        const float y1 = static_cast<float>(wr.y) + static_cast<float>(wr.h) * 0.75f;
        map.band_step(ps, x0, y0, x1, y1, true, false, true);
        EXPECT_EQ(r.st.area_band, start_on_map);
        if (!start_on_map) return;
        const int left = pj.cell_x(0.0f);   // the first cell in view
        const int want = std::max(pj.cell_x(dx), 0);
        EXPECT(want < left);
        EXPECT_EQ(r.st.band_c1, want);
        EXPECT(map.band_step(ps, x0, y0, x1, y1, false, true, false));
        // Cells out of view are picked with the rest.
        int hidden = 0, seen = 0;
        for (std::size_t i = 0; i < r.st.area_sel.size(); ++i)
            if (r.st.area_sel[i]) ++(static_cast<int>(i) % fw < left ? hidden : seen);
        EXPECT(hidden > 0);
        EXPECT(seen > 0);
    };
    run(ui::kBookMapPlanLevel, -200.0f, true);
    run(ui::kBookMapRoofLevel, -200.0f, true);
    run(ui::kBookMapPlanLevel, -100000.0f, true);   // the city's edge
    run(ui::kBookMapPlanLevel, 60.0f, false);        // no start off the map
}
