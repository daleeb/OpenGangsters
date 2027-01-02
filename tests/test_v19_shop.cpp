// Two players' reports for 1.9: guns and cars could not be sold with the Move/Sell buttons of the shops, and
// the lawyer's and the accountant's car did not show on their own pages. With them: each of the two has one car.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/drag_payload.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/book/spread_chrome.h"
#include "game/ui/page_space.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::World;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;
using rev3::BookRig;
constexpr const char* kSkip = "  (skipped: install absent)\n";
constexpr std::array<std::pair<int, int>, 5> kSizes{{{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1920, 1080}}};

// The book under a real pointer: every press and every drag goes through BookScreen::input.
struct Hand {
    BookRig& r;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    ui::DragLatch latch;
    Hand(BookRig& rig, int w, int h) : r(rig) {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), goc::assets::Rgba{0, 0, 0, 255});
    }
    void at(float x, float y, bool down, bool pressed = false) {
        goc::platform::InputFrame in;
        in.mouse_x = in.click_x = x;
        in.mouse_y = in.click_y = y;
        in.lmb_down = down;
        in.clicked = pressed;
        goc::game::FrameContext fc{fb, cam, 1, sel};
        r.screen->input(fc, in, latch, r.drag);
    }
    // The middle of a live widget of the Resources pages; false = it takes no press.
    bool where(int id, float& x, float& y) const {
        ui::WidgetList wl;
        r.screen->resources.layout(ui::page_space(fb.w, fb.h), wl);
        const ui::Widget* w = rev3::find_widget(wl, id);
        if (!w) return false;
        x = static_cast<float>(w->rect.x) + static_cast<float>(w->rect.w) / 2.0f;
        y = static_cast<float>(w->rect.y) + static_cast<float>(w->rect.h) / 2.0f;
        return true;
    }
    bool click(int id) {
        float x = 0.0f, y = 0.0f;
        if (!where(id, x, y)) return false;
        at(x, y, false);
        at(x, y, true, true);
        at(x, y, false);
        return true;
    }
    void drag(float x0, float y0, float x1, float y1) {
        at(x0, y0, false);
        at(x0, y0, true, true);
        at(x1, y1, true);
        at(x1, y1, true);
        at(x1, y1, false);
    }
};

// The human gang's accountant (1) and lawyer (2), entity index + 1; the scene's own, else any free one.
std::uint32_t staff(BookRig& r, int target) {
    auto& gd = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs())[goc::game::human_gang_slot(r.world)];
    std::uint32_t& slot = target == 1 ? gd.accountant_index1 : gd.attorney_index1;
    auto& all = r.world.entities_mutable().all_mutable();
    for (std::size_t i = 0; slot == 0 && i < all.size(); ++i)
        if (all[i].raw_tag == (target == 1 ? 26 : 27) && all[i].alive) {
            all[i].gang = r.human();
            slot = static_cast<std::uint32_t>(i) + 1;
        }
    return slot;
}

// What the shop sells from: guns of a lieutenant, cars of a lieutenant, the accountant, the lawyer.
struct Stock {
    const char* name;
    bool cars;
    int target;
};
constexpr std::array<Stock, 4> kStock{{{"guns", false, 0}, {"cars", true, 0}, {"accountant's car", true, 1}, {"lawyer's car", true, 2}}};

void open_shop(BookRig& r, const Stock& s) {
    if (s.cars) book::ResourcesPage::enter_vehicles(r.st, r.confirm, s.target);
    else book::ResourcesPage::enter_weapons(r.st, r.confirm);
    r.st.res_view = s.cars ? book::kResVehiclePurchase : book::kResBlackMarket;
}
int held(const World& w, std::uint32_t who, bool cars, int k) {
    return cars ? w.res_person_vehicles(who, k) : w.res_person_weapons(who, k);
}
int price(const World& w, bool cars, int k) {
    return cars ? World::res_vehicle_price(k, w.arms_percent()) : World::res_weapon_price(k, w.arms_percent());
}
}  // namespace

