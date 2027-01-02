// The players' reports of 1.8 that went into 1.9: the lawyer's page, illegal places behind shops, the audit, the bribes.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "assets/spr/spr.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/setup_picker.h"
#include "game/ui/page_space.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
namespace ui = goc::game::ui;
namespace book = goc::game::ui::book;
using goc::core::EntityKind;
using goc::core::World;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;
using goc::game::ui::PageSpace;
using rev3::BookRig;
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

bool same(const goc::assets::Rgba& a, const goc::assets::Rgba& b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

// How many of the picture's own pixels stand on the page with its corner at x, y; `of` = how many it has.
int shown(const Shot& s, const goc::assets::Sprite& p, int x, int y, int* of) {
    int n = 0;
    *of = 0;
    for (int j = 0; j < p.h; ++j)
        for (int i = 0; i < p.w; ++i) {
            const auto& c = p.pixels[static_cast<std::size_t>(j) * p.w + i];
            if (c.a == 0) continue;
            ++*of;
            const int px = x + i, py = y + j;
            if (px < 0 || py < 0 || px >= s.fb.w || py >= s.fb.h) continue;
            if (same(s.fb.px[static_cast<std::size_t>(py) * s.fb.w + px], c)) ++n;
        }
    return n;
}

std::string caption_over(BookRig& r, Shot& s, const PageSpace& ps, int id, std::uint32_t& ms) {
    ui::WidgetList wl;
    if (r.st.left_mode == BookLeft::Lawyer) book::BookScreen::page_layout(r.screen->lawyer, ps, wl, -1.0f, -1.0f);
    else book::BookScreen::page_layout(r.screen->accountant, ps, wl, -1.0f, -1.0f);
    for (const ui::Widget& w : wl.widgets()) {
        if (w.id != id) continue;
        r.st.clock_ms = ms += 40;
        r.st.tip_posted = {};
        r.screen->set_pointer(static_cast<float>(w.rect.x + w.rect.w / 2), static_cast<float>(w.rect.y + w.rect.h / 2));
        r.screen->draw(s.fc);
        return r.st.tip_posted.text;
    }
    return "(not there)";
}

std::size_t accountant_of(BookRig& r) {
    const int h = r.human();
    const std::uint32_t a1 = h < 0 ? 0 : r.world.gangs()[static_cast<std::size_t>(h)].accountant_index1;
    return a1 == 0 ? SIZE_MAX : a1 - 1;
}

void play(World& w) {
    if (w.planning()) w.begin_working_week();
    w.scheduler().set_speed_level(4);
    w.advance(0.25);
}
void run_to_next_week(World& w) {
    const std::uint32_t wk = w.week();
    for (int t = 0; t < 30000 && w.week() == wk; ++t) play(w);
    EXPECT_EQ(w.week(), wk + 1);
}
}  // namespace

// The greyed buttons of the lawyer's orders. 0x7AD048, the 800 page's strip record: dim pictures from 18 (0x7A8358, the
// 640 page's: from 19; that sheet has one lit face more). Ours took 19 on both, so Run for Office showed half a badge.
GOC_TEST(h181_the_lawyers_greyed_orders_show_their_own_pictures) {
    BookRig r("h181_strip");
    if (!r.load()) { std::printf(kSkip); return; }
    r.st.news = false;
    book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map);
    r.st.law_orders = true;
    for (const bool hi : {false, true}) {
        const PageSpace ps = hi ? ui::page_space(800, 600) : ui::page_space(640, 480);
        Shot s(hi ? 800 : 640, hi ? 600 : 480);
        const auto st = r.screen->lawyer.order_states();
        std::printf("  %s states %d %d %d %d\n", hi ? "800" : "640", st[0], st[1], st[2], st[3]);
        EXPECT_EQ(st[3], 2);
        r.screen->lawyer.draw(book::BookPaint{s.fb, ps, r.assets});
        const auto& bank = hi ? r.assets.mh_lwl : r.assets.mg_lwl;
        EXPECT(bank.has_value());
        if (!bank) return;
        for (std::size_t i = 2; i < 4; ++i) {
            if (st[i] != 2) continue;
            ui::WidgetList wl;
            r.screen->lawyer.layout(ps, wl);
            const ui::Widget* w = rev3::find_widget(wl, book::kLawOrderId0 + static_cast<int>(i));
            EXPECT(w != nullptr && !w->on_click && !w->live);
            if (!w) continue;
            const auto& pic = (*bank)[(hi ? 18u : 19u) + i];
            int best = 0, of = 0;
            for (int dy = -4; dy <= 4; ++dy)
                for (int dx = -4; dx <= 4; ++dx)
                    best = std::max(best, shown(s, pic, w->rect.x + dx, w->rect.y + dy, &of));
            std::printf("  %s order %zu: %d of %d\n", hi ? "800" : "640", i, best, of);
            EXPECT(best == of);
        }
    }
}

