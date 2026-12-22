// SNITCH (ui_book-10). Pins for:
//   The Snitch tabs are the city's unspent snitches (0x751230 / 0x74E8D0 / 0x751820)
//   the snitch offer: toggles 100-104, the summed price, the speech, the Accept clip and the
//           purchase (0x750D70 / 0x751370 / 0x751820 / 0x6317B0 / 0x631F40 / 0x631FC0)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <variant>
#include <vector>

#include "core/sim/world.h"
#include "game/command_log.h"
#include "game/sim_commands.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/world_queries.h"
#include "rev3_rig.h"
#include "test_framework.h"

using goc::core::Entity;
using rev3::BookRig;
namespace book = goc::game::ui::book;
using goc::game::ui::UiCue;
using goc::game::ui::WidgetList;

namespace {

goc::game::ui::PageSpace sn_ps() { return goc::game::ui::page_space(640, 480); }

const goc::game::ui::Widget* find_w(const WidgetList& l, int id) {
    for (const auto& w : l.widgets())
        if (w.id == id) return &w;
    return nullptr;
}

// Press widget `id` of the page (its on_click); false when there is no live action.
// Merge 55 (lane/w51l49): Accept is hit on LL fr101's face and 1-bit mask
// (0x592C60 L53 -> 0x62A6C0 -> 0x6A1420), so a release aims at the first opaque pixel of its box.
void opaque_point(const goc::game::ui::Widget& w, float& x, float& y) {
    x = static_cast<float>(w.rect.x + 2);
    y = static_cast<float>(w.rect.y + 2);
    for (int yy = w.rect.y; yy < w.rect.y + w.rect.h; ++yy)
        for (int xx = w.rect.x; xx < w.rect.x + w.rect.w; ++xx)
            if (!w.mask || w.mask(xx, yy)) {
                x = static_cast<float>(xx);
                y = static_cast<float>(yy);
                return;
            }
}

bool press(BookRig& r, int id) {
    WidgetList l;
    r.screen->diplomacy.layout(sn_ps(), l);
    const auto* w = find_w(l, id);
    if (!w || !w->on_click) return false;
    w->on_click();
    return true;
}

std::size_t cues(const BookRig& r, UiCue c) {
    return static_cast<std::size_t>(std::count(r.cues.rows.begin(), r.cues.rows.end(), c));
}

// The session start of the book: 0x74E8D0 then the fill 0x751230.
void book_session_start(BookRig& r) {
    book::reset_session(r.st);
    book::snitch_fill_tabs(r.st, r.world);
    r.st.open = true;
    r.st.left_mode = goc::game::ui::BookLeft::Diplomacy;
    r.st.right_mode = goc::game::ui::BookRight::Diplomacy;
}

struct Staged {
    std::size_t human = 0;
    std::size_t rival = 0;
    int row = 0;   // the rival's colour row
};

// Stage a priced offer: a rival with nine unknown list entries (Intelligence 200), the rest known,
// cash 100000, the counts refilled (the week's book build) and the book at the session start.
bool stage(BookRig& r, Staged& s) {
    auto& w = r.world;
    s.human = goc::game::human_gang_slot(w);
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (g == s.human || !w.gangs()[g].active) continue;
        if (w.gang_list_sequence(static_cast<int>(g)).size() >= 9) { s.rival = g; break; }
    }
    if (s.rival == s.human || w.gang_list_sequence(static_cast<int>(s.rival)).size() < 9) return false;
    auto& all = w.entities_mutable().all_mutable();
    const auto bit = static_cast<std::uint8_t>(1u << s.human);
    const auto seq = w.gang_list_sequence(static_cast<int>(s.rival));
    for (const std::size_t i : seq) all[i].identity_known_mask |= bit;
    for (std::size_t k = 0; k < 9; ++k) {
        all[seq[k]].identity_known_mask &= static_cast<std::uint8_t>(~bit);
        all[seq[k]].intelligence = 200;
    }
    w.debug_set_gang_cash(s.human, 100000);
    w.snitch_fill_all();
    s.row = w.gangs()[s.rival].colour_index & 3;
    book_session_start(r);
    return !w.spy_patrol().spies().empty();
}

std::string surname(const goc::core::World& w, std::size_t g) { return w.command_surname(g); }

}  // namespace

