// Lane cards (2026-12-08). Retail-rule pins, each
// with its anchors.
#include <algorithm>
#include <array>
#include <functional>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/entity/person_class.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/police/payroll.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/payroll_card.h"
#include "game/ui/page_space.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using namespace goc::game::ui::book;
using goc::core::EntityKind;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;

// The human gang's attorney (one of his men drafted if the scene has none) with `n` fresh
// constables on his payroll through the retail enlist (0x75D3B0). Returns the officers.
std::vector<std::size_t> payroll_scene(rev3::BookRig& r, int n) {
    std::vector<std::size_t> cops;
    const int h = r.human();
    if (h < 0) return cops;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    auto& all = r.world.entities_mutable().all_mutable();
    std::uint32_t l1 = gangs[static_cast<std::size_t>(h)].attorney_index1;
    if (l1 == 0 || l1 > all.size()) {
        for (std::size_t i = 0; i < all.size() && l1 == 0; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h)
                l1 = static_cast<std::uint32_t>(i) + 1;
        gangs[static_cast<std::size_t>(h)].attorney_index1 = l1;
    }
    if (l1 == 0) return cops;
    all[l1 - 1].payroll.clear();
    for (std::size_t i = 0; i < all.size() && static_cast<int>(cops.size()) < n; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17 &&
            goc::core::payroll_enlist(all[l1 - 1], i, r.world.entities_mutable()))
            cops.push_back(i);
    return cops;
}

const goc::core::Entity& attorney(rev3::BookRig& r) {
    const int h = r.human();
    return r.world.entities().all()[r.world.gangs()[static_cast<std::size_t>(h)].attorney_index1 - 1];
}

}  // namespace

// . 0x5B85F0: on page 7 report 2 (Police on Payroll) a Clipboard pick
// runs only 0x51F1A0: card shown (+14559), the officer, his node's fee (0x75D950) and the total
// (0x75DA00), the name rows' state (0x5A2AB0(g) - 64 > 0x5A42B0(g), signed) - and no order
// target is staged. 'm' (0x686B90 single-player arm -> 0x686CA0): 0x75D6E0 lets him go (node
// off, hostility + 3h, flag A cleared), 0x5207B0(0) hides the card, the Clipboard shows the list
// left (0x5083A0 -> 0x50E000) or, with none, closes and ends the report (+5324 = -1).
GOC_TEST(cards_payroll_card_0x51F1A0_shows_and_m_dismisses_0x686CA0) {
    rev3::BookRig r("cards_pay");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const auto& bx = r.bx();
    const std::vector<std::size_t> cops = payroll_scene(r, 2);
    EXPECT_EQ(cops.size(), static_cast<std::size_t>(2));
    if (cops.size() < 2) return;
    const int h = r.human();
    const auto hs = static_cast<std::size_t>(h);
    r.st.left_mode = BookLeft::Accountant;
    r.st.acct_report = 2;
    EXPECT(clipboard_open_payroll(bx));
    EXPECT_EQ(r.st.cb.rows.size(), static_cast<std::size_t>(2));
    const std::size_t first = r.st.cb.rows[0].ent;
    // The name-row state rule: h - 64 > f. 164 / 100 is not over (100 > 100 false).
    r.ent(first).attitude_hostility[hs] = 164;
    r.ent(first).attitude_fear[hs] = 100;
    r.st.target_staged = false;
    clipboard_step(bx, 1);
    EXPECT_EQ(r.st.pay_card, first);
    EXPECT(!r.st.pay_card_hostile);
    EXPECT(!r.st.target_staged);   // L30 returns: nothing else runs
    std::int32_t fee = -1, total = 0;
    for (const auto& n : attorney(r).payroll) {
        if (n.officer_index1 == first + 1 && fee < 0) fee = n.fee;
        total += n.fee;
    }
    EXPECT_EQ(r.st.pay_card_fee, fee);
    EXPECT_EQ(r.st.pay_card_total, total);
    // 165 / 100 is over: the rows take state 1 (colour 179).
    r.ent(first).attitude_hostility[hs] = 165;
    r.st.cb.sel = -1;
    clipboard_step(bx, 1);
    EXPECT(r.st.pay_card_hostile);
    // The button is laid out while the card shows; 'm' dismisses.
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    goc::game::ui::WidgetList wl;
    payroll_card_layout(bx, ps, wl);
    const auto* m = rev3::find_widget(wl, kPayCardDismissId);
    EXPECT(m != nullptr);
    if (!m) return;
    const int h0 = r.world.entities().all()[first].attitude_hostility[hs];
    m->on_click();
    EXPECT_EQ(r.st.pay_card, SIZE_MAX);
    EXPECT_EQ(attorney(r).payroll.size(), static_cast<std::size_t>(1));
    EXPECT((r.world.entities().all()[first].payroll_flags & (1u << h)) == 0);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[first].attitude_hostility[hs]),
              std::min(255, h0 + 3 * h0));
    EXPECT_EQ(r.world.politics().employed_police[hs], 1);
    // One left: the Clipboard stays on the list, the report stays open.
    EXPECT(r.st.cb.open);
    EXPECT_EQ(r.st.acct_report, 2);
    EXPECT_EQ(r.st.cb.rows.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(r.st.cb.sel, -1);
    // No card: no button.
    goc::game::ui::WidgetList wl2;
    payroll_card_layout(bx, ps, wl2);
    EXPECT(rev3::find_widget(wl2, kPayCardDismissId) == nullptr);
    // The last one: the list empties, the Clipboard shuts, the report ends.
    clipboard_step(bx, 1);
    EXPECT(r.st.pay_card != SIZE_MAX);
    payroll_card_dismiss(bx);
    EXPECT(attorney(r).payroll.empty());
    EXPECT(!r.st.cb.open);
    EXPECT_EQ(r.st.acct_report, -1);
    EXPECT_EQ(r.st.pay_card, SIZE_MAX);
}

