// L42 (ui_book): 258 / 259 / 260 / 261 / 262 pins.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

[[maybe_unused]] bool l42_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> l42_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A live person of gang `g` (raw tag `tag`, 0 = any), SIZE_MAX none.
std::size_t l42_man(const World& w, int g, int tag = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            (tag == 0 || all[i].raw_tag == tag))
            return i;
    return SIZE_MAX;
}

}  // namespace

// A booked Recruit reads its record's class byte only (0x5B3440 case 0xF L675 ->
// 0x5BB570: 26 / 27 / 29, any other byte no caption), never the man it is aimed at.
GOC_TEST(w51_261_recruit_booked_class_is_the_records_byte) {
    World w;
    Order o;
    o.kind = OrderKind::Recruit;
    o.target_index1 = 1;
    o.recruit_class = 16;   // the ctor's byte: no class
    EXPECT_EQ(book::booked_card_order_line(w, o), std::string("Recruit"));
    o.recruit_class = 29;
    EXPECT_EQ(book::booked_card_order_line(w, o), std::string("Recruit a hood"));
    o.recruit_class = 26;
    EXPECT_EQ(book::booked_card_order_line(w, o), std::string("Recruit an accountant"));
    o.recruit_class = 27;
    EXPECT_EQ(book::booked_card_order_line(w, o), std::string("Recruit a lawyer"));
}

// The 0x8D glyph before the nick on a HOODS card = person +0x84 bit 0x40 (wanted)
// and not bit 0x80 (held); PERSONNEL never (0x601760).
GOC_TEST(w51_260_hood_nick_badge) {
    Entity e;
    EXPECT_EQ(book::hp_nick_text(e, false, "Lou"), std::string("`Lou'"));
    e.wanted = true;
    EXPECT_EQ(book::hp_nick_text(e, false, "Lou"), std::string("\x8D`Lou'"));
    EXPECT_EQ(book::hp_nick_text(e, true, "Lou"), std::string("`Lou'"));   // PERSONNEL
    e.arrested = true;   // bit 0x80: the bars, no badge
    EXPECT_EQ(book::hp_nick_text(e, false, "Lou"), std::string("`Lou'"));
    e.arrested = false;
    e.wanted = false;
    EXPECT_EQ(book::hp_nick_text(e, false, ""), std::string("`'"));   // an empty nick still prints
}

// A spinner press steps once and latches its id; from 300 ms on, one step per
// frame while LMB stays down, the pointer ignored; the release stops it; no cue.
GOC_TEST(w51_258_clip_spinner_holds_then_repeats) {
    rev3::BookRig r("w51l42spin");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    const int h = r.human();
    const std::size_t man = l42_man(r.world, h, 29);
    if (h < 0 || man == SIZE_MAX) { std::printf("  (skipped: no hood)\n"); return; }
    auto& gd = const_cast<goc::core::GangDef&>(r.world.gangs()[static_cast<std::size_t>(h)]);
    r.ent(man).raw_tag = 26;
    gd.accountant_index1 = static_cast<std::uint32_t>(man) + 1;
    r.ent(man).wage = 50;
    r.st.open = true;
    r.st.left_mode = ui::BookLeft::Accountant;
    const ui::PageSpace ps = ui::page_space(640, 480);
    const auto& page = r.screen->accountant;
    EXPECT(rev3::press(page, ps, book::kAcctPayId));
    EXPECT_EQ(r.st.pay_clip_value, 50);
    r.cues.rows.clear();
    r.st.clock_ms = 1000;
    EXPECT(rev3::press(page, ps, 158));
    EXPECT_EQ(r.st.pay_clip_value, 51);
    EXPECT_EQ(r.st.spin_id, 158);
    EXPECT(r.cues.rows.empty());   // the arms call no 0x407798: silent
    r.st.clock_ms = 1299;
    book::book_spin_tick(r.bx(), true);
    EXPECT_EQ(r.st.pay_clip_value, 51);   // before the 300 ms deadline
    r.st.clock_ms = 1300;
    book::book_spin_tick(r.bx(), true);
    EXPECT_EQ(r.st.pay_clip_value, 52);   // the first frame at or past it
    book::book_spin_tick(r.bx(), true);
    book::book_spin_tick(r.bx(), true);
    EXPECT_EQ(r.st.pay_clip_value, 54);   // then one per frame
    book::book_spin_tick(r.bx(), false);   // release
    EXPECT_EQ(r.st.spin_id, 0);
    book::book_spin_tick(r.bx(), true);
    EXPECT_EQ(r.st.pay_clip_value, 54);
    // 159 steps down and stops at 0.
    r.st.pay_clip_value = 1;
    r.st.clock_ms = 5000;
    EXPECT(rev3::press(page, ps, 159));
    EXPECT_EQ(r.st.pay_clip_value, 0);
    r.st.clock_ms = 5400;
    book::book_spin_tick(r.bx(), true);
    EXPECT_EQ(r.st.pay_clip_value, 0);
    // The hold ends when the clip that laid the widget out closes.
    r.st.pay_clip_ent = SIZE_MAX;
    book::book_spin_tick(r.bx(), true);
    EXPECT_EQ(r.st.spin_id, 0);
}

