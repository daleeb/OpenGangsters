// L43 (ui_book-3 / ui_book-4) pins: duplicate-order box, Edit re-open,
// job-card prompt / pre-selected area, lawyer word-wrap, crime-type lists.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "core/orders/order_results.h"
#include "core/orders/orders.h"
#include "game/setup_cover.h"
#include "game/spr_font.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/page_space.h"
#include "game/ui/retail_text_break.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::SprFont;
using goc::game::ui::PageSpace;
using goc::game::ui::WidgetList;
using rev3::BookRig;
using rev3::find_widget;
using rev3::press;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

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

// Book a Kill, then the identical one: the box is up, the second record booked behind it.
struct DupRig {
    std::size_t n0 = 0;
};
bool dup_press(BookRig& r, const Stage& s, const PageSpace& ps, DupRig& d) {
    r.ent(s.lead).lt_armory[1] = 3;
    stage_card(r, OrderKind::KillPerson, s.rival);
    d.n0 = plan_size(r, s.hg);
    if (!press(r.screen->gang, ps, book::kTrayIssueId)) return false;
    stage_card(r, OrderKind::KillPerson, s.rival);
    return press(r.screen->gang, ps, book::kTrayIssueId);
}

}  // namespace

// 1b: the duplicate press BOOKS the record (0x48F860 appends) and asks; nothing is gated.
GOC_TEST(w51_263_dup_press_books_then_asks) {
    BookRig r("w51_263_press");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    DupRig d;
    EXPECT(dup_press(r, s, ps, d));
    EXPECT(r.confirm.active);
    EXPECT_EQ(r.confirm.buttons, 4);
    EXPECT(static_cast<bool>(r.confirm.on_no));
    EXPECT_EQ(plan_size(r, s.hg), d.n0 + 2);          // booked while asking
    EXPECT_EQ(r.st.dup_entry, d.n0 + 1);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));   // the card stays
}

// 1e: NO unbooks (0x5BA630) and leaves the card, its target and options up; the dial
// leaves the pending duplicate out while the box is up (1f).
GOC_TEST(w51_263_dup_no_unbooks_and_dial_skips) {
    BookRig r("w51_263_no");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    DupRig d;
    EXPECT(dup_press(r, s, ps, d));
    EXPECT_EQ(plan_size(r, s.hg), d.n0 + 2);
    // 1f: the dial counts the plan without the pending record.
    r.ent(s.lead);
    const int with = r.world.team_time_used(s.hg, s.lead);
    const int skipped = r.world.team_time_used(s.hg, s.lead, r.st.dup_entry);
    EXPECT(skipped <= with);
    book::confirm_decline(r.confirm);
    EXPECT(!r.confirm.active);
    EXPECT_EQ(plan_size(r, s.hg), d.n0 + 1);
    EXPECT_EQ(r.st.dup_entry, SIZE_MAX);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));
    EXPECT(r.st.target_staged);
    EXPECT_EQ(r.world.team_time_used(s.hg, s.lead), skipped);   // a fresh run without R
}

// 1c / 1d: YES gates the booked record, closes the card and browses to it (D6).
GOC_TEST(w51_263_dup_yes_gates_the_booked_entry) {
    BookRig r("w51_263_yes");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    DupRig d;
    EXPECT(dup_press(r, s, ps, d));
    auto yes = std::move(r.confirm.on_yes);
    r.confirm = book::BookConfirm{};
    EXPECT(static_cast<bool>(yes));
    if (yes) yes();
    EXPECT_EQ(plan_size(r, s.hg), d.n0 + 2);
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT_EQ(r.st.card_idx, static_cast<int>(d.n0 + 1));   // the browse goes to R (0x5B3440)
}