// The lawyer's Employed Police (page 8, +5324 == 5) routes the pick the
// same way; the card goes with its report (0x6C7A90 case 5, 0x50ED00 -> the report close) and with
// the page (0x5207F0 / 0x6C7A90 on the leave). Any other page / report keeps the plain pick.
GOC_TEST(cards_payroll_card_lawyer_route_and_hide_0x6C7A90) {
    rev3::BookRig r("cards_pay_law");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const auto& bx = r.bx();
    const std::vector<std::size_t> cops = payroll_scene(r, 1);
    EXPECT_EQ(cops.size(), static_cast<std::size_t>(1));
    if (cops.empty()) return;
    // Not routed: page 7 with no report.
    r.st.left_mode = BookLeft::Accountant;
    r.st.acct_report = -1;
    EXPECT(!payroll_card_route(r.st));
    r.st.left_mode = BookLeft::Lawyer;
    r.st.law_report = kLawRepSquealers;
    EXPECT(!payroll_card_route(r.st));
    r.st.law_report = kLawRepPolice;
    EXPECT(payroll_card_route(r.st));
    EXPECT(clipboard_open_payroll(bx));
    clipboard_step(bx, 1);
    EXPECT_EQ(r.st.pay_card, cops[0]);
    // The Clipboard's close ends the report and the card.
    clipboard_close(bx);
    EXPECT_EQ(r.st.pay_card, SIZE_MAX);
    EXPECT_EQ(r.st.law_report, kLawRepNone);
    // A page switch drops it too.
    r.st.law_report = kLawRepPolice;
    EXPECT(clipboard_open_payroll(bx));
    clipboard_step(bx, 1);
    EXPECT(r.st.pay_card != SIZE_MAX);
    set_pages(r.st, r.confirm, BookLeft::Gang, BookRight::Map);
    EXPECT_EQ(r.st.pay_card, SIZE_MAX);
}

namespace {

// helpers: the human gang's accountant (entity index, SIZE_MAX none) and one of
// its lieutenants (class 31: tag 28 / type 31) whose home cell's GetType is 3, 9 or 2.
std::size_t audit_accountant(rev3::BookRig& r) {
    const int h = r.human();
    if (h < 0) return SIZE_MAX;
    const std::uint32_t a1 = r.world.gangs()[static_cast<std::size_t>(h)].accountant_index1;
    const auto& all = r.world.entities().all();
    return a1 != 0 && a1 <= all.size() && all[a1 - 1].alive ? a1 - 1 : SIZE_MAX;
}

int home_type(rev3::BookRig& r, const goc::core::Entity& e) {
    const goc::core::CityGrid* g = r.world.grid();
    if (!g) return -1;
    const goc::core::Cell* c = g->at(e.home_col, e.home_row);
    if (!c) return -1;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const goc::core::Cell* m = g->at(c->master_col, c->master_row);
        if (m && c->cls == goc::core::CellClass::BusinessB) c = m;
    }
    return c->type;
}