// ---- ----------------------------------------------------------------------------

// 0x751230: tab k is the k-th unspent city snitch in list order, whatever the player's colour.
GOC_TEST(w51_293_tabs_name_city_spies_any_colour) {
    BookRig r("w51s1");
    if (!r.load()) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    r.world.set_human_gang_colour(3);   // orange
    book_session_start(r);
    const auto& sp = r.world.spy_patrol().spies();
    EXPECT(sp.size() >= 3);
    if (sp.size() < 3) return;
    for (std::size_t k = 0; k < 3; ++k) {
        EXPECT_EQ(static_cast<int>(r.st.dip_tab_spy[k]) - 1, static_cast<int>(sp[k].entity_index));
        EXPECT_EQ(static_cast<int>(r.st.dip_tab_state[k]), 0);
    }
}

// 0x751230 L42: a spent snitch is skipped; a tab that is not refilled keeps its state 2 (no widget
// action: 0x62ACA0 answers 11, a swallowed click).
GOC_TEST(w51_293_spent_spy_skipped) {
    BookRig r("w51s2");
    if (!r.load()) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    auto& sp = r.world.spy_patrol_mutable().spies_mutable();
    EXPECT(sp.size() >= 3);
    if (sp.size() < 3) return;
    sp[1].b9a = 1;
    book_session_start(r);
    EXPECT_EQ(static_cast<int>(r.st.dip_tab_spy[0]) - 1, static_cast<int>(sp[0].entity_index));
    EXPECT_EQ(static_cast<int>(r.st.dip_tab_spy[1]) - 1, static_cast<int>(sp[2].entity_index));
    EXPECT_EQ(static_cast<int>(r.st.dip_tab_state[2]), 2);
    WidgetList l;
    r.screen->diplomacy.layout(sn_ps(), l);
    const auto* w = find_w(l, book::kDiploSnitchTabId0 + 2);
    EXPECT(w != nullptr);
    if (w) EXPECT(!w->on_click);
}

// 0x751820: a buy sets every tab state 2 and +0x9A on every table spy; the weekly 0x631130
// clear plus the next book build (0x751230) brings the tabs back.
GOC_TEST(w51_293_buy_disables_all_tabs_until_weekly) {
    BookRig r("w51s3");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    EXPECT(press(r, book::kDiploSnitchTabId0));
    EXPECT(press(r, book::kDiploStanceId0 + s.row));
    EXPECT(r.st.dip_clip);
    EXPECT(press(r, book::kDiploAcceptId));
    WidgetList l;
    r.screen->diplomacy.layout(sn_ps(), l);
    const auto* acc = find_w(l, book::kDiploAcceptId);
    EXPECT(acc != nullptr);
    if (!acc) return;
    {
        float ax = 0.0f, ay = 0.0f;
        opaque_point(*acc, ax, ay);   // merge 55: 324, the face's mask (0x6A1420)
        r.screen->diplomacy.track(sn_ps(), ax, ay, false);
    }
    for (std::size_t k = 0; k < 3; ++k) {
        EXPECT_EQ(static_cast<int>(r.st.dip_tab_state[k]), 2);
        EXPECT_EQ(static_cast<int>(r.world.spy_patrol().spies()[k].b9a), 1);
    }
    r.world.spy_patrol_mutable().spies_mutable()[0].b9a = 0;   // the weekly 0x631130 clear
    r.world.spy_patrol_mutable().spies_mutable()[1].b9a = 0;
    r.world.spy_patrol_mutable().spies_mutable()[2].b9a = 0;
    book::snitch_fill_tabs(r.st, r.world);
    for (std::size_t k = 0; k < 3; ++k) EXPECT_EQ(static_cast<int>(r.st.dip_tab_state[k]), 0);
}

