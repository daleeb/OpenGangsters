// pins: the job card's refusal, Edit /
// Cancel, the 640 Previous / Next arrows, the booked card's lines and the
// duplicate-order prompt (the tester's "setting work is a bit broken";
// PT9).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/orders.h"
#include "game/ui/area_band.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/page_space.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;
using rev3::BookRig;
using rev3::find_widget;
using rev3::press;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

// A lieutenant row, a hood on his team and a rival person; the gang page up
// on the lieutenant in planning, the orders column open.
struct Stage {
    std::size_t row = SIZE_MAX, lead = SIZE_MAX, hood = SIZE_MAX, rival = SIZE_MAX;
    std::size_t hg = 0;
    bool ok() const { return rival != SIZE_MAX; }
};
Stage stage(BookRig& r) {
    Stage s;
    s.row = r.roster_row_with_tag(28);
    if (s.row == SIZE_MAX) return s;
    s.lead = r.st.roster[s.row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (s.hood == SIZE_MAX && e.gang == h && e.raw_tag == 29 && i != s.lead) s.hood = i;
        if (s.rival == SIZE_MAX && e.gang >= 0 && e.gang != h && e.raw_tag == 29) s.rival = i;
    }
    if (s.hood == SIZE_MAX || s.rival == SIZE_MAX) {
        s.rival = SIZE_MAX;
        return s;
    }
    r.ent(s.hood).crew_leader_index1 = static_cast<std::uint32_t>(s.lead) + 1;
    r.st.roster_sel = static_cast<int>(s.row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = true;
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    s.hg = goc::game::human_gang_slot(r.world);
    return s;
}

// The job card up on `kind` with a staged victim, options off, crew 1.
void stage_card(BookRig& r, OrderKind kind, std::size_t victim) {
    book::arm_job_card(r.st, static_cast<int>(kind));
    const auto& v = r.world.entities().all()[victim];
    r.st.target_staged = true;
    r.st.target_fc = v.fine_col;
    r.st.target_fr = v.fine_row;
    r.st.target_victim = victim;
    r.st.opt_priority = r.st.opt_private = r.st.opt_repeat = r.st.opt_wait = false;
    r.st.opt_crew = 1;
    r.st.order_pref = SIZE_MAX;
}

std::size_t plan_size(const BookRig& r, std::size_t hg) {
    return r.world.week_plan(hg).entries.size();
}

}  // namespace

// Item 1: a refused Confirm keeps the card. Retail 0x5B9C00 (book mode 1):
// on 0x4917D0 < 0 it removes the record (0x48FAE0), voices the reason
// (0x406875 -> 0x5BBEE0) and returns before the card-close block (+1335 =
// -1, 0x4066E0 -> 0x5B3440) - the card, its target and options stay up. The
// tester's repro: Kill on a rival with a lieutenant holding no guns (-12).
GOC_TEST(pt9_refused_confirm_keeps_the_job_card) {
    BookRig r("pt9_refuse");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    r.ent(s.lead).lt_armory = {};   // no guns on the team -> GroupTime -12
    for (const PageSpace ps : {ui::page_space(640, 480), ui::page_space(1024, 768)}) {
        stage_card(r, OrderKind::KillPerson, s.rival);
        r.st.opt_priority = true;
        r.refusals.clear();
        const std::size_t n0 = plan_size(r, s.hg);
        EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
        EXPECT_EQ(r.refusals.size(), 1u);
        if (!r.refusals.empty()) EXPECT_EQ(r.refusals[0], goc::core::kRefusalNotEnoughGuns);
        EXPECT_EQ(plan_size(r, s.hg), n0);                      // nothing kept
        EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));
        EXPECT(r.st.target_staged);
        EXPECT_EQ(r.st.target_victim, s.rival);
        EXPECT(r.st.opt_priority);
        // The card is still there to change: Cancel and Confirm are laid out.
        WidgetList wl;
        book::BookScreen::page_layout(r.screen->gang, ps, wl, -1.0f, -1.0f);
        EXPECT(find_widget(wl, book::kTrayIssueId) != nullptr);
        EXPECT(find_widget(wl, book::kTrayCancelId) != nullptr);
        // With a gun on the team the same card books and closes.
        r.ent(s.lead).lt_armory[1] = 1;
        EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
        EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
        EXPECT_EQ(r.st.order_pending, -1);
        r.world.plan_clear_unit(static_cast<std::uint32_t>(s.hg),
                                static_cast<std::uint32_t>(s.lead));
        r.ent(s.lead).lt_armory = {};
    }
}