// The rolodex: with nothing to leaf through the two arrows give way to the two halves of its knob. On the 800 sheet they are
// 12 pixels wide and carry their own offsets, (12, 0) and (12, 16).
GOC_TEST(h181_the_rolodexs_knob_stands_where_its_picture_says) {
    BookRig r("h181_rolo");
    if (!r.load()) { std::printf(kSkip); return; }
    r.st.news = false;
    book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map);
    r.st.law_report = book::kLawRepCrimes;
    const PageSpace ps = ui::page_space(800, 600);
    Shot s(800, 600);
    r.screen->lawyer.draw(book::BookPaint{s.fb, ps, r.assets});
    const auto& bank = r.assets.mh_lwl;
    EXPECT(bank.has_value() && bank->size() > 44);
    if (!bank || bank->size() <= 44) return;
    const int ox = ps.ox, oy = ps.oy;
    int of = 0;
    const int up = shown(s, (*bank)[44], ox + 312 + 12, oy + 392 + 16, &of);
    EXPECT_EQ(up, of);
    const int down = shown(s, (*bank)[43], ox + 312 + 12, oy + 451, &of);
    EXPECT_EQ(down, of);
    std::printf("  knob %d %d of %d\n", up, down, of);
}

// A greyed button says what it is as well: 0x62ACA0 writes the caption before it looks at the button's state.
GOC_TEST(h181_greyed_buttons_say_what_they_are) {
    BookRig r("h181_tips");
    if (!r.load() || r.assets.tooltips.size() < 490) { std::printf(kSkip); return; }
    r.st.news = false;
    std::uint32_t ms = 5000;
    for (const bool hi : {false, true}) {
        const PageSpace ps = hi ? ui::page_space(800, 600) : ui::page_space(640, 480);
        Shot s(hi ? 800 : 640, hi ? 600 : 480);
        const auto word = [&](int row) { return r.assets.tooltips[static_cast<std::size_t>(row)]; };
        book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map);
        r.st.law_orders = true;
        for (int i = 0; i < 4; ++i) EXPECT_EQ(caption_over(r, s, ps, book::kLawOrderId0 + i, ms), word(331 + i));
        r.st.law_orders = false;
        const auto rs = r.screen->lawyer.report_states();
        int dim = 0;
        for (int i = 0; i < 6; ++i) {
            dim += rs[static_cast<std::size_t>(i)] == 2;
            EXPECT_EQ(caption_over(r, s, ps, book::kLawReportId0 + i, ms), word(478 + i));
        }
        EXPECT(dim > 0);
        book::set_pages(r.st, r.confirm, BookLeft::Accountant, BookRight::Map);
        r.st.acct_strip = book::BookState::kAcctStripReports;
        for (int i = 0; i < 5; ++i) {
            const std::string t = caption_over(r, s, ps, book::kAcctReportId0 + i, ms);
            EXPECT(!t.empty() && t != "(not there)");
        }
    }
}

// The set-up of an illegal place asks for no land value: 0x556110 (case 2) and the order 0x4CD2E0 read none; only the quote
// 0x5271C0 does. Ours refused the card games above 100, while the gambling dens went up to 128.
GOC_TEST(h181_an_illegal_place_goes_on_land_of_any_value) {
    BookRig r("h181_land");
    if (!r.load() || !r.world.grid() || !r.world.econ_state()) { std::printf(kSkip); return; }
    auto& g = const_cast<goc::core::CityGrid&>(*r.world.grid());
    const int h = r.human();
    const auto& recs = r.world.econ_state()->illegal_records;
    for (std::size_t k = 0; k < recs.size(); ++k) std::printf("  kind %zu: %d..%d\n", k, recs[k].lv_min, recs[k].lv_max);
    int done = 0;
    for (std::uint32_t by = 1; by + 1 < g.height() && done < 2; ++by)
        for (std::uint32_t bx = 1; bx + 1 < g.width() && done < 2; ++bx) {
            goc::core::Cell* c = g.at_mutable(bx * 5 + 2, by * 5 + 2);
            goc::core::Cell* shop = g.at_mutable(bx * 5 + 2, by * 5 + 1);
            if (!c || !shop || c->type != 1 || c->premises || shop->type != 3 || shop->master_col != 0xFFFF) continue;
            c->land_value = done == 0 ? 120 : 255;
            int kind = -1;
            for (std::size_t k = 0; k < recs.size() && k < 15 && kind < 0; ++k)
                if (c->land_value > recs[k].lv_max) kind = static_cast<int>(k);
            EXPECT(kind >= 0);
            if (kind < 0) return;
            book::SetupPicker p;
            p.kind = kind;
            p.mode = 2;
            p.size = 1;
            p.sites.ill.reset(static_cast<int>(g.fine_width()), static_cast<int>(g.fine_height()));
            const int fc = c->fine_col, fr = c->fine_row;
            EXPECT(!book::setup_site_ok(r.world, p, fc, fr, h));   // not one of the row's places
            p.sites.ill.set(fc, fr);
            EXPECT(book::setup_site_ok(r.world, p, fc, fr, h));
            auto& ops = (goc::core::IBusinessOps&)r.world;
            EXPECT(ops.install_illegal(c->fine_col, c->fine_row, kind, h, 500, shop->fine_col, shop->fine_row, SIZE_MAX));
            EXPECT(c->premises.has_value() && c->premises->ill_type == kind);
            std::printf("  kind %d on land %d\n", kind, c->land_value);
            ++done;
        }
    EXPECT_EQ(done, 2);
}