std::size_t audit_lieutenant(rev3::BookRig& r) {
    const int h = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == h && e.raw_tag == 28 &&
            e.type_index == 31 && e.on_map()) {
            const int t = home_type(r, e);
            if (t == 2 || t == 3 || t == 9) return i;
        }
    }
    return SIZE_MAX;
}

const goc::core::Order* current_order(rev3::BookRig& r, std::size_t i) {
    const goc::core::OrderQueue* q = r.world.orders().queue(i);
    return q ? q->current() : nullptr;
}

}  // namespace

// The exec 0x4C0780 (thunk 0x40425F). ph0: a target that is not class 31 / 28
// sets the fail bit (the order ends, nothing written, no report). On a class-31 man the accountant
// walks to his home (+62 / +63) and, on a type 3 / 9 / 2 cell, writes his +0xF4 = the man and plays
// sound 14 (local gang), then waits +8 = CrimeTime[0x24] (0x4C0390 case 0x24) before the order
// ends. No levy moves: the treasury and the tax books are untouched.
GOC_TEST(cards_audit_exec_0x4C0780_walks_home_writes_f4_then_waits) {
    rev3::BookRig r("cards_audit_exec");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    if (r.assets.crime_table) r.world.set_crime_table(&*r.assets.crime_table);
    const std::size_t acct = audit_accountant(r);
    const std::size_t lt = audit_lieutenant(r);
    std::printf("  accountant %zu, lieutenant %zu\n", acct, lt);
    EXPECT(acct != SIZE_MAX && lt != SIZE_MAX);
    if (acct == SIZE_MAX || lt == SIZE_MAX) return;
    const auto hs = static_cast<std::size_t>(r.human());
    auto& all = r.world.entities_mutable().all_mutable();
    // ph0, a wrong class: a police officer (tag 17).
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) cop = i;
    EXPECT(cop != SIZE_MAX);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Audit;
    o.target_index1 = static_cast<std::uint32_t>(cop) + 1;
    o.target_id = all[cop].id;
    r.world.orders().clear(acct);
    r.world.orders().assign(acct, o);
    r.world.debug_run_ticks(4);
    const goc::core::Order* cur = current_order(r, acct);
    EXPECT(cur == nullptr || cur->kind != goc::core::OrderKind::Audit);
    EXPECT_EQ(all[acct].audit_target1, 0u);
    // The lieutenant: the walk, the write at his home, the wait.
    const std::int64_t cash0 = r.world.gangs()[hs].cash;
    const auto due0 = r.world.politics().tax_due[hs];
    const auto paid0 = r.world.politics().tax_paid[hs];
    o.target_index1 = static_cast<std::uint32_t>(lt) + 1;
    o.target_id = all[lt].id;
    r.world.orders().clear(acct);
    r.world.orders().assign(acct, o);
    r.world.accountant_post(hs, acct, o.kind);   // 0x4C0390 L102
    EXPECT_EQ(r.screen->accountant.order_badge(), 12);
    (void)r.world.orders().take_employ_police_barks();
    int t_write = -1, t_end = -1;
    bool bark14 = false;
    for (int t = 0; t < 40000 && t_end < 0; ++t) {
        r.world.debug_run_ticks(1);
        for (const auto& b : r.world.orders().take_employ_police_barks())
            if (b.entity_index == acct && b.first == 14 && b.kind == 0) bark14 = true;
        if (t_write < 0 && all[acct].audit_target1 != 0) t_write = t;
        cur = current_order(r, acct);
        if (!cur || cur->kind != goc::core::OrderKind::Audit) t_end = t;
    }
    const int ct = r.assets.crime_table && r.assets.crime_table->size() > 36
                       ? (*r.assets.crime_table)[36].order_time
                       : -1;
    std::printf("  home type %d, write at %d, end at %d, CrimeTime[36] %d\n",
                home_type(r, all[lt]), t_write, t_end, ct);
    EXPECT(t_write >= 0);
    EXPECT_EQ(all[acct].audit_target1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT(bark14);
    EXPECT(t_end > t_write);
    // 0x4C0780 returns with +268 intact. 0x6004C0
    // still reads the posted hour when the queue is empty.
    EXPECT_EQ(r.screen->accountant.order_badge(), 12);
    // ph3: +8 = CrimeTime[0x24] counted down by the speed once per person update (every other
    // tick at speed 1): 2 x CrimeTime ticks from the write, give or take the update phase.
    if (ct > 0) EXPECT(std::abs((t_end - t_write) - 2 * ct) <= 2);
    // No levy settle (the old stand-in): the books are as they were, bar the weekly.
    if (r.world.politics().tax_due[hs] == due0) {
        EXPECT_EQ(r.world.politics().tax_paid[hs], paid0);
    }
    (void)cash0;
}

