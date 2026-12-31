// Player reports from the Mac test builds (2026-12-28): the drop of a man on the team page, the message
// reader's View Event with the Rooftop View or the City Plan up, the arrow keys / WASD there, and the
// lines that ran past their paper on the 800 page.
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "game/input_router.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/drag_payload.h"
#include "game/ui/msg_reader.h"
#include "game/ui/page_space.h"
#include "game/ui/retail_text_break.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_screen.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
namespace ui = goc::game::ui;
namespace book = goc::game::ui::book;
using ui::PageDrop;
constexpr const char* kSkip = "  (no install - skip)";
}  // namespace

// 0x5E6C20: the drop table of the left page.
GOC_TEST(reports_page_drop_table_5E6C20) {
    const auto drop = [](int code, bool page, bool clip, bool tab, int lieuts, bool specialist = false) {
        return ui::page_drop_0x5E6C20(code, {page, page, clip, tab}, lieuts, specialist);
    };
    // A pool hood: the team, a tab promotes; the first lieutenant comes of a drop anywhere.
    EXPECT(drop(ui::kDragPoolHood, true, false, false, 3) == PageDrop::Assign);
    EXPECT(drop(ui::kDragPoolHood, true, false, true, 3) == PageDrop::Promote);
    EXPECT(drop(ui::kDragPoolHood, true, false, true, 8) == PageDrop::None);
    EXPECT(drop(ui::kDragPoolHood, true, false, false, 8) == PageDrop::Assign);
    EXPECT(drop(ui::kDragPoolHood, true, false, false, 0) == PageDrop::Promote);
    EXPECT(drop(ui::kDragPoolHood, false, false, false, 3) == PageDrop::None);
    // A hire row: the Pool clip first, then the same, an accountant / lawyer never as a lieutenant.
    EXPECT(drop(ui::kDragHireRow, true, true, false, 3) == PageDrop::HirePool);
    EXPECT(drop(ui::kDragHireRow, true, false, false, 3) == PageDrop::HireMember);
    EXPECT(drop(ui::kDragHireRow, true, false, true, 3) == PageDrop::HireLieutenant);
    EXPECT(drop(ui::kDragHireRow, true, false, true, 3, true) == PageDrop::HireMember);
    EXPECT(drop(ui::kDragHireRow, true, false, true, 8) == PageDrop::None);
    EXPECT(drop(ui::kDragHireRow, true, false, false, 0) == PageDrop::HireLieutenant);
    EXPECT(drop(ui::kDragHireRow, false, false, false, 3) == PageDrop::None);
    // The other payloads have their own arms.
    EXPECT(drop(ui::kDragMember, true, false, false, 3) == PageDrop::None);
}