// Item 1 (the trim): an area order over the team's time is trimmed by
// 0x492E80 (-10 "Only this much") and 0x5B9C00 copies the trimmed area back
// into the card's selection (+11768, 0x4121D0 / 0x688BA0), so the next
// Confirm offers what the team can do. The command result carries it.
GOC_TEST(pt9_only_this_much_hands_the_trim_back_to_the_card) {
    BookRig r("pt9_trim");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok() || !r.world.grid()) return;
    const int fw = static_cast<int>(r.world.grid()->fine_width());
    const int fh = static_cast<int>(r.world.grid()->fine_height());
    const int k = static_cast<int>(OrderKind::CollectProtection);
    // Every block of the map: far over one team's week.
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh), 1);
    const PageSpace ps = ui::page_space(640, 480);
    const auto& lead = r.world.entities().all()[s.lead];
    book::arm_job_card(r.st, k);
    r.st.target_staged = true;
    r.st.target_fc = lead.fine_col;
    r.st.target_fr = lead.fine_row;
    r.st.target_victim = SIZE_MAX;
    r.st.opt_crew = 1;
    r.st.area_sel = sel;
    r.st.area_sel_kind = k;
    // The sim answer first: the result carries the trimmed bitmap.
    Order o;
    o.kind = OrderKind::CollectProtection;
    o.dest_col = lead.fine_col;
    o.dest_row = lead.fine_row;
    o.area = ui::area_from_selection(k, sel, fw, fh);
    const std::size_t n0 = plan_size(r, s.hg);
    const goc::game::CmdResult cr = r.cmd.issue_order(
        {static_cast<std::uint32_t>(s.hg), static_cast<std::uint32_t>(s.lead), o});
    EXPECT(!cr.ok);
    EXPECT_EQ(cr.refusal, goc::core::kRefusalOnlyThisMuch);
    EXPECT(cr.area.w == o.area.w && cr.area.h == o.area.h);
    EXPECT(cr.area.count() > 0 && cr.area.count() < o.area.count());
    EXPECT_EQ(plan_size(r, s.hg), n0);
    // The card's press: refused, the card stays with the trimmed selection.
    r.refusals.clear();
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(r.st.order_pending, k);
    EXPECT_EQ(r.refusals.size(), 1u);
    EXPECT_EQ(r.st.area_sel_kind, k);
    const goc::core::OrderArea back = ui::area_from_selection(k, r.st.area_sel, fw, fh);
    EXPECT(back.bits == cr.area.bits);
    // The offered area books on the next Confirm.
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
    EXPECT_EQ(r.st.order_pending, -1);
    if (plan_size(r, s.hg) == n0 + 1)
        EXPECT(r.world.week_plan(s.hg).entries.back().order.area.bits == cr.area.bits);
}

// Item 2 (retail kept): Edit unbooks at once and Cancel does not re-book.
// Retail's Edit (id 0xC4, record +152) runs 0x5B5340(-9999): +11844 = the
// browsed record's id, then 0x5BA550 -> 0x5BA630 removes it (0x48FAE0 on
// the team, @0x5BA630 L48) before the card re-opens (+11828 = 1). Cancel
// (0xBB, record +12, 0x5B1600) removes +11844 again (already gone) and
// closes the card through 0x5B3440(-1, 0); nothing re-books it. So an Edit
// then Cancel loses the order in retail too, and the recode keeps that.
GOC_TEST(pt9_edit_then_cancel_loses_the_order_as_retail_does) {
    BookRig r("pt9_edit");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    r.ent(s.lead).lt_armory[1] = 1;
    const PageSpace ps = ui::page_space(640, 480);
    stage_card(r, OrderKind::KillPerson, s.rival);
    const std::size_t n0 = plan_size(r, s.hg);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
    r.st.card_idx = 0;
    EXPECT(press(r.screen->gang, ps, book::kJcEditId));
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));
    EXPECT_EQ(plan_size(r, s.hg), n0);   // unbooked by the Edit itself
    EXPECT(press(r.screen->gang, ps, book::kTrayCancelId));
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT_EQ(plan_size(r, s.hg), n0);   // not re-booked
}