// The card: 729 (0x5E84B0) opens job card page 0x18 (0x5B1D70 case
// 0x18): "Select person" (0x5B6FB0, +12644 = 0) and the Clipboard under the mask {4} (0x50B600):
// mode 2, lists 30 / 31. A row picks the man (0x5B85F0 -> +12644); Confirm (0x5B8DC0 case 0x18)
// books kind 0x24 on him for the accountant, and the card goes. Cancel drops it; so does a page
// switch (0x5B1B60(0)).
GOC_TEST(cards_audit_card_729_picks_on_mode2_and_confirm_books_0x24) {
    rev3::BookRig r("cards_audit_card");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const std::size_t acct = audit_accountant(r);
    EXPECT(acct != SIZE_MAX);
    if (acct == SIZE_MAX) return;
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    set_pages(r.st, r.confirm, BookLeft::Accountant, BookRight::Map);
    r.st.acct_strip = BookState::kAcctStripOrders;
    goc::game::ui::WidgetList wl;
    r.screen->accountant.layout(ps, wl);
    const auto* w729 = rev3::find_widget(wl, kAcctAuditOrderId);
    EXPECT(w729 != nullptr);
    if (!w729) return;
    r.world.orders().clear(acct);
    EXPECT_EQ(r.screen->accountant.order_badge(), 0);
    EXPECT_EQ(r.screen->accountant.audit_order_state(), 0);
    w729->on_click();
    EXPECT_EQ(r.screen->accountant.audit_order_state(), 1);
    EXPECT(r.st.acct_card);
    EXPECT_EQ(r.st.acct_card_target, SIZE_MAX);
    EXPECT(r.st.cb.open);
    EXPECT_EQ(r.st.cb.mode, 2);
    EXPECT(!r.st.cb.rows.empty());
    if (r.st.cb.rows.empty()) return;
    // Confirm with no pick: refused, the card stays.
    goc::game::ui::WidgetList wl2;
    r.screen->accountant.layout(ps, wl2);
    const auto* ok = rev3::find_widget(wl2, kAcctCardConfirmId);
    EXPECT(ok != nullptr && rev3::find_widget(wl2, kAcctCardCancelId) != nullptr);
    if (!ok) return;
    ok->on_click();
    EXPECT(r.st.acct_card);
    // A row picks the man; no other target is staged.
    clipboard_step(r.bx(), 1);
    const std::size_t pick = r.st.cb.rows[0].ent;
    EXPECT_EQ(r.st.acct_card_target, pick);
    EXPECT(!r.st.target_staged);
    goc::game::ui::WidgetList wl3;
    r.screen->accountant.layout(ps, wl3);
    ok = rev3::find_widget(wl3, kAcctCardConfirmId);
    EXPECT(ok != nullptr);
    if (!ok) return;
    ok->on_click();
    const goc::core::Order* cur = current_order(r, acct);
    EXPECT(cur != nullptr && cur->kind == goc::core::OrderKind::Audit);
    if (cur) EXPECT_EQ(cur->target_index1, static_cast<std::uint32_t>(pick) + 1);
    EXPECT_EQ(r.screen->accountant.order_badge(), 12);
    r.world.orders().clear(acct);   // execution emptied the queue without a book reset
    EXPECT_EQ(r.screen->accountant.order_badge(), 12);
    r.world.clear_accountant_post(acct);
    EXPECT_EQ(r.screen->accountant.order_badge(), 0);
    EXPECT_EQ(r.screen->accountant.audit_order_state(), 0);
    EXPECT(!r.st.acct_card);
    EXPECT(!r.st.cb.open);
    // Cancel, and the page switch, drop a fresh card.
    r.screen->accountant.open_audit_card();
    EXPECT(r.st.acct_card);
    goc::game::ui::WidgetList wl4;
    r.screen->accountant.layout(ps, wl4);
    const auto* no = rev3::find_widget(wl4, kAcctCardCancelId);
    EXPECT(no != nullptr);
    if (no) no->on_click();
    EXPECT(!r.st.acct_card && !r.st.cb.open);
    r.screen->accountant.open_audit_card();
    set_pages(r.st, r.confirm, BookLeft::Gang, BookRight::Map);
    EXPECT(!r.st.acct_card);
}

