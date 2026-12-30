// The building window of the 1.6 review (B116, B120, B132): 0x6B10A0's button states and 0x6B1840's
// texts for every kind of place, 0x6B4F20's protection line, 0x6B51C0's crates.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "game/cell_info.h"
#include "game/frame_context.h"
#include "game/ui/biz_popup.h"
#include "game/ui/legend_windows.h"
#include "game/world_queries.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
using goc::core::Cell;
using goc::core::EntityKind;
using goc::game::BizLine;
using rev3::BookRig;
namespace ui = goc::game::ui;

constexpr const char* kSkip = "  (skipped: install or Scene1 absent)\n";

std::vector<Cell>& cells(BookRig& r) {
    return const_cast<goc::core::CityGrid*>(r.world.grid())->cells_mutable();
}

Cell* place(BookRig& r, int type, int subkind = -1) {
    for (Cell& c : cells(r)) {
        if (c.type != type || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (subkind >= 0 && r.world.grid()->charity_subkind(c.fine_col, c.fine_row) != subkind) continue;
        return &c;
    }
    return nullptr;
}

// One of the player's hoods runs the place.
void run_it(BookRig& r, Cell& c) {
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == r.human() && all[i].raw_tag == 29) {
            c.runner_entity = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    c.runner_gang = static_cast<std::int8_t>(r.human());
    c.occupied = true;
    c.vacant = false;
    c.closed_weeks = 0;
}

std::vector<BizLine> body(BookRig& r, const Cell& c) {
    const auto info = goc::game::make_cell_info(*r.world.grid(), *r.assets.econ, c.fine_col, c.fine_row, r.world.economy());
    return info ? r.wq->biz_body_lines(*info, &c, nullptr, 216) : std::vector<BizLine>{};
}

const BizLine* row(const std::vector<BizLine>& b, const std::string& start) {
    for (const BizLine& l : b)
        if (l.text.rfind(start, 0) == 0) return &l;
    return nullptr;
}

ui::BizPopupWindow window(BookRig& r, const std::vector<std::size_t>& roster) {
    return ui::BizPopupWindow(*r.ctx, *r.wq, r.cues,
                              [](const goc::core::Entity&) { return static_cast<const goc::assets::Sprite*>(nullptr); },
                              roster);
}

bool strip(BookRig& r, const Cell& c) {
    const auto info = goc::game::make_cell_info(*r.world.grid(), *r.assets.econ, c.fine_col, c.fine_row, r.world.economy());
    if (!info) return false;
    goc::game::Selection sel;
    sel.active = true;
    sel.fc = c.fine_col;
    sel.fr = c.fine_row;
    sel.info = *info;
    const std::vector<std::size_t> roster;
    return window(r, roster).layout_for(sel, &c).strip;
}
}  // namespace

GOC_TEST(b116_every_place_we_run_has_its_buttons) {
    BookRig r("b116");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    for (const int type : {3, 6, 7}) {
        Cell* c = place(r, type, type == 7 ? 0 : -1);
        if (!c) { std::printf("  (no place of type %d)\n", type); continue; }
        EXPECT(!strip(r, *c));   // 0x6B14D7: only what one of ours runs (vt+0x5C)
        run_it(r, *c);
        EXPECT(strip(r, *c));
        const auto ga = r.wq->biz_action_gates(c->fine_col, c->fine_row);
        EXPECT(ga.shut_ok && ga.sell_ok);
        EXPECT_EQ(ga.sack_ok, r.world.planning());
        EXPECT(ga.trade != 2);
        EXPECT_EQ(ga.repair, 2);   // no works
    }
    // The gang's own headquarters: every one of the first four and the manager's three are grey.
    const auto& gang = r.world.gangs()[static_cast<std::size_t>(r.human())];
    const Cell* hq = r.wq->biz_cell(gang.hq_col, gang.hq_row);
    EXPECT(hq != nullptr);
    if (!hq) return;
    const auto ga = r.wq->biz_action_gates(gang.hq_col, gang.hq_row);
    EXPECT(!ga.shut_ok && !ga.sell_ok && !ga.sack_ok);
    EXPECT_EQ(ga.trade, 2);
    EXPECT_EQ(ga.repair, 2);
}