// Item 3: a job-card button's hit rect is its frame at the record plus the
// frame's hot spot, as the draw (put_hotB) paints it and retail's hit test
// tests it (0x62A6C0 -> 0x6A1420: x + hot_x .. + w, y + hot_y .. + h). At 640
// fr47 (Previous) has hot (0,-10) and fr48 (Next) hot (0,3): Previous drew at
// 178-212 but hit 188-222 and, laid out first, took Next's top.
GOC_TEST(pt9_job_card_arrows_hit_where_they_are_drawn) {
    BookRig r("pt9_arrows");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    r.ent(s.lead).lt_armory[1] = 1;
    // Two booked cards so both arrows are live.
    for (int i = 0; i < 2; ++i) {
        stage_card(r, OrderKind::KillPerson, s.rival);
        r.st.opt_priority = i == 1;
        r.st.target_fc += i;
        EXPECT(press(r.screen->gang, ui::page_space(640, 480), book::kTrayIssueId));
    }
    for (const PageSpace ps : {ui::page_space(640, 480), ui::page_space(1024, 768)}) {
        r.st.card_idx = 0;
        WidgetList wl;
        book::BookScreen::page_layout(r.screen->gang, ps, wl, -1.0f, -1.0f);
        const Widget* prev = find_widget(wl, book::kJcPrevId);
        const Widget* next = find_widget(wl, book::kJcNextId);
        EXPECT(prev != nullptr && next != nullptr);
        if (!prev || !next) continue;
        const auto& bank = book::book_bank(r.assets, ps.hi, r.assets.mg_os);
        EXPECT(bank.has_value());
        if (!bank || bank->size() <= 48) continue;
        const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
        const auto drawn_y = [&](const ui::B& b, std::size_t fr) {
            return ps.BY(b) + static_cast<int>(static_cast<float>((*bank)[fr].hotspot_y) * sc);
        };
        EXPECT_EQ(prev->rect.y, drawn_y(ui::kBJcPrev, 47));
        EXPECT_EQ(next->rect.y, drawn_y(ui::kBJcNext, 48));
        // Next's art, top row and centre, answers Next.
        for (const int dy : {1, next->rect.h / 2}) {
            const Widget* hit = wl.at(next->rect.x + next->rect.w / 2, next->rect.y + dy);
            EXPECT(hit != nullptr && hit->id == book::kJcNextId);
        }
        // Previous's art, top row and centre, answers Previous.
        for (const int dy : {1, prev->rect.h / 2}) {
            const Widget* hit = wl.at(prev->rect.x + prev->rect.w / 2, prev->rect.y + dy);
            EXPECT(hit != nullptr && hit->id == book::kJcPrevId);
        }
    }
}

// Item 4: the booked card's lines (0x5B3440 browse). An area kind's third
// line comes from 0x5B7AD0's area arm (+11733 clear): "Territory selected"
// while the record's area has a cell, "Select territory" without; a person
// target names the person (0x5B8920). A Recruit's second line is the class
// caption of the record's +32 (case 0xF, 0x404C96), the same caption the
// open card shows (0x5BB570).
GOC_TEST(pt9_booked_card_lines_follow_retail) {
    BookRig r("pt9_lines");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok() || !r.world.grid()) return;
    const auto& lead = r.world.entities().all()[s.lead];
    Order c;
    c.kind = OrderKind::CollectProtection;
    c.dest_col = lead.fine_col;
    c.dest_row = lead.fine_row;
    c.area.resize(static_cast<std::uint16_t>(r.world.grid()->fine_width() / 5),
                  static_cast<std::uint16_t>(r.world.grid()->fine_height() / 5));
    // No area and no place: nothing picked.
    Order none = c;
    none.dest_col = none.dest_row = 0xFFFF;
    EXPECT_EQ(book::booked_card_target_line(*r.wq, none), std::string("Select territory"));
    // No area but a place: the order carries that point as its area
    // (OrderSystem::seed_area), so it is selected (a planner-booked Collect).
    EXPECT_EQ(book::booked_card_target_line(*r.wq, c), std::string("Territory selected"));
    c.area.set(lead.fine_col / 5, lead.fine_row / 5);
    EXPECT_EQ(book::booked_card_target_line(*r.wq, c), std::string("Territory selected"));
    // Extort (a cell area) the same.
    Order x = c;
    x.kind = OrderKind::ExtortBusiness;
    x.area.resize(static_cast<std::uint16_t>(r.world.grid()->fine_width()),
                  static_cast<std::uint16_t>(r.world.grid()->fine_height()));
    x.area.set(lead.fine_col, lead.fine_row);
    EXPECT_EQ(book::booked_card_target_line(*r.wq, x), std::string("Territory selected"));
    // A person target names him, area kind or not.
    Order k;
    k.kind = OrderKind::KillPerson;
    k.dest_col = lead.fine_col;
    k.dest_row = lead.fine_row;
    k.target_index1 = static_cast<std::uint32_t>(s.rival) + 1;
    k.target_id = r.world.entities().all()[s.rival].id;
    EXPECT_EQ(book::booked_card_target_line(*r.wq, k), r.wq->person_rank_name(s.rival));
    Order rc = k;
    rc.kind = OrderKind::Recruit;
    rc.recruit_class = 29;   // The record's own byte (0x5B3440 L675); a classless one reads "Recruit"
    EXPECT_EQ(book::booked_card_target_line(*r.wq, rc), r.wq->person_rank_name(s.rival));
    // The Recruit's second line: the class of the man it is for.
    EXPECT_EQ(book::booked_card_order_line(r.world, rc), std::string("Recruit a hood"));
    // Re-pin (was core::order_name = "Kill person"): 0x5B3440 L1131 -> 0x5AA9B0 page 22 = "Kill".
    EXPECT_EQ(book::booked_card_order_line(r.world, k), std::string("Kill"));
    // The open card and the booked card agree.
    EXPECT_EQ(book::booked_card_order_line(r.world, rc),
              std::string(book::recruit_class_caption(29)));
}