// The whole left page takes the man, not only the note pad under the card: a hood of the pool dropped at
// four heights of the team page, through the book's real pointer input.
GOC_TEST(reports_a_hood_drops_on_the_team_page_at_any_height) {
    rev3::BookRig r("reports_drop");
    if (!r.load()) { std::puts(kSkip); return; }
    const std::size_t lt = r.roster_row_with_tag(28);
    if (lt == SIZE_MAX) { std::puts("  (no lieutenant - skip)"); return; }
    r.st.roster_sel = static_cast<int>(lt);
    const std::size_t leader = r.st.roster[lt];
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(1024u * 768u, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    const ui::PageSpace ps = ui::page_space(fb.w, fb.h);
    EXPECT(ps.hi);
    const auto put = [&](float x, float y) {   // the first pool row to a page point; true = he joined
        book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Hoods);
        const std::vector<std::size_t> rows = book::hire_page_rows(r.st, r.world);
        const std::size_t at = static_cast<std::size_t>(r.st.pers_scroll);
        if (at >= rows.size()) return false;
        const std::size_t man = rows[at];
        if (!book::hp_slot_draggable(r.world, man)) return false;
        const ui::WidgetRect from = book::hp_portrait_widget(ps, 0);
        ui::DragLatch latch;
        const auto step = [&](float mx, float my, bool down) {
            goc::platform::InputFrame in;
            in.mouse_x = mx;
            in.mouse_y = my;
            in.lmb_down = down;
            goc::game::FrameContext fc{fb, cam, 1, sel};
            r.screen->input(fc, in, latch, r.drag);
        };
        step(from.x + 10.0f, from.y + 10.0f, true);
        step(from.x + 11.0f, from.y + 12.0f, true);
        EXPECT_EQ(r.drag.code, static_cast<int>(ui::kDragPoolHood));
        step(x, y, true);
        step(x, y, false);
        EXPECT(!r.drag.active());
        return r.world.entities().all()[man].crew_leader_index1 == leader + 1;
    };
    int joined = 0;
    for (const int y : {120, 260, 330, 520}) joined += put(static_cast<float>(ps.ox + 180), static_cast<float>(ps.oy + y));
    std::printf("  %d of 4 heights took the man\n", joined);
    EXPECT_EQ(joined, 4);
    // Not on the spine (x >= 307) and not left of the page.
    EXPECT(!put(static_cast<float>(ps.ox + 340), static_cast<float>(ps.oy + 260)));
    EXPECT(!put(static_cast<float>(ps.ox + 5), static_cast<float>(ps.oy + 20)));
    EXPECT(!r.confirm.active);
    // On another tab: the promotion's question, as in the original.
    const ui::B tab = ui::kBTeamDropX0;
    EXPECT(!put(static_cast<float>(ps.BX(tab) + 20), static_cast<float>(ps.oy + 150)));
}

// 0x69B4B0, Ctrl+F5-F8 and the right button on a message icon: vt+0x74 of the view that is up.
GOC_TEST(reports_view_event_moves_the_view_that_is_up) {
    rev3::BookRig r("reports_event");
    ui::MsgReader reader(*r.ctx, r.cues);
    reader.inbox.mute_all = true;
    reader.enqueue(0, "seen", "b", 7, 9, false, 0, 30, 40, 5, 6);
    int wx = 0, wy = 0, calls = 0;
    bool map_up = true;
    reader.centre_map_view = [&](int x, int y) {
        if (!map_up) return false;
        wx = x;
        wy = y;
        ++calls;
        return true;
    };
    goc::present::Camera cam;
    cam.set_focus(1.0f, 2.0f);
    EXPECT(reader.strip_rmb_centre(408, true, false, cam));
    EXPECT(calls == 1 && wx == 96 * 30 + 5 && wy == 96 * 40 + 6);
    EXPECT(cam.x() == 1.0f && cam.y() == 2.0f);   // the street under the map stays
    int px = 0, py = 0;
    EXPECT(ui::MsgReader::point_of(reader.inbox.msgs.back(), px, py) && px == wx && py == wy);
    ui::Msg bare;
    EXPECT(!ui::MsgReader::point_of(bare, px, py));
    map_up = false;   // the street: its camera goes there
    reader.centre(cam, wx, wy);
    float ex = 0.0f, ey = 0.0f;
    ui::RooftopWindow::world_to_focus(wx, wy, ex, ey);
    EXPECT(cam.x() == ex && cam.y() == ey && calls == 1);
}