GOC_TEST(rc18_church_window_uses_the_priest_and_ignores_shop_vacancy) {
    BookRig r("rc18_church");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    const std::vector<std::size_t> roster;
    auto pop = window(r, roster);
    int checked = 0, priests = 0;
    for (auto& c : cells(r)) {
        if (c.type != 7 || r.world.grid()->charity_subkind(c.fine_col, c.fine_row) != 1) continue;
        const auto info = goc::game::make_cell_info(*r.world.grid(), *r.assets.econ, c.fine_col, c.fine_row);
        EXPECT(info && info->kind_name == "Church");
        if (!info || info->kind_name != "Church") continue;
        goc::game::Selection sel;
        sel.active = true;
        sel.info = *info;
        sel.fc = c.fine_col;
        sel.fr = c.fine_row;
        const auto* master = r.wq->biz_cell(sel.fc, sel.fr);
        EXPECT(master != nullptr);
        if (!master) continue;
        const auto occ = pop.occupier_of(sel, master);
        if (occ.keeper && occ.keeper->raw_tag == 24) ++priests;
        int ink = 0;
        EXPECT(!pop.header_text(sel, ink).empty() && ink == 21);
        auto check = [&] {
            const auto rows = r.wq->biz_body_lines(*info, master, nullptr, 216);
            EXPECT(rows.size() == 1 && rows[0].text == "It's just a church boss.");
        };
        check();
        ++checked;
        auto& m = *const_cast<Cell*>(master);
        const Cell original = m;
        m.vacant = true;
        m.known_mask = 0;
        check();
        m.known_mask = static_cast<std::uint8_t>(1u << r.human());
        check();
        m = original;
    }
    std::printf("  %d church cells, %d with priests\n", checked, priests);
    EXPECT(checked >= 4 && checked == priests);
}

GOC_TEST(b120_each_kind_of_place_has_the_originals_text) {
    BookRig r("b120");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    const int me = r.human();
    const char* const line[3] = {"It's just a soup kitchen boss.", "It's just a church boss.", "It's the orphanage boss."};
    for (int sub = 0; sub < 3; ++sub) {
        Cell* c = place(r, 7, sub);
        if (!c) { std::printf("  (no charity of sub-kind %d)\n", sub); continue; }
        c->vacant = false;
        c->closed_weeks = 0;
        c->known_mask = 0;
        auto b = body(r, *c);
        EXPECT(b.size() == 1 && b[0].text == line[sub]);
        c->known_mask = static_cast<std::uint8_t>(1u << me);
        b = body(r, *c);
        // A known kitchen says who runs it and what it loses; the other two keep their line.
        if (sub == 0) EXPECT(row(b, "Loss:") != nullptr && row(b, line[0]) == nullptr);
        else EXPECT(b.size() == 1 && b[0].text == line[sub]);
    }
    if (Cell* lot = place(r, 1)) {
        lot->vacant = true;
        lot->known_mask = 0;
        auto b = body(r, *lot);
        EXPECT(b.size() == 1 && b[0].text == "This business is empty.");
        lot->known_mask = static_cast<std::uint8_t>(1u << me);
        b = body(r, *lot);
        EXPECT(b.size() == 1 && b[0].text == "Business appears to be empty.");
    }
    if (Cell* w = place(r, 6)) {
        w->vacant = false;
        w->closed_weeks = 0;
        w->known_mask = 0;
        auto b = body(r, *w);
        std::string all;   // it takes two rows
        for (const BizLine& l : b) all += (all.empty() ? "" : " ") + l.text;
        EXPECT(all == "Just looks like a warehouse boss.");
        run_it(r, *w);
        b = body(r, *w);
        EXPECT(row(b, "You are in control of this place.") != nullptr);
        EXPECT(row(b, "Just another warehouse boss.") == nullptr);
        EXPECT(row(b, "Loss:") != nullptr);   // 0x52D6F0: what it costs to run
    }
}