// The manual, pages 65 / 66, and 0x5E98F0: in the shop a press on Move/Sell puts half the price on the clip and
// sells nothing yet, Accept sells one, the last one takes the clip away, Reject only takes the sale back.
GOC_TEST(v19_the_shops_move_sell_button_sells) {
    BookRig r("v19_sell");
    if (!r.load()) { std::printf(kSkip); return; }
    for (const auto& [w, h] : kSizes)
        for (const Stock& s : kStock) {
            if (s.target != 0 && staff(r, s.target) == 0) { EXPECT(!"no accountant or lawyer in the scene"); continue; }
            const std::size_t hg = goc::game::human_gang_slot(r.world);
            open_shop(r, s);
            const std::uint32_t who = r.screen->resources.target_index1();
            Hand hand(r, w, h);
            int sold = 0;
            for (int k = 0; k < (s.cars ? World::kResVehicleRows : World::kResKinds); ++k) {
                const int full = price(r.world, s.cars, k), id = book::kResMoveId0 + 2 * k;
                r.world.debug_set_gang_cash(hg, 1000000);
                const int had = held(r.world, who, s.cars, k);
                const int buys = s.target != 0 ? 1 : 2;
                for (int n = 0; n < buys; ++n) EXPECT(r.world.res_apply(s.cars ? 33 : 29, who, k, full));
                const int have = had + buys;
                EXPECT_EQ(held(r.world, who, s.cars, k), have);
                r.world.debug_set_gang_cash(hg, 100);
                EXPECT(!hand.click(book::kResAcceptId));
                EXPECT(hand.click(id));
                EXPECT_EQ(r.st.res_price, full / 2);
                EXPECT(r.st.res_sell && !r.st.res_buy && r.st.res_kind == k && r.st.res_move_lit == k);
                EXPECT_EQ(held(r.world, who, s.cars, k), have);
                EXPECT_EQ(r.world.gangs()[hg].cash, 100);
                EXPECT(hand.click(book::kResRejectId));
                EXPECT_EQ(r.st.res_price, 0);
                EXPECT_EQ(held(r.world, who, s.cars, k), have);
                EXPECT(hand.click(id));
                for (int left = have - 1; left >= 0; --left) {
                    EXPECT(hand.click(book::kResAcceptId));
                    ++sold;
                    EXPECT_EQ(held(r.world, who, s.cars, k), left);
                    EXPECT_EQ(r.world.gangs()[hg].cash, 100 + (have - left) * static_cast<std::int64_t>(full / 2));
                    EXPECT_EQ(r.st.res_price, left != 0 ? full / 2 : 0);
                    EXPECT_EQ(r.st.res_move_lit, -1);
                }
                EXPECT(!hand.click(id));                    // he has none: the button is dim
                EXPECT(!hand.click(book::kResAcceptId));
            }
            std::printf("  %dx%d %s: %d sold\n", w, h, s.name, sold);
            EXPECT(sold >= (s.cars ? 3 : 12));
        }
}

// The other way the manual gives: the icon dragged onto the shop's page, at every screen size.
GOC_TEST(v19_a_drag_onto_the_shops_page_sells_too) {
    BookRig r("v19_drag");
    if (!r.load()) { std::printf(kSkip); return; }
    for (const auto& [w, h] : kSizes)
        for (const Stock& s : kStock) {
            if (s.target != 0 && staff(r, s.target) == 0) { EXPECT(!"no accountant or lawyer in the scene"); continue; }
            const std::size_t hg = goc::game::human_gang_slot(r.world);
            open_shop(r, s);
            const std::uint32_t who = r.screen->resources.target_index1();
            const ui::PageSpace ps = ui::page_space(w, h);
            Hand hand(r, w, h);
            const int k = 0, full = price(r.world, s.cars, k);
            r.world.debug_set_gang_cash(hg, 1000000);
            EXPECT(r.world.res_apply(s.cars ? 33 : 29, who, k, full));
            const int have = held(r.world, who, s.cars, k);
            r.world.debug_set_gang_cash(hg, 0);
            const ui::B icon = s.cars ? ui::B{90, 205, 115, 260} : ui::B{80, 190, 100, 245};   // on the first row's picture
            hand.drag(static_cast<float>(ps.BX(icon)), static_cast<float>(ps.BY(icon)), static_cast<float>(ps.X(450)),
                      static_cast<float>(ps.Y(200)));
            EXPECT_EQ(held(r.world, who, s.cars, k), have - 1);
            EXPECT_EQ(r.world.gangs()[hg].cash, full / 2);
            std::printf("  %dx%d %s: %d -> %d\n", w, h, s.name, have, held(r.world, who, s.cars, k));
        }
}