// The Audit card's list is the gang's own lieutenants and managers whatever the Clipboard showed before. Ours opened on them
// only while it had never been open: later it kept the last list, such as the mayor, the police chief and the judges.
GOC_TEST(h181_the_audit_can_be_ordered_week_after_week) {
    BookRig r("h181_audit");
    if (!r.load()) { std::printf(kSkip); return; }
    if (r.assets.crime_table) r.world.set_crime_table(&*r.assets.crime_table);
    r.st.news = false;
    const std::size_t acct = accountant_of(r);
    EXPECT(acct != SIZE_MAX);
    if (acct == SIZE_MAX) return;
    const PageSpace ps = ui::page_space(800, 600);
    for (int week = 0; week < 4; ++week) {
        book::set_pages(r.st, r.confirm, BookLeft::Accountant, BookRight::Map);
        const auto& all = r.world.entities().all();
        const auto& a = all[acct];
        std::printf("  week %u: accountant alive %d arrested %d custody %d gang %d, toggle off %d, state %d, reports", r.world.week(),
                    a.alive, a.arrested, a.custody, a.gang, r.screen->accountant.orders_toggle_disabled(),
                    r.screen->accountant.audit_order_state());
        for (const int s : r.screen->accountant.report_states()) std::printf(" %d", s);
        if (week == 2) {   // the player has had a look at the Clipboard: the officials
            book::clipboard_open(r.bx());
            EXPECT(r.st.cb.open && r.st.cb.mode == 0);
            book::clipboard_close(r.bx());
        }
        r.st.acct_strip = book::BookState::kAcctStripOrders;
        EXPECT(!r.screen->accountant.orders_toggle_disabled());
        EXPECT(rev3::press(r.screen->accountant, ps, book::kAcctAuditOrderId));
        std::printf("; card %d clip open %d mode %d cat %d sub %d rows %zu", r.st.acct_card, r.st.cb.open, r.st.cb.mode, r.st.cb.cat,
                    r.st.cb.sub, r.st.cb.rows.size());
        for (const auto& row : r.st.cb.rows) std::printf(" [%zu %s]", row.ent, row.text.c_str());
        EXPECT(r.st.cb.open);
        EXPECT_EQ(r.st.cb.mode, 2);
        EXPECT(!r.st.cb.rows.empty());
        if (r.st.cb.rows.empty()) { std::printf("\n"); return; }
        r.st.cb.sel = -1;
        book::clipboard_step(r.bx(), 1);
        EXPECT(r.st.acct_card_target != SIZE_MAX);
        EXPECT(rev3::press(r.screen->accountant, ps, book::kAcctCardConfirmId));
        EXPECT(!r.st.acct_card);
        EXPECT(a.accountant_posted);
        run_to_next_week(r.world);
        std::printf("; audited %u\n", r.world.entities().all()[acct].audit_target1);
    }
}