// 0x6B51C0: a warehouse always shows the three columns, crates rounded up (0x52CB30 .. 0x52CED0).
GOC_TEST(b116_the_window_counts_the_crates) {
    BookRig r("b116c");
    if (!r.load() || !r.assets.econ || !r.world.econ_state()) { std::printf(kSkip); return; }
    Cell* w = place(r, 6);
    EXPECT(w != nullptr);
    if (!w) return;
    run_it(r, *w);
    w->biz_stock_liquor = 250;
    w->biz_stock_stolen = 100;
    w->biz_stock_cfeit = 1;
    const auto p = goc::core::crate_panel(*w, *r.world.econ_state());
    EXPECT_EQ(p[0].crates, 3);
    EXPECT_EQ(p[1].crates, 1);
    EXPECT_EQ(p[2].crates, 1);
    EXPECT_EQ(p[0].room, p[1].room);   // liquor and stolen goods share the floor
    EXPECT_EQ(p[0].room, 10 * (p[2].room + 1) - 4);
    EXPECT(p[0].value == 250 && p[1].value == 200 && p[2].value == 10);
    const auto b = body(r, *w);
    const BizLine* crates = row(b, "Crates:");
    EXPECT(crates && crates->cols == (std::vector<std::string>{"3", "1", "1"}));
    EXPECT(row(b, "Space: ") && row(b, "Value: "));
    EXPECT(std::any_of(b.begin(), b.end(), [](const BizLine& l) { return l.icons == 7; }));
    // A shop shows only what its record takes.
    for (const Cell& c : cells(r)) {
        if (c.type != 3 || c.master_col != 0xFFFF) continue;
        const auto& rec = r.world.econ_state()->records[c.biz_kind];
        const auto q = goc::core::crate_panel(c, *r.world.econ_state());
        EXPECT(rec.liquor != 0 || !q[0].shown);
        EXPECT(rec.stolen != 0 || !q[1].shown);
        EXPECT(rec.cfeit != 0 || !q[2].shown);
    }
}

// 0x6B4F20: who the shop pays, and red while it owes the player.
GOC_TEST(b116_the_window_says_who_is_paid_for_protection) {
    BookRig r("b116p");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    const int me = r.human();
    Cell* shop = nullptr;
    for (Cell& c : cells(r))
        if (c.type == 3 && c.master_col == 0xFFFF && c.occupied && !c.vacant && c.runner_entity == 0 && c.runner_gang < 0 &&
            c.closed_weeks == 0 && r.world.keeper_person(c)) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->known_mask = static_cast<std::uint8_t>(1u << me);
    shop->racket_gang = -1;
    const auto paying = [&]() -> const BizLine* {
        static std::vector<BizLine> b;
        b = body(r, *shop);
        for (const BizLine& l : b)
            if (l.text.find(" is paying ") != std::string::npos) return &l;
        return nullptr;
    };
    EXPECT(paying() == nullptr);
    shop->racket_gang = static_cast<std::int8_t>(me);
    shop->biz_prot_demand = 120;
    shop->biz_backlog = 0;
    const BizLine* l = paying();
    EXPECT(l && l->text.ends_with(" is paying you $120 a week."));
    shop->biz_backlog = 240;
    l = paying();
    EXPECT(l && l->text.ends_with(" is paying you $120 a week and owes you $240."));
    EXPECT(l && l->col.r == 158);
    const int rival = me == 0 ? 1 : 0;
    shop->racket_gang = static_cast<std::int8_t>(rival);
    l = paying();
    EXPECT(l && l->text.ends_with(" is paying " + r.world.gangs()[static_cast<std::size_t>(rival)].name + " $120 a week."));
}

// B132: vt+0xC8 0x5268B0 reads the premises' own state.
GOC_TEST(b132_an_illegal_place_being_set_up_says_so) {
    BookRig r("b132");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    Cell* c = nullptr;
    for (Cell& k : cells(r)) {   // Scene1 begins without an illegal place that is not an Office
        if (c) break;
        if (k.type != 1 || k.premises || k.fine_col % 5 != 2 || k.fine_row % 5 != 2) continue;
        for (int ill = 0; ill < 10 && !c; ++ill)
            if (r.world.install_premises(k.fine_col, k.fine_row, ill, r.human(), 2500)) c = &k;
        if (c) c->type = 2;
    }
    EXPECT(c != nullptr);
    if (!c) return;
    run_it(r, *c);
    c->premises->owner_gang = static_cast<std::int8_t>(r.human());
    c->works_state = 0;
    c->works_weeks = 0;
    c->premises->status = 4;
    c->premises->count = 1;
    c->premises->pool = 2500;
    c->works_funded = true;
    auto b = body(r, *c);
    EXPECT(row(b, "Status:") && row(b, "Status:")->value == "Setting up");
    EXPECT(row(b, "Cost:") && row(b, "Time:") && row(b, "Time:")->value == "1 weeks");
    auto ga = r.wq->biz_action_gates(c->fine_col, c->fine_row);
    EXPECT_EQ(ga.trade, 2);
    EXPECT_EQ(ga.repair, 1);
    c->works_funded = false;
    EXPECT_EQ(r.wq->biz_action_gates(c->fine_col, c->fine_row).repair, 0);
}