// +0xF4's life: 723 (0x6004C0) is live while it is set, Panel D reads it; the
// save carries it (0x4BF4E0; GOCS v236 tail); the accountant's weekly 0x4BEF30 drops it
// once the man is no longer alive (or not class 28 / 31).
GOC_TEST(cards_audit_f4_saved_v236_and_dropped_by_the_weekly_0x4BEF30) {
    rev3::BookRig r("cards_audit_f4");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const std::size_t acct = audit_accountant(r);
    const std::size_t lt = audit_lieutenant(r);
    EXPECT(acct != SIZE_MAX && lt != SIZE_MAX);
    if (acct == SIZE_MAX || lt == SIZE_MAX) return;
    set_pages(r.st, r.confirm, BookLeft::Accountant, BookRight::Map);
    EXPECT_EQ(r.screen->accountant.report_states()[4], 2);
    r.ent(acct).audit_target1 = static_cast<std::uint32_t>(lt) + 1;
    r.ent(lt).audit_takings = 1000;
    r.ent(lt).skim_kept = 74;
    EXPECT_EQ(r.screen->accountant.report_states()[4], 0);
    EXPECT_EQ(r.screen->accountant.audited(), lt);
    r.ent(acct).accountant_posted = true;
    const std::string path = goctest::temp_fixture("goc_cards_audit_v236");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", path));
    r.ent(acct).audit_target1 = 0;
    r.ent(lt).audit_takings = 0;
    r.ent(lt).skim_kept = 0;
    r.ent(acct).accountant_posted = false;
    EXPECT(goc::core::load_world_state(r.world, "Scene1", path));
    EXPECT_EQ(r.screen->accountant.order_badge(), 12);
    EXPECT_EQ(r.world.entities().all()[acct].audit_target1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT(r.ent(lt).audit_takings == 1000);
    EXPECT_EQ(r.ent(lt).skim_kept, 74);
    // Check two actual rollovers. A fixed count of fractional frames
    // can stop just before the first boundary at the default week length.
    r.world.set_ticks_per_week(32);
    const std::uint32_t wk = r.world.week();
    int guard = 0;
    while (r.world.week() == wk && ++guard < 64) r.world.advance(r.world.scheduler().tick_seconds());
    EXPECT_EQ(r.world.week(), wk + 1);
    EXPECT_EQ(r.world.entities().all()[acct].audit_target1, static_cast<std::uint32_t>(lt) + 1);
    EXPECT_EQ(r.screen->accountant.order_badge(), 0);
    r.ent(lt).alive = false;
    const std::uint32_t wk2 = r.world.week();
    guard = 0;
    while (r.world.week() == wk2 && ++guard < 64) r.world.advance(r.world.scheduler().tick_seconds());
    EXPECT_EQ(r.world.week(), wk2 + 1);
    EXPECT_EQ(r.world.entities().all()[acct].audit_target1, 0u);
}

// ---------------------------------------------------------------------------------------------
// Round 3 (lane aiweight): (AIWEIGHT).

// 0x462C00 returns gang g's bits of +0xA8 unshifted; 0x462C60 adds 1 to that unshifted value,
// clamps it to 3 and ORs it in at the gang's shift with no clear, so every gang steps 0 -> 1 -> 3.
GOC_TEST(aiweight_person_tier_0x462C60_ors_and_0x462C00_reads_unshifted) {
    goc::core::Entity e;
    EXPECT_EQ(goc::core::person_tier_bits(e, 0), 0);
    goc::core::person_tier_step(e, 0);
    EXPECT_EQ(e.person_tier, 0x01);
    goc::core::person_tier_step(e, 0);   // (1 + 1) | 1 = 3
    EXPECT_EQ(e.person_tier, 0x03);
    goc::core::person_tier_step(e, 0);   // 3 + 1 > 3 -> 3
    EXPECT_EQ(e.person_tier, 0x03);
    goc::core::person_tier_step(e, 1);   // gang 1: 0 + 1 = 1, << 2
    EXPECT_EQ(e.person_tier, 0x07);
    EXPECT_EQ(goc::core::person_tier_bits(e, 1), 0x04);   // unshifted
    goc::core::person_tier_step(e, 1);   // 4 + 1 > 3 -> 3, << 2
    EXPECT_EQ(goc::core::person_tier_bits(e, 1), 0x0C);
    goc::core::person_tier_step(e, 3);
    EXPECT_EQ(goc::core::person_tier_bits(e, 3), 0x40);
    goc::core::person_tier_step(e, 3);
    EXPECT_EQ(goc::core::person_tier_bits(e, 3), 0xC0);
    EXPECT_EQ(goc::core::person_tier_bits(e, 2), 0);
    EXPECT_EQ(goc::core::person_tier_bits(e, 4), 0);   // default case
    goc::core::person_tier_step(e, 4);                   // default case: no write
    EXPECT_EQ(e.person_tier, 0xCF);
}

namespace {
// A live man of class 26..29 / 31 (not the command) of gang `g`, or SIZE_MAX.
std::size_t aiw_field_man(rev3::BookRig& r, int g, std::size_t skip = SIZE_MAX) {
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (i == skip || e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
        const int cls = goc::core::person_class(e, static_cast<std::uint32_t>(i) + 1,
                                                nullptr);
        if (r.world.designated_boss_index1(static_cast<std::size_t>(g)) == i + 1) continue;
        if (cls == 28 || cls == 29 || cls == 31 || cls == 26 || cls == 27) return i;
    }
    return SIZE_MAX;
}
}  // namespace

// 0x6DE6D0 cases 0x18 / 0x1A (@0x6DE8CB-@0x6DE90C): an Assault / Kill report with code 0 / 3 /
// 4 on a live class 26..29 / 31 man steps his +0xA8 for the reporter's gang (0x462C60); a
// completed one, a dead target or another class does not. The byte is saved (GOCS v245).
GOC_TEST(aiweight_kill_report_0x6DE6D0_steps_the_target_tier_and_v245_saves_it) {
    rev3::BookRig r("aiw_report");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int a = 1, b = 2;
    const std::size_t rep = aiw_field_man(r, a);
    const std::size_t t1 = aiw_field_man(r, b);
    const std::size_t t2 = aiw_field_man(r, b, t1);
    EXPECT(rep != SIZE_MAX && t1 != SIZE_MAX && t2 != SIZE_MAX);
    if (rep == SIZE_MAX || t1 == SIZE_MAX || t2 == SIZE_MAX) return;
    auto& orders = r.world.orders();
    const auto report = [&](goc::core::OrderKind k, std::uint8_t code, std::size_t t) {
        orders.log_order_result(rep, r.world.entities().all()[rep], k, 0xFFFF, 0xFFFF, code, {},
                                static_cast<std::uint32_t>(t) + 1, nullptr, 0);
    };
    r.ent(t1).person_tier = 0;
    r.ent(t2).person_tier = 0;
    report(goc::core::OrderKind::KillPerson, 1, t1);   // completed: no step
    EXPECT_EQ(r.ent(t1).person_tier, 0);
    report(goc::core::OrderKind::KillPerson, 2, t1);   // out of time: no step
    EXPECT_EQ(r.ent(t1).person_tier, 0);
    report(goc::core::OrderKind::KillPerson, 4, t1);   // reporter dead: step
    EXPECT_EQ(goc::core::person_tier_bits(r.ent(t1), a), 0x04);
    report(goc::core::OrderKind::KillPerson, 0, t1);   // failed: 4 + 1 > 3 -> 3
    EXPECT_EQ(goc::core::person_tier_bits(r.ent(t1), a), 0x0C);
    report(goc::core::OrderKind::AssaultPerson, 3, t2);   // outnumbered Assault: step
    EXPECT_EQ(goc::core::person_tier_bits(r.ent(t2), a), 0x04);
    report(goc::core::OrderKind::IntimidatePerson, 4, t2);   // other kinds: no arm
    EXPECT_EQ(goc::core::person_tier_bits(r.ent(t2), a), 0x04);
    r.ent(t2).alive = false;   // +0x24 & 0x38000000 set
    report(goc::core::OrderKind::AssaultPerson, 4, t2);
    EXPECT_EQ(goc::core::person_tier_bits(r.ent(t2), a), 0x04);
    r.ent(t2).alive = true;
    // The command (class 30) is not in the class set.
    const std::uint32_t boss = r.world.designated_boss_index1(static_cast<std::size_t>(b));
    if (boss != 0) {
        r.ent(boss - 1).person_tier = 0;
        report(goc::core::OrderKind::KillPerson, 4, boss - 1);
        EXPECT_EQ(r.ent(boss - 1).person_tier, 0);
    }
    // v245: the byte rides the save.
    const std::string path = goctest::temp_fixture("goc_aiweight_v245");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", path));
    r.ent(t1).person_tier = 0;
    r.ent(t2).person_tier = 0x80;
    EXPECT(goc::core::load_world_state(r.world, "Scene1", path));
    EXPECT_EQ(r.world.entities().all()[t1].person_tier, 0x0C);
    EXPECT_EQ(r.world.entities().all()[t2].person_tier, 0x04);
}

namespace {
struct AiwCand {
    std::uint32_t index1 = 0;
    int weight = 0;
    int mean = 0;
    int crew = 0;
};
// The 0x73B3A0 rule for gang g against rival r alone (the test makes only r's men known):
// (bias + vt+0x10C - ((u8)0x5A4400(r) of g's command >> 3)) / (0x462C00(g) + 1).
std::vector<AiwCand> aiw_expected(rev3::BookRig& r, int g, int rv) {
    const auto& w = r.world;
    const auto& all = w.entities().all();
    const auto& gd = w.gangs()[static_cast<std::size_t>(g)];
    const std::uint32_t boss = w.designated_boss_index1(static_cast<std::size_t>(g));
    const int fear = boss ? all[boss - 1].attitude_fear[static_cast<std::size_t>(rv)] : 128;
    const auto res = static_cast<std::uint8_t>(
        (static_cast<int>(gd.hostility[static_cast<std::size_t>(rv)]) - fear + 256) >> 1);
    const int tol = res >> 3;
    std::vector<AiwCand> out;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& m = all[i];
        if (!m.alive || !goc::core::on_gang_lists(m, rv) || !m.identity_known_to(g)) continue;
        const goc::core::Cell* h = w.grid()->at(m.home_col, m.home_row);
        if (!h) continue;
        if (h->master_col != 0xFFFF || h->master_row != 0xFFFF) {
            const goc::core::Cell* hm = w.grid()->at(h->master_col, h->master_row);
            if (hm) h = hm;
        }
        if (h->type < 1 || h->type > 10 || !h->known_to(g)) continue;
        goc::core::GangCommands cmds{};
        for (std::size_t k = 0; k < 4; ++k) cmds[k] = w.designated_boss_index1(k);
        const int cls = goc::core::person_class(m, static_cast<std::uint32_t>(i) + 1, &cmds);
        const int bias = (cls == 26 || cls == 27) ? 12 : cls == 31 ? 24 : 0;
        const int tier = goc::core::person_tier_bits(m, g);
        AiwCand c;
        c.index1 = static_cast<std::uint32_t>(i) + 1;
        c.mean = goc::core::person_stat_mean(m);
        c.weight = (bias - tol + c.mean) / (tier + 1);
        c.crew = (tier + 1) & 0xFF;
        out.push_back(c);
    }
    return out;
}

// The plant's rule: the notes follow the weights in descending order (the 0x73B3A0 / 0x7420C0
// quicksort), each a Kill when vt+0x10C >= 32 (else Kill or Assault), at the man's Pos6 with
// crew 0x462C00(g) + 1, until the crews reach 0x6D8B80(g) / 4 + 1.
void aiw_check_plant(rev3::BookRig& r, int g, const std::vector<AiwCand>& exp,
                     const std::vector<goc::core::World::AiAttackNote>& notes) {
    std::vector<int> sorted;
    for (const AiwCand& c : exp) sorted.push_back(c.weight);
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    const int budget = r.world.gang_list_strength(static_cast<std::size_t>(g)) / 4 + 1;
    int sum = 0;
    std::size_t k = 0;
    for (; k < notes.size(); ++k) {
        const auto& n = notes[k];
        EXPECT_EQ(n.task, 28);
        const auto it = std::find_if(exp.begin(), exp.end(),
                                     [&](const AiwCand& c) { return c.index1 == n.target_index1; });
        EXPECT(it != exp.end());
        if (it == exp.end()) return;
        EXPECT_EQ(it->weight, sorted[k]);   // descending, ties in any order
        EXPECT_EQ(static_cast<int>(n.crew), it->crew);
        if (it->mean >= 32) EXPECT(n.kind == goc::core::OrderKind::KillPerson);
        EXPECT(n.kind == goc::core::OrderKind::KillPerson ||
               n.kind == goc::core::OrderKind::AssaultPerson);
        const auto& m = r.world.entities().all()[n.target_index1 - 1];
        EXPECT_EQ(n.col, m.fine_col);
        EXPECT_EQ(n.row, m.fine_row);
        sum += it->crew;
        if (budget <= sum) {
            ++k;
            break;
        }
    }
    EXPECT_EQ(k, notes.size());
    EXPECT(budget <= sum || notes.size() == exp.size());
}
}  // namespace