// The arrow keys and WASD in the Rooftop View and the City Plan (ours: the original scrolls only the street).
GOC_TEST(reports_keys_scroll_the_rooftop_and_the_plan) {
    rev3::BookRig r("reports_keys");
    if (!r.load() || !r.world.grid()) { std::puts(kSkip); return; }
    const goc::core::CityGrid& grid = *r.world.grid();
    ui::RooftopWindow rooftop{r.assets};
    ui::CityPlanWindow plan{r.assets};
    ui::StreetScreen street{r.world, *r.wq, r.assets, rooftop, plan};
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(1024u * 768u, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    const auto frame = [&](float arrows_x, float wasd_y, float drag_x) {
        goc::platform::InputFrame in;
        in.mouse_x = 500.0f;
        in.mouse_y = 400.0f;
        in.held_pan_x = arrows_x;
        in.pan_x = arrows_x + drag_x;
        in.key_pan_y = wasd_y;
        goc::game::add_street_held_pan(in);
        goc::game::FrameContext fc{fb, cam, 1, sel};
        street.view_input(fc, goc::game::ActionFrame::route(in), in, false, true, false, 0.016);
        EXPECT(in.pan_x == 0.0f && in.pan_y == 0.0f);   // not the street under it
    };
    const int mid_x = 48 * static_cast<int>(grid.fine_width()), mid_y = 48 * static_cast<int>(grid.fine_height());
    rooftop.open(grid, mid_x, mid_y, fb.w, fb.h, 1, false);
    const int x0 = rooftop.cam_x(), y0 = rooftop.cam_y();
    frame(24.0f, -24.0f, 0.0f);
    EXPECT_EQ(rooftop.cam_x(), x0 + 24);
    EXPECT_EQ(rooftop.cam_y(), y0 - 24);
    frame(0.0f, 0.0f, 50.0f);   // the drag's part is the view's own business
    EXPECT_EQ(rooftop.cam_x(), x0 + 24);
    for (int i = 0; i < 600; ++i) frame(-24.0f, 0.0f, 0.0f);
    const int edge = rooftop.cam_x();
    frame(-24.0f, 0.0f, 0.0f);
    EXPECT_EQ(rooftop.cam_x(), edge);   // the edge holds
    rooftop.close();
    plan.open(grid, mid_x, mid_y, fb.w, fb.h, 1, 1);
    const int p0 = plan.cam_y();
    for (int i = 0; i < 40; ++i) frame(0.0f, 24.0f, 0.0f);
    const int low = plan.cam_y();
    for (int i = 0; i < 40; ++i) frame(0.0f, -24.0f, 0.0f);
    std::printf("  city plan y %d, down %d, up %d\n", p0, low, plan.cam_y());
    EXPECT(low >= p0 && plan.cam_y() <= p0 && low > plan.cam_y());
    // The quit question takes the keys' scroll with the pointer.
    goc::platform::InputFrame in;
    in.held_pan_x = in.pan_x = 24.0f;
    goc::game::eat_dialog_pointer(in, false);
    EXPECT(in.held_pan_x == 0.0f && in.pan_x == 0.0f);
}

// The informant's and the lawyer's sentences break at the width they are drawn at.
GOC_TEST(reports_wrapped_lines_stay_on_their_paper) {
    rev3::BookRig r("reports_wrap");
    if (!r.assets_ok || !r.assets.ui_font) { std::puts(kSkip); return; }
    const goc::game::SprFont& f = *r.assets.ui_font;
    const std::string ask = "Roxie Steele asks which gangs you want information on.";
    for (const auto& [w, h] : {std::pair{640, 480}, {800, 600}, {1024, 768}, {2048, 1536}}) {
        const ui::PageSpace ps = ui::page_space(w, h);
        const int width = ps.hi ? 237 : 194;
        const ui::PageMeasure m{f, ps.hi, ps.s, ps.ts};
        const auto rows = book::snitch_lines(m, ask, width);
        std::string all;
        int widest = 0;
        for (const std::string& t : rows) {
            all += t;
            std::string ink = t;   // the space a break keeps is not drawn over anything
            while (!ink.empty() && ink.back() == ' ') ink.pop_back();
            widest = std::max(widest, static_cast<int>(static_cast<float>(f.text_width(ink, ps.ts)) / ps.s + 0.5f));
        }
        std::printf("  %dx%d: \"%s\" widest %d of %d\n", w, h, rows[0].c_str(), widest, width);
        EXPECT(all == ask);
        if (ps.hi) EXPECT(widest <= width);
        for (const std::string& t : ui::lawyer_rows_6c8350(m, ask + " " + ask, ps.hi ? 211 : 168))
            EXPECT(m(t) <= (ps.hi ? 211 : 168) + 5);
    }
}

namespace {
// The book through its real pointer input.
struct Hand {
    rev3::BookRig& r;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    ui::DragLatch latch;
    explicit Hand(rev3::BookRig& rig, int w, int h) : r(rig) {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), goc::assets::Rgba{0, 0, 0, 255});
    }
    void at(float x, float y, bool down) {
        goc::platform::InputFrame in;
        in.mouse_x = x;
        in.mouse_y = y;
        in.lmb_down = down;
        goc::game::FrameContext fc{fb, cam, 1, sel};
        r.screen->input(fc, in, latch, r.drag);
    }
};
}  // namespace