// VM +477 is live while the human has a lieutenant or holds a building (0x6004C0
// `+312 || 0x4125F0(+0x2F88) == 0` -> 0), and 2 without an accountant.
GOC_TEST(w51_255_audit_item_state_reads_lieutenants_or_held_plane) {
    rev3::BookRig r("w51l42audit");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    const int h = r.human();
    const std::size_t man = l42_man(r.world, h, 29);
    if (h < 0 || man == SIZE_MAX) { std::printf("  (skipped: no hood)\n"); return; }
    auto& gd = const_cast<goc::core::GangDef&>(r.world.gangs()[static_cast<std::size_t>(h)]);
    const std::uint32_t was = gd.accountant_index1;
    gd.accountant_index1 = 0;
    const auto& page = r.screen->accountant;
    EXPECT_EQ(page.audit_order_state(), 2);   // no accountant
    EXPECT(page.orders_toggle_disabled());    // 0x601020
    r.ent(man).raw_tag = 26;
    gd.accountant_index1 = static_cast<std::uint32_t>(man) + 1;
    // Scene1: the human holds men and buildings, so the strip is live.
    EXPECT_EQ(page.audit_order_state(), 0);
    EXPECT(!page.orders_toggle_disabled());
    gd.accountant_index1 = was;
}

// The type-1 event log. A logged man appears in his gang's colour tab with no
// identity test, in log order; Begin empties it; GOCS v151 keeps it across a save.
GOC_TEST(w51_262_dead_log_fills_filters_clears_and_saves) {
    rev3::BookRig r("w51l42dead");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    const int h = r.human();
    int rival = -1;
    for (std::size_t g = 0; g < r.world.gangs().size(); ++g)
        if (static_cast<int>(g) != h) { rival = static_cast<int>(g); break; }
    const std::size_t mine = l42_man(r.world, h);
    const std::size_t theirs = rival < 0 ? SIZE_MAX : l42_man(r.world, rival);
    if (h < 0 || mine == SIZE_MAX || theirs == SIZE_MAX) { std::printf("  (skipped)\n"); return; }
    const int hc = r.world.gangs()[static_cast<std::size_t>(h)].colour_index;
    const int rc = r.world.gangs()[static_cast<std::size_t>(rival)].colour_index;
    EXPECT(book::deaths_report_nodes(r.world, hc).empty());
    auto& os = r.world.orders();
    os.log_dead(r.ent(mine), static_cast<std::uint32_t>(mine) + 1, false);
    os.log_dead(r.ent(theirs), static_cast<std::uint32_t>(theirs) + 1, false);   // unknown to the human
    EXPECT_EQ(os.dead_log().size(), 2u);
    EXPECT_EQ(book::deaths_report_nodes(r.world, hc).size(), 1u);
    EXPECT_EQ(book::deaths_report_nodes(r.world, rc).size(), 1u);
    EXPECT_EQ(os.dead_log()[0].col, static_cast<std::int16_t>(r.ent(mine).fine_col));
    // A man with no gang is not logged by 0x438480.
    Entity none = r.ent(mine);
    none.gang = -1;
    os.log_dead(none, static_cast<std::uint32_t>(mine) + 1, false);
    EXPECT_EQ(os.dead_log().size(), 2u);
    // GOCS: the list survives a mid-week save.
    EXPECT_EQ(goc::core::current_save_version(), 304u);   // merge 55: W51L41 v163, W51L29 v165, W51L46 v166, W51L30 v167, W51L47 v169, W51L51 v175, W51POLICE v181, W51L21B v184, W51L504 v186, W51SNITCH v187, W51L368 v189 (header), W51L28B v190, PR5CHIEF v191, PR4LASTWEEK v192, v193, GENCITYFBI v196, W51L500+GAPTRAFFIC v202; gapcity v204; people2 v215; civilians v224; w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    const std::string path = goctest::temp_fixture("w51_262_deadlog");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", path));
    auto w2 = l42_world();
    EXPECT(w2.has_value());
    if (w2) {
        EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
        EXPECT_EQ(w2->orders().dead_log().size(), 2u);
        EXPECT_EQ(w2->orders().dead_log()[1].index1, static_cast<std::uint32_t>(theirs) + 1);
    }
    std::error_code ec;
    fs::remove(path, ec);
    os.clear_dead_log();   // 0x437D70 at Begin (clear_week_event_log)
    EXPECT(book::deaths_report_nodes(r.world, hc).empty());
}