// 28 Attack People 0x73B3A0 (dead in retail: no planter plants 28) through the test hook: only
// men known to g at a known home of type 1..10 are weighed; the stance byte read is +0x4BB
// UNINDEXED (stance toward gang 0, for every rival); the tier 0x462C00 divides the weight and
// sets the crew.
GOC_TEST(aiweight_attack_people_0x73B3A0_weighs_sorts_and_plants) {
    rev3::BookRig r("aiw_people");
    if (!r.load()) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const int g = 1, rv = 2;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    EXPECT(gangs[static_cast<std::size_t>(rv)].active);
    auto* grid = const_cast<goc::core::CityGrid*>(r.world.grid());
    auto& all = r.world.entities_mutable().all_mutable();
    const auto gbit = static_cast<std::uint8_t>(1u << g);
    for (std::size_t i = 0; i < all.size(); ++i) {
        goc::core::Entity& m = all[i];
        m.person_tier = 0;
        m.identity_known_mask = static_cast<std::uint8_t>(m.identity_known_mask & ~gbit);
        if (m.gang != rv || !m.alive) continue;
        m.identity_known_mask |= gbit;
        goc::core::Cell* h = grid->at_mutable(m.home_col, m.home_row);
        if (!h) continue;
        if (h->master_col != 0xFFFF || h->master_row != 0xFFFF)
            h = grid->at_mutable(h->master_col, h->master_row);
        if (h) h->known_mask |= gbit;
    }
    // Stance toward rv at War but toward gang 0 at Cease-fire: the unindexed +0x4BB read
    // plants nothing.
    gangs[static_cast<std::size_t>(g)].stance[0] = goc::core::kStanceCeaseFire;
    gangs[static_cast<std::size_t>(g)].stance[static_cast<std::size_t>(rv)] =
        goc::core::kStanceWar;
    EXPECT(r.world.debug_plan_attack(static_cast<std::size_t>(g), static_cast<std::size_t>(rv),
                                     28).empty());
    // Stance toward gang 0 at Aggression: rv's known men are weighed and planted.
    gangs[static_cast<std::size_t>(g)].stance[0] = goc::core::kStanceAggression;
    gangs[static_cast<std::size_t>(g)].stance[static_cast<std::size_t>(rv)] =
        goc::core::kStanceCeaseFire;
    const auto exp0 = aiw_expected(r, g, rv);
    EXPECT(exp0.size() >= 2);
    if (exp0.size() < 2) return;
    const auto notes0 = r.world.debug_plan_attack(static_cast<std::size_t>(g),
                                                  static_cast<std::size_t>(rv), 28);
    EXPECT(!notes0.empty());
    aiw_check_plant(r, g, exp0, notes0);
    std::printf("  candidates %zu, planted %zu\n", exp0.size(), notes0.size());
    // The tier divides: the top man twice stepped for g reads 0xC unshifted -> / 13, crew 13.
    const std::uint32_t top = notes0.front().target_index1;
    goc::core::person_tier_step(all[top - 1], g);
    goc::core::person_tier_step(all[top - 1], g);
    EXPECT_EQ(goc::core::person_tier_bits(all[top - 1], g), 0x0C);
    const auto exp1 = aiw_expected(r, g, rv);
    const auto notes1 = r.world.debug_plan_attack(static_cast<std::size_t>(g),
                                                  static_cast<std::size_t>(rv), 28);
    aiw_check_plant(r, g, exp1, notes1);
    for (const auto& n : notes1)
        if (n.target_index1 == top) EXPECT_EQ(static_cast<int>(n.crew), 13);
    // No known man: nothing weighed, nothing planted.
    for (goc::core::Entity& m : all)
        m.identity_known_mask = static_cast<std::uint8_t>(m.identity_known_mask & ~gbit);
    EXPECT(r.world.debug_plan_attack(static_cast<std::size_t>(g), static_cast<std::size_t>(rv),
                                     28).empty());
}