// GitHub #6 (SHOP-01): a quick drag has left the small icon by its first held frame: the icon under the
// PRESS is the one dragged. SHOP-02: what it costs is the price of a purchase, whatever the clip shows.
GOC_TEST(reports_a_quick_shop_drag_buys_at_the_full_price) {
    rev3::BookRig r("reports_shop");
    if (!r.load()) { std::puts(kSkip); return; }
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const ui::PageSpace ps = ui::page_space(640, 480);
    using W = goc::core::World;
    for (const bool cars : {false, true}) {
        if (cars) book::ResourcesPage::enter_vehicles(r.st, r.confirm, 0);
        else book::ResourcesPage::enter_weapons(r.st, r.confirm);
        r.st.res_view = cars ? book::kResVehiclePurchase : book::kResBlackMarket;
        const std::uint32_t t1 = r.screen->resources.target_index1();
        EXPECT(t1 != 0);
        ui::WidgetList wl;
        r.screen->resources.layout(ps, wl);
        const auto* pk = rev3::find_widget(wl, book::kResPickId0);
        EXPECT(pk != nullptr);
        if (!pk) return;
        const float px = static_cast<float>(pk->rect.x + pk->rect.w / 2);
        const float py = static_cast<float>(pk->rect.y + pk->rect.h / 2);
        const int kind = cars ? 0 : 1;   // pick 257: the sedan / Black Market kind 1
        const int full = cars ? W::res_vehicle_price(kind, r.world.arms_percent())
                              : W::res_weapon_price(kind, r.world.arms_percent());
        const auto held = [&] {
            return cars ? r.world.res_person_vehicles(t1, kind) : r.world.res_person_weapons(t1, kind);
        };
        const auto drag = [&](float x0, float y0, float x1, float y1) {
            Hand h(r, 640, 480);
            h.at(x0, y0, false);
            h.at(x0, y0, true);
            h.at(x1, y1, true);   // the first held frame is far away already
            h.at(x1, y1, true);
            h.at(x1, y1, false);
        };
        r.world.debug_set_gang_cash(hg, 100000);
        const int h0 = held();
        drag(px, py, 120.0f, 300.0f);
        EXPECT_EQ(held(), h0 + 1);
        EXPECT_EQ(r.world.gangs()[hg].cash, 100000 - full);
        // A sale's quote (half) is on the clip: the next purchase still costs the whole price.
        r.st.res_kind = kind;
        r.st.res_price = full / 2;
        r.st.res_buy = false;
        r.st.res_sell = true;
        drag(px, py, 120.0f, 300.0f);
        EXPECT_EQ(held(), h0 + 2);
        EXPECT_EQ(r.world.gangs()[hg].cash, 100000 - 2 * full);
        // Too little money for the whole price, enough for the half: nothing is bought.
        r.world.debug_set_gang_cash(hg, full - 1);
        r.st.res_price = full / 2;
        r.st.res_buy = false;
        r.st.res_sell = true;
        drag(px, py, 120.0f, 300.0f);
        EXPECT_EQ(held(), h0 + 2);
        EXPECT_EQ(r.world.gangs()[hg].cash, full - 1);
        // SHOP-03: two hundred is all a man holds; the original's Accept goes on.
        r.world.debug_set_gang_cash(hg, 100000000);
        const int buy = cars ? 33 : 29;
        r.world.set_fix_original_bugs(true);
        for (int n = held(); n < W::kResCap; ++n)
            EXPECT(r.world.res_apply(buy, t1, kind, full));
        EXPECT_EQ(held(), static_cast<int>(W::kResCap));
        const auto cash = r.world.gangs()[hg].cash;
        EXPECT(!r.world.res_apply(buy, t1, kind, full));
        drag(px, py, 120.0f, 300.0f);
        EXPECT_EQ(held(), static_cast<int>(W::kResCap));
        EXPECT_EQ(r.world.gangs()[hg].cash, cash);
        r.st.res_kind = kind;
        r.st.res_price = full;
        r.st.res_buy = true;
        r.st.res_sell = false;
        ui::WidgetList w2;
        r.screen->resources.layout(ps, w2);
        EXPECT(rev3::find_widget(w2, book::kResAcceptId) == nullptr);
        r.world.set_fix_original_bugs(false);
        ui::WidgetList w3;
        r.screen->resources.layout(ps, w3);
        EXPECT(rev3::find_widget(w3, book::kResAcceptId) != nullptr);
    }
}