// Item 5: the duplicate-order prompt. 0x5B9C00 book mode 1 books the record
// (0x48F860 on the team, +11816) and, when 0x5671B0 finds the same order
// already on the team's list (kind +12, place +16 with its sub offsets, target
// +24, amount +28, +32, area +36), raises the yes / no box "You've already got
// someone doing that this week boss. Sure you wanna do it again?" and leaves
// the card up. YES (0x5BC030: +12660 = 1, 0x5B9A00 -> 0x5B9C00) keeps it
// through the GroupTime gate and closes the card; NO (0x5BC040 -> 0x5BA550 ->
// 0x5BA630) removes the record again and leaves the card up. The options
// (+8 flags) and the crew are not compared.
GOC_TEST(pt9_duplicate_order_asks_before_booking) {
    BookRig r("pt9_dup");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    r.ent(s.lead).lt_armory[1] = 3;   // guns for a crew of 2 (GroupTime -12 counts crew vs guns)
    const PageSpace ps = ui::page_space(640, 480);
    stage_card(r, OrderKind::KillPerson, s.rival);
    const std::size_t n0 = plan_size(r, s.hg);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
    EXPECT(!r.confirm.active);
    // The same order again (another option set, a hood as the preferred man).
    stage_card(r, OrderKind::KillPerson, s.rival);
    r.st.opt_priority = true;
    r.st.opt_crew = 2;
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT(r.confirm.active);
    EXPECT_EQ(r.confirm.buttons, 4);
    EXPECT_EQ(r.confirm.text, std::string(book::kDuplicateOrderText));
    EXPECT_EQ(r.confirm.text,
              std::string("You've already got someone doing that this week boss. "
                          "Sure you wanna do it again?"));
    // (0x5B9C00 L136: 0x48F860 appends BEFORE the box): the record is booked while asking.
    EXPECT_EQ(plan_size(r, s.hg), n0 + 2);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));
    // NO (0x5BC040 -> 0x5BA630): the box goes, the record is taken off again, the card stays.
    book::confirm_decline(r.confirm);
    EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));
    EXPECT(r.st.target_staged);
    // Confirm again, YES (the book's YES: on_yes moved out, then called).
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT(r.confirm.active);
    auto fn = std::move(r.confirm.on_yes);
    r.confirm = book::BookConfirm{};
    EXPECT(static_cast<bool>(fn));
    if (fn) fn();
    EXPECT_EQ(plan_size(r, s.hg), n0 + 2);
    EXPECT_EQ(r.st.order_pending, -1);
    if (plan_size(r, s.hg) == n0 + 2) {
        const Order& b = r.world.week_plan(s.hg).entries.back().order;
        EXPECT((b.flags & goc::core::kOrderAggressive) != 0);
        EXPECT_EQ(b.crew, 2);
    }
    // Another place is another order: no box (a fresh week for the team, so
    // the second Kill fits its people).
    r.world.plan_clear_unit(static_cast<std::uint32_t>(s.hg),
                            static_cast<std::uint32_t>(s.lead));
    const std::size_t n1 = plan_size(r, s.hg);
    stage_card(r, OrderKind::KillPerson, s.rival);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n1 + 1);
    stage_card(r, OrderKind::KillPerson, s.rival);
    r.st.target_fc += 1;
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT(!r.confirm.active);
    EXPECT_EQ(plan_size(r, s.hg), n1 + 2);
    // The pure test: kind, place, target, amount and area count; flags and
    // crew do not.
    Order a;
    a.kind = OrderKind::KillPerson;
    a.dest_col = 10;
    a.dest_row = 12;
    a.target_index1 = static_cast<std::uint32_t>(s.rival) + 1;
    Order b = a;
    b.flags = goc::core::kOrderAggressive;
    b.crew = 3;
    EXPECT(book::same_booked_order(a, b));
    b = a;
    b.dest_sub_x = 12;
    EXPECT(!book::same_booked_order(a, b));
    b = a;
    b.money = 5;
    EXPECT(!book::same_booked_order(a, b));
    b = a;
    b.kind = OrderKind::TailPerson;
    EXPECT(!book::same_booked_order(a, b));
    b = a;
    b.target_index1 = 0;
    EXPECT(!book::same_booked_order(a, b));
    b = a;
    b.area.resize(4, 4);
    EXPECT(!book::same_booked_order(a, b));
}