// 0x5E98F0 @0x5E9EB4-0x5E9F54: a sale belongs to the man it was asked for, a purchase goes on for the next one.
GOC_TEST(v19_another_lieutenants_tab_takes_the_sale_off_the_clip) {
    BookRig r("v19_tab");
    if (!r.load()) { std::printf(kSkip); return; }
    EXPECT(r.st.roster.size() >= 2);
    if (r.st.roster.size() < 2) return;
    open_shop(r, kStock[0]);
    r.st.roster_sel = 0;
    const std::uint32_t who = r.screen->resources.target_index1();
    EXPECT(r.world.res_apply(29, who, 0, 0));
    Hand hand(r, 640, 480);
    const auto tab = [&](int i) {
        ui::WidgetList wl;
        r.screen->chrome.tail().layout(ui::page_space(640, 480), wl);
        const ui::Widget* t = rev3::find_widget(wl, book::kRosterId0 + i);
        EXPECT(t && t->on_click);
        if (t && t->on_click) t->on_click();
    };
    EXPECT(hand.click(book::kResMoveId0));
    tab(0);   // his own tab: nothing changes
    EXPECT(r.st.res_sell && r.st.res_price > 0 && r.st.res_move_lit == 0);
    tab(1);
    EXPECT_EQ(r.st.res_price, 0);
    EXPECT(!r.st.res_sell && r.st.res_move_lit == -1);
    EXPECT(!hand.click(book::kResAcceptId));
    EXPECT(hand.click(book::kResPickId0));   // a purchase
    EXPECT(r.st.res_buy && r.st.res_price > 0);
    const auto asked = r.st.res_price;
    tab(0);
    EXPECT(r.st.res_buy);
    EXPECT_EQ(r.st.res_price, asked);
}

// 0x475570 @0x4758DC / 0x4747C0 @0x474B30: the page shows 1 while his car slot is filled, and Give Vehicle and the
// shop fill it. He need not sit in it.
GOC_TEST(v19_the_staffs_car_shows_on_their_own_page) {
    BookRig r("v19_digit");
    if (!r.load()) { std::printf(kSkip); return; }
    for (const auto& [w, h] : {std::pair{640, 480}, {800, 600}, {1920, 1080}})
        for (const int target : {1, 2}) {
            const std::uint32_t who = staff(r, target);
            EXPECT(who != 0);
            if (who == 0) continue;
            const ui::PageSpace ps = ui::page_space(w, h);
            const auto digit = [&] {
                goc::present::Framebuffer fb;
                fb.w = w;
                fb.h = h;
                fb.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), goc::assets::Rgba{0, 0, 0, 255});
                const book::BookPaint p{fb, ps, r.assets};
                if (target == 1) r.screen->accountant.draw(p, -1.0f, -1.0f);
                else r.screen->lawyer.draw(p);
                std::vector<std::uint8_t> px;
                const int x0 = ps.BX(ui::kBCardDigit[2]), y0 = ps.BY(ui::kBCardDigit[2]);
                for (int y = y0; y < y0 + ps.W(13); ++y)
                    for (int x = x0; x < x0 + ps.W(18); ++x) {
                        const auto& c = fb.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
                        px.insert(px.end(), {c.r, c.g, c.b});
                    }
                return px;
            };
            book::set_pages(r.st, r.confirm, target == 1 ? BookLeft::Accountant : BookLeft::Lawyer, BookRight::Map);
            const auto none = digit();
            EXPECT(r.world.res_vehicle_pool(goc::game::human_gang_slot(r.world), 0) > 0);
            EXPECT(r.world.res_apply(31, who, 0, 0));
            EXPECT_EQ(r.world.entities().all()[who - 1].vehicle_index1, 0u);   // he does not sit in it
            const auto one = digit();
            EXPECT(r.world.res_apply(32, who, 0, 0));
            const auto back = digit();
            EXPECT(none == back);
            EXPECT(none != one);
        }
}