// 0x5ECBA0: a snitch click keeps the gang tab index (the card only hides) and acts only
// when the tab differs from the selected one (no second cue).
GOC_TEST(w51_293_tab_click_keeps_gang_tab) {
    BookRig r("w51s4");
    if (!r.load()) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    book_session_start(r);
    r.st.dip_gang = 2;
    const std::size_t c0 = cues(r, UiCue::Click);
    EXPECT(press(r, book::kDiploSnitchTabId0));
    EXPECT_EQ(r.st.dip_gang, 2);
    EXPECT(!r.st.dip_card_shown);
    EXPECT_EQ(r.st.dip_snitch, 0);
    EXPECT_EQ(cues(r, UiCue::Click), c0 + 1);
    EXPECT(press(r, book::kDiploSnitchTabId0));   // the same tab again: nothing
    EXPECT_EQ(cues(r, UiCue::Click), c0 + 1);
    // A gang tab brings the card back (+17080 = 1) and leaves the snitch.
    const std::size_t human = goc::game::human_gang_slot(r.world);
    for (int row = 0; row < 4; ++row) {
        const int g = r.world.gang_of_colour_row(row);
        if (g < 0 || static_cast<std::size_t>(g) == human) continue;
        EXPECT(press(r, book::kDiploTabId0 + row));
        EXPECT(r.st.dip_card_shown);
        EXPECT_EQ(r.st.dip_snitch, -1);
        break;
    }
}

// ---- ----------------------------------------------------------------------------

// 0x751370 0x631F40: the offer sums the toggled targets' prices and speaks the exact line.
GOC_TEST(w51_294_offer_sums_toggled_targets) {
    BookRig r("w51s5");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    auto& w = r.world;
    std::size_t other = s.human;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (g != s.human && g != s.rival && w.gangs()[g].active) { other = g; break; }
    if (other == s.human) { std::printf("  (no second rival - skipped)\n"); return; }
    const int orow = w.gangs()[other].colour_index & 3;
    const std::uint32_t spy = r.st.dip_tab_spy[0] - 1;
    EXPECT(press(r, book::kDiploSnitchTabId0));
    EXPECT(press(r, book::kDiploStanceId0 + std::min(s.row, orow)));
    EXPECT(press(r, book::kDiploStanceId0 + std::max(s.row, orow)));
    EXPECT(press(r, book::kDiploStanceId0 + 4));
    const int expect_price = w.snitch_price(spy, s.rival, s.human) +
                             w.snitch_price(spy, other, s.human) +
                             w.snitch_price(spy, 4, s.human);
    EXPECT_EQ(r.st.dip_price, expect_price);
    // The text: "I know <gang k>, <gang k'> and <hoods>." in colour-row order (the retail anchors:
    // 0x751370; " and " when one phrase remains, ", " otherwise).
    const auto phrase = [&](std::size_t g) {
        const int c = w.snitch_count(spy, g);
        const std::string n = surname(w, g);
        return c == 1 ? "1 of " + n + "'s hoods"
               : c > 1 ? std::to_string(c) + " of " + n + "'s hoods"
                       : "nothing of " + n + "'s hoods";
    };
    const std::size_t first = s.row < orow ? s.rival : other;
    const std::size_t second = s.row < orow ? other : s.rival;
    const int c4 = w.snitch_count(spy, 4);
    const std::string hoods = c4 == 1 ? "1 available hood."
                              : c4 > 1 ? std::to_string(c4) + " available hoods."
                                       : "no available hoods.";
    EXPECT(r.st.dip_text == "I know " + phrase(first) + ", " + phrase(second) + " and " + hoods);
}

// 0x750D70 L27: the click cue always plays, the own colour row toggles nothing.
GOC_TEST(w51_294_own_colour_refused_cue_plays) {
    BookRig r("w51s6");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    EXPECT(press(r, book::kDiploSnitchTabId0));
    const int own = r.world.gangs()[s.human].colour_index & 3;
    const std::size_t c0 = cues(r, UiCue::Click);
    EXPECT(press(r, book::kDiploStanceId0 + own));
    EXPECT_EQ(cues(r, UiCue::Click), c0 + 1);
    for (const bool t : r.st.dip_toggle) EXPECT(!t);
}

// 0x751370: a zero-price offer shows no clip and has no Accept (the "reveal-all" case).
GOC_TEST(w51_294_zero_price_no_clip) {
    BookRig r("w51s7");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    auto& all = r.world.entities_mutable().all_mutable();
    const auto bit = static_cast<std::uint8_t>(1u << s.human);
    for (const std::size_t i : r.world.snitch_target_walk(4)) all[i].identity_known_mask |= bit;
    r.world.snitch_fill_all();   // count[4] = 0: no unknown hood
    EXPECT(press(r, book::kDiploSnitchTabId0));
    EXPECT(press(r, book::kDiploStanceId0 + 4));
    EXPECT_EQ(r.st.dip_price, 0);
    EXPECT(!r.st.dip_clip);
    EXPECT(r.st.dip_text == "I know no available hoods.");
    WidgetList l;
    r.screen->diplomacy.layout(sn_ps(), l);
    EXPECT(find_w(l, book::kDiploAcceptId) == nullptr);
}