// PERSONNEL / HOODS 157 / 159 / 231 / 232 act on the release over the same id.
GOC_TEST(w51_259_hire_arrows_fire_on_release_over_the_same_id) {
    rev3::BookRig r("w51l42latch");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    r.st.right_mode = ui::BookRight::Hoods;
    const ui::PageSpace ps = ui::page_space(640, 480);
    auto& page = r.screen->hire;
    ui::WidgetList wl;
    book::BookScreen::page_layout(page, ps, wl, -1.0f, -1.0f);
    const ui::Widget* dn = rev3::find_widget(wl, book::kHireDownId);
    if (!dn) { std::printf("  (skipped: no scroll arrow)\n"); return; }
    // The arrow is hit on its fr10 mask (0x62A6C0 -> 0x6A1420): the box centre of a thin
    // arrow shape can be transparent, so the press / release point is the first opaque pixel.
    float cx = static_cast<float>(dn->rect.x + dn->rect.w / 2);
    float cy = static_cast<float>(dn->rect.y + dn->rect.h / 2);
    for (int y = dn->rect.y; y < dn->rect.y + dn->rect.h; ++y)
        for (int x = dn->rect.x; x < dn->rect.x + dn->rect.w; ++x)
            if (!dn->mask || dn->mask(x, y)) { cx = static_cast<float>(x); cy = static_cast<float>(y); y = dn->rect.y + dn->rect.h; break; }
    const int before = r.st.pers_scroll;
    dn->on_click();   // the press only latches
    EXPECT_EQ(r.st.hp_latch, book::kHireDownId);
    EXPECT_EQ(r.st.pers_scroll, before);
    page.track(ps, cx, cy, true);        // held: still latched
    EXPECT_EQ(r.st.hp_latch, book::kHireDownId);
    page.track(ps, 1.0f, 1.0f, false);   // released over empty paper: silent cancel
    EXPECT_EQ(r.st.hp_latch, 0);
    EXPECT_EQ(r.st.pers_scroll, before);
    dn->on_click();
    page.track(ps, cx, cy, false);       // released over the same id: it acts
    EXPECT_EQ(r.st.hp_latch, 0);
    EXPECT(r.st.pers_scroll > before);
}