// 1d.3: a YES the gate refuses removes the entry (0x48FAE0) and voices.
GOC_TEST(w51_263_dup_yes_refused_removes_the_entry) {
    BookRig r("w51_263_yesref");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    DupRig d;
    EXPECT(dup_press(r, s, ps, d));
    r.ent(s.lead).lt_armory = {};   // the gate now finds no guns (-12)
    r.refusals.clear();
    auto yes = std::move(r.confirm.on_yes);
    r.confirm = book::BookConfirm{};
    if (yes) yes();
    EXPECT_EQ(plan_size(r, s.hg), d.n0 + 1);
    EXPECT_EQ(r.refusals.size(), 1u);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));   // the card stays
}

// Every dismissal short of YES is NO - a page switch runs on_no too.
GOC_TEST(w51_263_page_switch_is_no) {
    BookRig r("w51_263_sw");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    DupRig d;
    EXPECT(dup_press(r, s, ps, d));
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    EXPECT(!r.confirm.active);
    EXPECT_EQ(plan_size(r, s.hg), d.n0 + 1);
}

// D5: a booked card's selection leaves its page plane; NO / Edit put it back; Set Up's
// centre leaves +0x10C and returns SET on NO.
GOC_TEST(w51_263_booked_target_leaves_its_plane) {
    goc::game::StripCoverCache c;
    c.valid = true;
    for (goc::game::SiteMask* m : {&c.sites.collect, &c.sites.ill, &c.sites.s1, &c.sites.s3,
                                   &c.sites.s8, &c.sites.s9, &c.sites.held})
        m->reset(20, 20);
    std::vector<std::uint8_t> sel(400, 0);
    sel[3 * 20 + 3] = sel[3 * 20 + 4] = 1;
    c.sites.collect.set(3, 3);
    c.sites.collect.set(4, 3);
    c.sites.collect.set(7, 7);
    c.note_booked(static_cast<int>(OrderKind::CollectProtection), sel, 20, 3, 3);
    EXPECT(!c.sites.collect.test(3, 3));
    EXPECT(!c.sites.collect.test(4, 3));
    EXPECT(c.sites.collect.test(7, 7));
    c.note_unbooked(static_cast<int>(OrderKind::CollectProtection), sel, 20, 3, 3);
    EXPECT(c.sites.collect.test(3, 3));
    EXPECT(c.sites.collect.test(4, 3));
    // Set Up: a block centre (7, 7).
    c.sites.ill.set(7, 7);
    c.note_booked(static_cast<int>(OrderKind::SetUpBusiness), {}, 20, 7, 7);
    EXPECT(!c.sites.ill.test(7, 7));
    c.sites.held.set(6, 6);   // a held neighbour keeps the centre through 0x5AF9B0's tail
    c.note_unbooked(static_cast<int>(OrderKind::SetUpBusiness), {}, 20, 7, 7);
    EXPECT(c.sites.ill.test(7, 7));   // set unconditionally (0x411E80)
}

// Edit re-opens on the verb's category tab, on the preferred hood, and unbooks through
// 0x5BA630 (the plan loses the record).
GOC_TEST(w51_264_edit_reopens_on_category_and_preferred_man) {
    BookRig r("w51_264_edit");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    r.ent(s.lead).lt_armory[1] = 3;
    const PageSpace ps = ui::page_space(640, 480);
    stage_card(r, OrderKind::KillPerson, s.rival);
    r.st.order_pref = s.hood;   // booked on the hood
    const std::size_t n0 = plan_size(r, s.hg);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT_EQ(plan_size(r, s.hg), n0 + 1);
    r.st.book_cat = 0;
    r.st.card_idx = 0;
    // The booked Kill is the last on the team; browse to it.
    r.st.card_idx = static_cast<int>(n0);
    EXPECT(press(r.screen->gang, ps, book::kJcEditId));
    EXPECT_EQ(plan_size(r, s.hg), n0);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::KillPerson));
    EXPECT_EQ(r.st.book_cat, 3);              // Kill is on the fourth tab (0x5B5340 L499)
    EXPECT_EQ(r.st.order_pref, s.hood);       // 0x5B3440 0x5B6900
}