// 0x530AD0 / 0x530C50: his slot holds one car. With it every Give and every pick is dim and the clip goes; without
// it they are live again. An older save may have given him more: each of them can still be sold or sent back.
GOC_TEST(v19_the_accountant_and_the_lawyer_have_one_car_each) {
    for (const int target : {1, 2}) {
        BookRig r("v19_one");
        if (!r.load()) { std::printf(kSkip); return; }
        const std::uint32_t who = staff(r, target);
        EXPECT(who != 0);
        if (who == 0) continue;
        World& w = r.world;
        const std::size_t hg = goc::game::human_gang_slot(w);
        w.debug_set_gang_cash(hg, 1000000);
        for (int row = 0; row < World::kResVehicleRows; ++row) w.debug_mint_garage_cars(hg, row, 2);
        Hand hand(r, 800, 600);
        const auto live = [&](int id0, int step) {
            int n = 0;
            float x = 0.0f, y = 0.0f;
            for (int row = 0; row < World::kResVehicleRows; ++row) n += hand.where(id0 + step * row, x, y);
            return n;
        };
        const auto cars = [&] { return w.res_person_vehicles(who, 0) + w.res_person_vehicles(who, 1) + w.res_person_vehicles(who, 2); };
        EXPECT_EQ(cars(), 0);
        book::ResourcesPage::enter_vehicles(r.st, r.confirm, target);
        EXPECT_EQ(live(book::kResGiveId0, 2), 3);
        EXPECT(hand.click(book::kResGiveId0 + 2));   // a van from the pool
        EXPECT_EQ(cars(), 1);
        EXPECT_EQ(live(book::kResGiveId0, 2), 0);
        EXPECT(hand.click(book::kResShopId));
        EXPECT_EQ(live(book::kResPickId0, 1), 0);
        for (int row = 0; row < World::kResVehicleRows; ++row) {
            EXPECT(!w.res_apply(31, who, row, 0));
            EXPECT(!w.res_apply(33, who, row, 1));
        }
        EXPECT_EQ(cars(), 1);
        EXPECT(hand.click(book::kResMoveId0 + 2));
        EXPECT(hand.click(book::kResAcceptId));      // sold
        EXPECT_EQ(cars(), 0);
        EXPECT_EQ(live(book::kResPickId0, 1), 3);
        EXPECT(hand.click(book::kResPickId0 + 2));
        EXPECT(hand.click(book::kResAcceptId));      // bought: the clip goes with it
        EXPECT_EQ(cars(), 1);
        EXPECT_EQ(r.st.res_price, 0);
        EXPECT(!hand.click(book::kResAcceptId));
        // Three cars, as 1.8 allowed.
        for (int row = 0; row < 2; ++row) EXPECT(w.mint_gang_car(hg, row, who) != SIZE_MAX);
        EXPECT_EQ(cars(), 3);
        EXPECT(hand.click(book::kResMoveId0));
        EXPECT(hand.click(book::kResAcceptId));
        EXPECT(hand.click(book::kResBackId));
        EXPECT(hand.click(book::kResMoveId0 + 2));
        EXPECT_EQ(cars(), 1);
        // A lieutenant's list goes on past one.
        r.st.res_target = 0;
        const std::uint32_t lt = r.screen->resources.target_index1();
        const int had = w.res_person_vehicles(lt, 0);
        EXPECT(hand.click(book::kResGiveId0));
        EXPECT(hand.click(book::kResGiveId0));
        EXPECT_EQ(w.res_person_vehicles(lt, 0), had + 2);
    }
}