// GitHub #1 (BOOK-01): with the Orders column open a press on a hood's row still brings his sheet up.
GOC_TEST(reports_a_hoods_sheet_opens_with_the_orders_column_up) {
    rev3::BookRig r("reports_sheet");
    if (!r.load()) { std::puts(kSkip); return; }
    const ui::PageSpace ps = ui::page_space(640, 480);
    bool done = false;
    for (std::size_t row = 0; row < r.st.roster.size() && !done; ++row) {
        if (r.world.entities().all()[r.st.roster[row]].raw_tag != 28 &&
            r.world.entities().all()[r.st.roster[row]].raw_tag != 31)
            continue;
        r.st.roster_sel = static_cast<int>(row);
        r.st.left_mode = ui::BookLeft::Gang;
        r.st.show_skills = false;
        r.st.team_sel = SIZE_MAX;
        for (const bool open : {false, true}) {
            r.st.team_sel = SIZE_MAX;
            r.st.book_open = open;
            if (!rev3::press(r.screen->gang, ps, book::kTeamRowId0)) break;
            EXPECT(r.st.team_sel != SIZE_MAX);
            EXPECT(!r.st.book_open);   // 0x417AF0(1): the column is put away
            done = open;
        }
    }
    EXPECT(done);
}

// GitHub #6 / #10 (REPORT-02): everyone a finished order lists can be read: 226 / 227 page the name plate, the
// card's own line stays empty, and the map lights the place of the one on show (0x4AEF30).
GOC_TEST(reports_last_week_pages_every_listed_name) {
    rev3::BookRig r("reports_names");
    if (!r.load()) { std::puts(kSkip); return; }
    const std::size_t lt = r.roster_row_with_tag(28);
    if (lt == SIZE_MAX) { std::puts("  (no lieutenant - skip)"); return; }
    const std::size_t mine = r.st.roster[lt];
    r.st.roster_sel = static_cast<int>(lt);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = false;
    std::vector<std::uint32_t> who;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && who.size() < 3; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang != r.human() &&
            all[i].home_col < r.world.grid()->fine_width() &&
            all[i].home_row < r.world.grid()->fine_height() &&
            (who.empty() || all[i].home_col != all[who.back() - 1].home_col))
            who.push_back(static_cast<std::uint32_t>(i + 1));
    EXPECT_EQ(who.size(), 3u);
    if (who.size() != 3) return;
    auto& ol = r.world.orders();
    ol.log_order_result(mine, r.ent(mine), goc::core::OrderKind::Recruit, 40, 41, goc::core::kResultFailed, who);
    ol.log_order_result(mine, r.ent(mine), goc::core::OrderKind::BombBusiness, 50, 51, goc::core::kResultFailed);
    r.st.report_tab = 1;
    r.st.report_idx = static_cast<int>(ol.result_log().size()) - 2;
    const ui::PageSpace ps = ui::page_space(640, 480);
    const auto has = [&](int id) {
        ui::WidgetList wl;
        r.screen->gang.layout(ps, wl);
        return rev3::find_widget(wl, id) != nullptr;
    };
    const int fw = static_cast<int>(r.world.grid()->fine_width());
    const auto lit = [&](std::uint32_t p1) {
        const auto& e = all[p1 - 1];
        const std::size_t at = static_cast<std::size_t>(e.home_row) * static_cast<std::size_t>(fw) + e.home_col;
        return at < r.st.rep_hl.size() && r.st.rep_hl[at] != 0;
    };
    EXPECT(!has(book::kRepToldPrevId) && has(book::kRepToldNextId));
    EXPECT(lit(who[0]));
    EXPECT(rev3::press(r.screen->gang, ps, book::kRepToldNextId));
    EXPECT(has(book::kRepToldPrevId) && has(book::kRepToldNextId));
    EXPECT(lit(who[1]));
    EXPECT(rev3::press(r.screen->gang, ps, book::kRepToldNextId));
    EXPECT(has(book::kRepToldPrevId) && !has(book::kRepToldNextId));
    EXPECT(lit(who[2]));
    EXPECT_EQ(r.st.report_name, 2);
    // Another record starts at its first name; one without names has no plate.
    r.st.report_idx += 1;
    EXPECT(!has(book::kRepToldPrevId) && !has(book::kRepToldNextId));
    const std::size_t at = 51u * static_cast<std::size_t>(fw) + 50u;
    EXPECT(at < r.st.rep_hl.size() && r.st.rep_hl[at] != 0);
}