// 0x751370: cash below the price marks Accept 2 (draws fr 103) and it has no widget.
GOC_TEST(w51_294_short_cash_accept_dead) {
    BookRig r("w51s8");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    r.world.debug_set_gang_cash(s.human, 1);
    EXPECT(press(r, book::kDiploSnitchTabId0));
    EXPECT(press(r, book::kDiploStanceId0 + s.row));
    EXPECT(r.st.dip_price > 1);
    EXPECT(r.st.dip_clip);
    EXPECT_EQ(static_cast<int>(r.st.dip_accept), 2);
    WidgetList l;
    r.screen->diplomacy.layout(sn_ps(), l);
    EXPECT(find_w(l, book::kDiploAcceptId) == nullptr);
    // Reject (117) never has a widget (state +17761 is 2 and never written).
    EXPECT(find_w(l, 117) == nullptr);
}

// 0x751820: the reveal per toggle on the selected spy's counts, cash -= price (no check, no ledger),
// the toggles persist, the card returns with the gang tab kept.
GOC_TEST(w51_294_buy_reveals_each_toggle_debits_no_ledger_keeps_toggles) {
    BookRig r("w51s9");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    auto& w = r.world;
    r.st.dip_gang = static_cast<int>(s.rival);
    EXPECT(press(r, book::kDiploSnitchTabId0));
    EXPECT(press(r, book::kDiploStanceId0 + s.row));
    EXPECT(r.st.dip_clip);
    const std::uint32_t spy = r.st.dip_tab_spy[0] - 1;
    const int price = r.st.dip_price;
    const int count = w.snitch_count(spy, s.rival);
    EXPECT(count > 0);
    const auto unknown = w.snitch_unknown_walk(s.rival, s.human);
    const std::int64_t cash0 = w.gangs()[s.human].cash;
    const auto ledger0 = w.gangs()[s.human].ledger;
    EXPECT(press(r, book::kDiploAcceptId));
    WidgetList l;
    r.screen->diplomacy.layout(sn_ps(), l);
    const auto* acc = find_w(l, book::kDiploAcceptId);
    EXPECT(acc != nullptr);
    if (!acc) return;
    // Cash falls below the price between the toggle and the release: retail takes it anyway.
    w.debug_set_gang_cash(s.human, 3);
    {
        float ax = 0.0f, ay = 0.0f;
        opaque_point(*acc, ax, ay);   // merge 55: 324, the face's mask (0x6A1420)
        r.screen->diplomacy.track(sn_ps(), ax, ay, false);
    }
    EXPECT_EQ(w.gangs()[s.human].cash, static_cast<std::int64_t>(3 - price));
    (void)cash0;
    EXPECT_EQ(w.gangs()[s.human].ledger.purchases_paid, ledger0.purchases_paid);
    EXPECT_EQ(w.gangs()[s.human].ledger.wages_paid, ledger0.wages_paid);
    // The first `count` unknown walk entries are named, the rest are not.
    const auto& all = w.entities().all();
    for (std::size_t k = 0; k < unknown.size(); ++k)
        EXPECT_EQ(all[unknown[k]].identity_known_to(static_cast<int>(s.human)),
                  k < static_cast<std::size_t>(count));
    EXPECT(r.st.dip_toggle[static_cast<std::size_t>(s.row)]);   // toggles persist
    EXPECT(r.st.dip_card_shown);
    EXPECT_EQ(r.st.dip_snitch, -1);
    EXPECT_EQ(r.st.dip_gang, static_cast<int>(s.rival));   // the gang tab index is kept
    EXPECT(!r.st.dip_clip);
}