// B114: 0x7006F0 / 0x700B30, the chosen lieutenant's face at 4,4 and the list 70 below the top.
GOC_TEST(b114_the_lieutenants_window_shows_his_face) {
    BookRig r("b114");
    if (!r.load() || !r.assets.pal) { std::printf(kSkip); return; }
    ui::LegendWindows lw(r.assets);
    std::uint32_t asked = 0;
    lw.set_face([&](const goc::core::Entity& e) {
        asked = e.id + 1;
        return static_cast<const goc::assets::Sprite*>(nullptr);
    });
    lw.sync(8u, r.world, *r.wq, r.human(), 768, 1);
    EXPECT(lw.lt_open());
    const std::uint32_t first = lw.lieutenant();
    EXPECT(first != 0);
    if (first == 0) return;
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{1, 2, 3, 255});
    lw.draw(fb, 1);
    EXPECT_EQ(asked, r.world.entities().all()[first - 1].id + 1);
    EXPECT(lw.over(410.0f, 100.0f));   // the face's part of the window
    const int row_h = r.assets.ui_font ? r.assets.ui_font->line_height() : 9;
    EXPECT(lw.click(410.0f, 70.0f + 70.0f + static_cast<float>(row_h) + 2.0f, 1));   // the second name
    lw.sync(8u, r.world, *r.wq, r.human(), 768, 1);
    const std::uint32_t second = lw.lieutenant();
    EXPECT(second != 0);
    if (second != first) {
        lw.draw(fb, 1);
        EXPECT_EQ(asked, r.world.entities().all()[second - 1].id + 1);
    }
}

// B106: 0x753110 -> 0x406EBA saves the wage page whichever way the window goes; Escape and a click beside the city do, too.
GOC_TEST(b106_a_new_pay_is_kept_however_the_window_closes) {
    BookRig r("b106");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    Cell* c = place(r, 3);
    EXPECT(c != nullptr);
    if (!c) return;
    run_it(r, *c);
    const std::size_t man = r.wq->biz_manager(c->fine_col, c->fine_row);
    const auto info = goc::game::make_cell_info(*r.world.grid(), *r.assets.econ, c->fine_col, c->fine_row, r.world.economy());
    EXPECT(man != SIZE_MAX && info.has_value());
    if (man == SIZE_MAX || !info) return;
    const int before = r.world.entities().all()[man].paid_wage();
    for (const bool changed : {false, true}) {
        goc::game::Selection sel;
        sel.active = true;
        sel.fc = c->fine_col;
        sel.fr = c->fine_row;
        sel.info = *info;
        const std::vector<std::size_t> roster;
        auto w = window(r, roster);
        w.state.mode = 4;
        w.state.wage = before + 7;
        w.state.wage_changed = changed;   // the arrows set it
        w.close_window(sel);
        EXPECT(!sel.active && w.state.mode == 1);
        EXPECT_EQ(r.world.entities().all()[man].paid_wage(), changed ? before + 7 : before);
    }
}

// GitHub #14: an illegal business of ours has its buttons while we plan; the manager's three (sack, Return to Base, pay)
// are grey while the week runs (0x6B10A0 @0x6B180B).
GOC_TEST(g14_the_managers_buttons_are_for_the_planning) {
    BookRig r("g14");
    if (!r.load() || !r.assets.econ) { std::printf(kSkip); return; }
    Cell* c = place(r, 3);
    EXPECT(c != nullptr);
    if (!c) return;
    run_it(r, *c);
    c->type = 2;   // the Numbers Racket of the report
    c->kind_code = 2;
    c->premises.emplace();
    c->premises->ill_type = 3;
    c->premises->owner_gang = static_cast<std::int8_t>(r.human());
    EXPECT(strip(r, *c));
    r.world.set_planning_enabled(true);
    for (const bool planning : {true, false}) {
        if (planning) r.world.enter_planning();
        else r.world.begin_working_week();
        EXPECT_EQ(r.world.planning(), planning);
        const auto ga = r.wq->biz_action_gates(c->fine_col, c->fine_row);
        EXPECT(ga.manager != SIZE_MAX);
        EXPECT_EQ(ga.sack_ok, planning);
        EXPECT_EQ(ga.pay_ok, planning);
        EXPECT(ga.trade != 2);
    }
}