// The Bribe Officials card lists no policeman (0x5ADFF2 begins with class 0x15). With the option he is on it, and an
// investigator who takes the money drops the crime he works on (0x75F940 case 0x12).
GOC_TEST(ob73_the_lawyer_can_bribe_an_investigator) {
    for (const bool fix : {false, true}) {
        BookRig r(fix ? "ob73_on" : "ob73_off");
        if (!r.load()) { std::printf(kSkip); return; }
        r.world.set_fix_original_bugs(fix);
        r.st.news = false;
        const int h = r.human();
        const auto hs = static_cast<std::size_t>(h);
        const std::uint32_t l1 = r.world.gangs()[hs].attorney_index1;
        EXPECT(l1 != 0);
        if (l1 == 0) return;
        r.world.debug_set_gang_cash(hs, 1000000);
        // An investigator works on a crime of one of our men.
        auto& all = r.world.entities_mutable().all_mutable();
        std::size_t inv = SIZE_MAX, man = SIZE_MAX;
        int officers = 0, housed = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].kind != EntityKind::Person || !all[i].alive) continue;
            if (all[i].raw_tag == 18 && inv == SIZE_MAX) inv = i;
            if (all[i].raw_tag == 29 && all[i].gang == h && man == SIZE_MAX) man = i;
            if (all[i].raw_tag != 17 && all[i].raw_tag != 18) continue;
            ++officers;
            const goc::core::Cell* c = r.world.grid()->at(all[i].home_col, all[i].home_row);
            housed += c && c->type >= 1 && c->type <= 10;
            if (officers <= 3 || i == inv)
                std::printf("  officer %zu tag %d at (%d,%d) home (%d,%d) type %d anchor (%d,%d)\n", i, all[i].raw_tag, all[i].fine_col,
                            all[i].fine_row, all[i].home_col, all[i].home_row, c ? c->type : -1, all[i].anchor_col, all[i].anchor_row);
        }
        std::printf("  %s: %d officers, %d with a home the lawyer can go to, investigator %zu\n", fix ? "on" : "off", officers, housed, inv);
        EXPECT(inv != SIZE_MAX && man != SIZE_MAX);
        if (inv == SIZE_MAX || man == SIZE_MAX) return;
        EXPECT_EQ(housed, officers);
        goc::core::DefaultRng rng(7);
        const std::uint32_t serial = r.world.justice().file_crime(0x12, r.world.entities_mutable(), man, 0, all[man].fine_col,
                                                                  all[man].fine_row, r.world.grid(), rng);
        const auto crime = [&]() -> goc::core::CrimeEvent* {
            for (auto& c : r.world.justice().crimes_mutable())
                if (c.serial == serial) return &c;
            return nullptr;
        };
        EXPECT(crime() != nullptr);
        if (!crime()) return;
        crime()->state = goc::core::CrimeState::Investigating;
        crime()->investigator_index1 = static_cast<std::uint32_t>(inv) + 1;
        // The card: Orders, Bribe Officials, the Police tab.
        const PageSpace ps = ui::page_space(800, 600);
        book::set_pages(r.st, r.confirm, BookLeft::Lawyer, BookRight::Map);
        r.st.law_orders = true;
        EXPECT(rev3::press(r.screen->lawyer, ps, book::kLawOrderId0));
        EXPECT(r.st.cb.open);
        r.st.cb.mode = 0;
        r.st.cb.cat = 1;
        r.st.cb.sub = 0;
        r.st.cb.search.clear();
        book::clipboard_refresh(r.bx());
        int row = -1;
        for (std::size_t k = 0; k < r.st.cb.rows.size(); ++k)
            if (r.st.cb.rows[k].ent == inv) row = static_cast<int>(k);
        std::printf("  %s: police tab %zu rows, his is %d\n", fix ? "on" : "off", r.st.cb.rows.size(), row);
        EXPECT_EQ(row >= 0, fix);
        if (row < 0) continue;
        r.st.cb.sel = row - 1;
        book::clipboard_step(r.bx(), 1);
        EXPECT_EQ(r.st.law_pick, book::kLawPickInvestigator);
        EXPECT_EQ(r.st.law_pick_ent, inv);
        const int quote = r.world.bribe_official_quote(hs, World::BribeTarget::Investigator, static_cast<std::uint32_t>(inv) + 1);
        EXPECT(quote >= 2000);   // Constants 110: an investigator on our own crime (0x74AA20)
        all[l1 - 1].intelligence = 255;
        EXPECT(rev3::press(r.screen->lawyer, ps, book::kLawConfirmId));
        const auto* q = r.world.orders().queue(l1 - 1);
        const goc::core::Order* o = q ? q->current() : nullptr;
        EXPECT(o != nullptr && o->kind == goc::core::OrderKind::BribeOfficial);
        if (!o) return;
        const std::uint32_t wk = r.world.week();
        for (int t = 0; t < 30000 && r.world.week() == wk && crime() && crime()->state == goc::core::CrimeState::Investigating; ++t) play(r.world);
        EXPECT(!crime() || crime()->state == goc::core::CrimeState::Dropped);
        EXPECT((r.world.entities().all()[inv].bribed_mask & (1u << h)) != 0);
        std::printf("  quote %d, crime now %d, week %u\n", quote, crime() ? static_cast<int>(crime()->state) : -1, r.world.week());
    }
}