// 0x751230 L54 / 0x631F40: the counts are the week's snapshot; the price base re-sums the live unknowns.
GOC_TEST(w51_294_counts_snapshot_at_week_build) {
    BookRig r("w51s10");
    Staged s;
    if (!r.load() || !stage(r, s)) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    auto& w = r.world;
    const std::uint32_t spy = w.spy_patrol().spies()[0].entity_index;
    const int count0 = w.snitch_count(spy, s.rival);
    const int price0 = w.snitch_price(spy, s.rival, s.human);
    EXPECT(count0 > 0 && price0 > 0);
    // Reveal the first unknown member by another path: the snapshot stays, the base re-sums.
    const auto unknown = w.snitch_unknown_walk(s.rival, s.human);
    w.entities_mutable().all_mutable()[unknown[0]].identity_known_mask |=
        static_cast<std::uint8_t>(1u << s.human);
    EXPECT_EQ(w.snitch_count(spy, s.rival), count0);
    w.snitch_fill_counts(spy, s.human);   // the next book build re-takes it
    EXPECT(w.snitch_count(spy, s.rival) <= count0);
}

// 0x631FC0: target 4 walks the reserve city+0x124 then the hoods city+0x64, class 29 only.
GOC_TEST(w51_294_target4_walks_reserve_then_hoods) {
    BookRig r("w51s11");
    if (!r.load()) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const auto& w = r.world;
    const auto& all = w.entities().all();
    std::vector<std::size_t> expect;
    for (const std::uint32_t i1 : w.reserve_list())
        if (i1 > 0 && i1 <= all.size() && all[i1 - 1].raw_tag == 29) expect.push_back(i1 - 1);
    for (const std::uint32_t i1 : w.hood_list())
        if (i1 > 0 && i1 <= all.size() && all[i1 - 1].raw_tag == 29) expect.push_back(i1 - 1);
    EXPECT(w.snitch_target_walk(4) == expect);
    for (const std::size_t i : w.snitch_target_walk(4)) EXPECT_EQ(static_cast<int>(all[i].raw_tag), 29);
}

// 0x751370 0x6A3910: the speech wraps at the record width, at most seven rows.
GOC_TEST(w51_294_speech_wraps_at_record_width) {
    BookRig r("w51s12");
    if (!r.load() || !r.assets.ui_font) { std::printf("  (skipped: install or Scene1 absent)\n"); return; }
    const goc::game::SprFont& f = *r.assets.ui_font;
    const std::string text = "I know 2 of Capone's hoods, nothing of Moran's hoods and 3 available hoods.";
    const auto rows = book::snitch_lines(f, text, 194);
    std::string joined;
    int used = 0;
    for (const auto& row : rows) {
        joined += row;
        if (!row.empty()) ++used;
        EXPECT(f.measure_6a31e0(row) <= 194);
    }
    EXPECT(used >= 2);
    EXPECT(joined == text);
    std::printf("  speech rows: %d\n", used);
}

// The replay log: the new SnitchBuyCmd payload round-trips (GOCL v2).
GOC_TEST(w51_294_snitch_cmd_round_trips_in_the_log) {
    goc::game::CommandLog log;
    goc::game::SnitchBuyCmd c;
    c.gang = 1;
    c.spy_entity = 77;
    c.mask = 0x15;
    c.price = 1234;
    c.table[0] = 78;
    c.table[1] = 79;
    c.table[2] = 80;
    log.stage(5, c);
    log.commit(goc::game::CmdId::SnitchBuy);
    goc::game::CommandLog back;
    EXPECT(goc::game::deserialize(goc::game::serialize(log), back));
    EXPECT_EQ(static_cast<int>(back.records().size()), 1);
    if (back.records().size() != 1) return;
    const auto* p = std::get_if<goc::game::SnitchBuyCmd>(&back.records()[0].payload);
    EXPECT(p != nullptr);
    if (!p) return;
    EXPECT_EQ(static_cast<int>(p->spy_entity), 77);
    EXPECT_EQ(static_cast<int>(p->mask), 0x15);
    EXPECT_EQ(p->price, 1234);
    EXPECT_EQ(static_cast<int>(p->table[2]), 80);
    // A version-1 file holding a SnitchBuy is refused (the {gang, target} payload cannot replay).
    std::vector<std::uint8_t> bytes = goc::game::serialize(log);
    bytes[4] = 1;   // the version word
    goc::game::CommandLog none;
    EXPECT(!goc::game::deserialize(bytes, none));
}