// GitHub #6 / #10 (BOOK-02): This Week's Orders light their target on the map too (0x4AD920 -> 0x6C8710).
GOC_TEST(reports_this_week_lights_the_order_on_the_map) {
    rev3::BookRig r("reports_week");
    if (!r.load()) { std::puts(kSkip); return; }
    const std::size_t lt = r.roster_row_with_tag(28);
    if (lt == SIZE_MAX) { std::puts("  (no lieutenant - skip)"); return; }
    const std::size_t mine = r.st.roster[lt];
    r.st.roster_sel = static_cast<int>(lt);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = false;
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    const auto g = static_cast<std::size_t>(r.human());
    goc::core::Order point;
    point.kind = goc::core::OrderKind::BombBusiness;
    point.dest_col = 50;
    point.dest_row = 51;
    goc::core::Order area;
    area.kind = goc::core::OrderKind::Explore;
    area.area.resize(static_cast<std::uint16_t>(r.world.grid()->width()),
                     static_cast<std::uint16_t>(r.world.grid()->height()));
    area.area.set(12, 12);
    EXPECT(r.cmd.issue_order({static_cast<std::uint32_t>(g), static_cast<std::uint32_t>(mine), point}).ok);
    EXPECT(r.cmd.issue_order({static_cast<std::uint32_t>(g), static_cast<std::uint32_t>(mine), area}).ok);
    EXPECT(r.world.week_plan(g).entries.size() >= 2);
    if (r.world.week_plan(g).entries.size() < 2) return;
    const ui::PageSpace ps = ui::page_space(640, 480);
    const std::size_t fw = r.world.grid()->fine_width();
    const auto lit = [&](std::size_t c, std::size_t row) {
        ui::WidgetList wl;
        r.screen->gang.layout(ps, wl);
        const std::size_t at = row * fw + c;
        return at < r.st.rep_hl.size() && r.st.rep_hl[at] != 0;
    };
    r.st.report_tab = 0;
    bool saw_point = false, saw_area = false;
    for (int i = 0; i < static_cast<int>(r.world.week_plan(g).entries.size()); ++i) {
        r.st.report_idx = i;
        const bool p = lit(50, 51), a = lit(60, 60) && lit(64, 64);
        EXPECT(p != a);   // one order at a time
        saw_point = saw_point || p;
        saw_area = saw_area || a;
    }
    EXPECT(saw_point && saw_area);
    r.st.report_tab = -1;
    EXPECT(!lit(50, 51));
    EXPECT(r.st.rep_hl.empty());
}