// + the pre-selected area (0x5B7800): the lieutenant's blocks, as inner 3x3 cells, AND the
// page plane; nothing allocated -> not staged.
GOC_TEST(w51_265_collect_preselects_the_lieutenant_area) {
    BookRig r("w51_265_pre");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    const auto* g = r.world.grid();
    EXPECT(g != nullptr);
    if (!g) return;
    r.st.strip_cover.refresh(r.world);
    book::arm_job_card(r.st, static_cast<int>(OrderKind::CollectProtection));
    book::preselect_lieutenant_area(r.st, r.world, s.lead);
    EXPECT(!r.st.target_staged);   // no area allocated (fresh planning)
    EXPECT(r.st.area_sel.empty());
    // Allocate the block he stands in (known to the gang) and light two of its inner cells and one
    // corner cell on the Collect plane.
    const int bc = r.world.entities().all()[s.lead].fine_col / 5;
    const int br = r.world.entities().all()[s.lead].fine_row / 5;
    EXPECT(r.world.toggle_lieutenant_area(static_cast<std::uint32_t>(s.lead) + 1, bc, br, bc, br) > 0);
    r.st.strip_cover.sites.collect.set(bc * 5 + 1, br * 5 + 1);
    r.st.strip_cover.sites.collect.set(bc * 5 + 3, br * 5 + 2);
    r.st.strip_cover.sites.collect.set(bc * 5, br * 5);   // block corner: not an inner cell
    book::preselect_lieutenant_area(r.st, r.world, s.lead);
    const int fw = static_cast<int>(g->fine_width());
    EXPECT(r.st.target_staged);
    EXPECT(r.st.area_sel.size() > static_cast<std::size_t>((br * 5 + 3) * fw + bc * 5 + 3));
    if (r.st.area_sel.size() > static_cast<std::size_t>((br * 5 + 3) * fw + bc * 5 + 3)) {
        EXPECT(r.st.area_sel[(br * 5 + 1) * fw + bc * 5 + 1] != 0);
        EXPECT(r.st.area_sel[(br * 5 + 2) * fw + bc * 5 + 3] != 0);
        EXPECT(r.st.area_sel[(br * 5) * fw + bc * 5] == 0);
    }
    EXPECT_EQ(r.st.target_fc, bc * 5 + 1);   // the first set cell, row-major
    EXPECT_EQ(r.st.target_fr, br * 5 + 1);
}

// The booked card's "Select territory" fallback names Recruit and Intimidate.
GOC_TEST(w51_265_booked_line_person_pages) {
    BookRig r("w51_265_line");
    if (!r.load()) { std::printf(kSkip); return; }
    Order o;
    o.kind = OrderKind::Recruit;
    o.dest_col = 0xFFFF;
    EXPECT_EQ(book::booked_card_target_line(*r.wq, o), std::string("Select territory / hood"));
    o.kind = OrderKind::IntimidatePerson;
    EXPECT_EQ(book::booked_card_target_line(*r.wq, o), std::string("Select territory / person"));
    o.kind = OrderKind::Explore;
    EXPECT_EQ(book::booked_card_target_line(*r.wq, o), std::string("Select territory"));
}

namespace {
std::optional<SprFont> text_font() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path gfx = fs::path(GOC_GAME_ROOT) / "Graphics";
    const fs::path pal_p = gfx / "game.pal";
    const fs::path spr_p = gfx / "Interface" / "640" / "Font.spr";
    if (!fs::exists(pal_p, ec) || !fs::exists(spr_p, ec)) return std::nullopt;
    auto pal = goc::assets::Palette::load_jasc(pal_p.string());
    if (!pal) return std::nullopt;
    auto b = goc::assets::SpriteBank::load(spr_p.string(), *pal);
    if (!b) return std::nullopt;
    return SprFont::from_bank(std::move(*b));
}
}  // namespace

// 0x6A31E0 counts a space as 4 (text_width says 4 + spacing = 5).
GOC_TEST(w51_268_measure_space_is_4) {
    auto f = text_font();
    if (!f) { std::printf(kSkip); return; }
    EXPECT_EQ(f->measure_6a31e0(" "), 4);
    EXPECT_EQ(f->text_width(std::string(" "), 1), 4 + f->spacing());
    EXPECT_EQ(f->measure_6a31e0("  "), 8);
}

// 0x6A3910's two thresholds - a space candidate breaks only when STRICTLY wider than the
// width, a char candidate breaks at `>=`; a first word that does not fit gives one char.
GOC_TEST(w51_268_break_thresholds) {
    auto f = text_font();
    if (!f) { std::printf(kSkip); return; }
    const std::string text = "aa bb cc";
    const int w_aa_sp = f->measure_6a31e0("aa ");
    std::size_t end = 0;
    // Width exactly the trailing-space span: the space candidate is NOT over, so "aa " is kept and
    // the next char 'b' (span > width) breaks: the line is "aa ".
    EXPECT(ui::retail_break_6a3910(*f, text, w_aa_sp, 0, end));
    EXPECT_EQ(end, 3u);
    // One px narrower: the space candidate is over -> v5 stays at the last good break; "aa" fits as
    // chars (a, a), then the space breaks with v5 == 0 -> the line is the one-char fallback.
    EXPECT(ui::retail_break_6a3910(*f, text, f->measure_6a31e0("aa") - 1, 0, end));
    EXPECT_EQ(end, 1u);
    // The char threshold is inclusive: a width equal to the span including the next char breaks
    // before it.
    EXPECT(ui::retail_break_6a3910(*f, "abcd", f->measure_6a31e0("abc"), 0, end));
    EXPECT_EQ(end, 1u);   // no space seen: v5 == 0
    // Used up.
    EXPECT(!ui::retail_break_6a3910(*f, text, 100, text.size(), end));
}

// At most five rows, the rest cleared; trailing spaces kept.
GOC_TEST(w51_268_five_rows_max_and_clear) {
    auto f = text_font();
    if (!f) { std::printf(kSkip); return; }
    std::string t;
    for (int i = 0; i < 40; ++i) t += "word ";
    const auto rows = ui::lawyer_rows_6c8350(*f, t, 80);
    for (const std::string& r : rows) EXPECT(!r.empty());
    EXPECT(rows[0].back() == ' ');   // the break keeps its trailing space
    const auto one = ui::lawyer_rows_6c8350(*f, "short", 168);
    EXPECT_EQ(one[0], std::string("short"));
    for (std::size_t i = 1; i < one.size(); ++i) EXPECT(one[i].empty());
}

// The Crimes lists are the result log's type-0 nodes in log order; the same-type click
// keeps the index; the lists empty with the log.
GOC_TEST(w51_269_crimes_from_result_log) {
    BookRig r("w51_269");
    if (!r.load()) { std::printf(kSkip); return; }
    const Stage s = stage(r);
    EXPECT(s.ok());
    if (!s.ok()) return;
    r.world.orders().clear_result_log();
    const auto& all = r.world.entities().all();
    auto add = [&](std::size_t who, OrderKind k, std::uint16_t cell, std::uint8_t code) {
        r.world.orders().log_order_result(who, all[who], k, cell, cell, code, {}, 0);
    };
    add(s.lead, OrderKind::KillPerson, 1, goc::core::kResultCompleted);
    add(s.lead, OrderKind::KillPerson, 2, goc::core::kResultFailed);
    add(s.rival, OrderKind::KillPerson, 3, goc::core::kResultCompleted);
    add(s.lead, OrderKind::Ambush, 4, goc::core::kResultCompleted);
    // A docket-only crime (no result node) adds nothing.
    const int kill_t = book::law_order_type(static_cast<std::uint8_t>(OrderKind::KillPerson));
    const int ambush_t = book::law_order_type(static_cast<std::uint8_t>(OrderKind::Ambush));
    EXPECT(kill_t >= 0 && ambush_t >= 0);
    EXPECT_EQ(r.screen->lawyer.crimes_of_type(kill_t).size(), 2u);
    EXPECT_EQ(r.screen->lawyer.crimes_of_type(ambush_t).size(), 1u);
    r.world.orders().clear_result_log();
    EXPECT(r.screen->lawyer.crimes_of_type(kill_t).empty());
}
