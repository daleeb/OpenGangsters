// Lane GAPBOOK (2026-12-07) pins: the OpenGOC gap sort's tier B / E book, economy, organiser, render
// and menu rows. MessageInbox_WeeklyPurge 0x482450 (the rollover 0x65FA00 step 9, @0x65FBB9-
// @0x65FBE7): every record of the four category lists goes at the week's turn, the unread bytes and
// the Override latch clear.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/orders/order_results.h"
#include "core/sim/save_state.h"
#include "core/sim/telegrams.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/cell_info.h"
#include "game/session_tick.h"
#include "game/world_queries.h"
#include "game/sound_director.h"
#include "game/frame_context.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_state.h"
#include "game/ui/msg_reader.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Telegram;
using goc::core::TelegramFeed;
using goc::core::World;

namespace {

Telegram gb_record(std::uint8_t type, const char* msg, int c, int r) {
    Telegram t;
    t.type = type;
    t.from = "Joe";
    t.location = "Main St";
    t.message = msg;
    t.cell_c = c;
    t.cell_r = r;
    t.pos_c = c;
    t.pos_r = r;
    return t;
}

bool gb_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

}  // namespace

// 0x482450: all four category lists are emptied (counts +0x14 / +0x34 / +0x54 / +0x74 := 0), so a
// type-2 record of the new week is no longer dropped as a near copy of last week's (0x481E20's
// dedupe runs against the live lists only).
GOC_TEST(gapbook_feed_weekly_purge_0x482450_empties_the_four_lists) {
    TelegramFeed feed;
    Telegram a = gb_record(2, "fight", 10, 10);   // category 0
    Telegram b = gb_record(4, "biz", 11, 10);     // category 1
    Telegram c = gb_record(8, "police", 12, 10);  // category 2
    Telegram d = gb_record(9, "civic", 13, 10);   // category 3
    EXPECT(feed.insert(a));
    EXPECT(feed.insert(b));
    EXPECT(feed.insert(c));
    EXPECT(feed.insert(d));
    Telegram near = gb_record(2, "fight again", 10, 10);
    EXPECT(!feed.insert(near));   // same week: a type-2 within 1000 px is dropped
    EXPECT_EQ(feed.purges(), 0u);
    feed.weekly_purge();
    for (const auto& list : feed.live()) EXPECT(list.empty());
    EXPECT_EQ(feed.purges(), 1u);
    EXPECT(feed.purge_mark() >= d.id);    // the last id issued before the purge
    Telegram next = gb_record(2, "fight again", 10, 10);
    EXPECT(feed.insert(next));            // the new week: nothing left to dedupe against
    EXPECT(next.id > feed.purge_mark());
}

// 0x481E20 case 7: the fourth text line of a sighting (0x481000) is the seen man's name. Every man has
// a record of his own; a second sighting of the same man is dropped within 1000 px of the first and
// takes its place from farther away. Ten records are kept.
GOC_TEST(reports16_every_man_seen_keeps_a_message_0x481E20) {
    const auto seen = [](const char* name, char ink, int c, int r) {
        return gb_record(7, (std::string("I've just seen \n\x02") + ink + name + "\n\x02\x01 moving round here!").c_str(),
                         c, r);
    };
    TelegramFeed feed;
    const auto& list = feed.live()[1];
    Telegram a = seen("\"Ace\" Gallo", 8, 10, 10), b = seen("\"Knuckles\" Moran", 8, 11, 10);
    EXPECT(feed.insert(a));
    EXPECT(feed.insert(b));                    // another man, one square on
    EXPECT_EQ(list.size(), std::size_t{2});
    Telegram near = seen("\"Ace\" Gallo", 8, 12, 10);
    EXPECT(!feed.insert(near));                // the same man, 192 px on
    Telegram far = seen("\"Ace\" Gallo", 8, 40, 10);
    EXPECT(feed.insert(far));                  // the same man, 2880 px on: the old record goes
    EXPECT_EQ(list.size(), std::size_t{2});
    EXPECT(list[0].id == b.id && list[1].id == far.id);
    EXPECT_EQ(far.serial, a.serial);
    EXPECT(feed.retired() == std::vector<std::uint32_t>{a.id});
    Telegram other = seen("\"Ace\" Gallo", static_cast<char>(188), 40, 10);
    EXPECT(feed.insert(other));                // the same name in another gang's ink
    for (int i = 0; i < 12; ++i) {
        Telegram t = seen(("\"No. " + std::to_string(i) + "\" Rossi").c_str(), 8, 40, 10);
        EXPECT(feed.insert(t));
    }
    EXPECT_EQ(list.size(), std::size_t{10});
    // Without a gang the name stands in the third line and the fourth is empty: any two are alike.
    TelegramFeed plain;
    Telegram p = gb_record(7, "I've just seen one man moving round here!", 10, 10);
    Telegram q = gb_record(7, "I've just seen another man moving round here!", 11, 10);
    EXPECT(plain.insert(p));
    EXPECT(!plain.insert(q));
}

// The player's inbox (city+0x24D0) through the session's telegram feed: the purge deletes the
// reader's records, clears the unread bytes +0x88..+0x8B and turns Override (+0xA4 / +0x90, the
// 0x482930 latch) off; a record composed before the purge (id <= the mark) never reaches the reader,
// one composed after it does.
GOC_TEST(gapbook_reader_weekly_purge_0x482450_clears_inbox_unread_and_override) {
    rev3::BookRig r("gapbook_purge");
    if (!r.assets_ok) { std::printf("  (skipped: shell assets)\n"); return; }
    goc::game::SoundDirector snd;
    goc::game::ui::MsgReader reader{*r.ctx, r.cues};
    goc::game::ui::WeekEnd week_end;
    const std::string scene = "Scene1";
    goc::game::SessionTick tick{*r.ctx, snd, r.st, reader, r.cues, week_end, scene, false,
                                [] {}, [] {}};
    TelegramFeed& feed = r.world.telegram_feed();
    Telegram a = gb_record(4, "last week", 20, 20);
    EXPECT(feed.insert(a));
    feed.composed().push_back(a);
    tick.telegram_feed();
    EXPECT_EQ(reader.inbox.msgs.size(), 1u);
    EXPECT(reader.inbox.unread[1]);
    reader.inbox.mute_all = true;   // the player pressed Override (412 -> 0x482930)
    reader.inbox.filter[2] = true;  // a category mute byte +0x8C.. (not touched by 0x482450)
    // A record composed but not drained before the turn: it goes with its list.
    Telegram b = gb_record(9, "same week, undrained", 21, 20);
    EXPECT(feed.insert(b));
    feed.composed().push_back(b);
    feed.weekly_purge();
    // The new week's first record.
    Telegram c = gb_record(8, "new week", 22, 20);
    EXPECT(feed.insert(c));
    feed.composed().push_back(c);
    tick.telegram_feed();
    EXPECT_EQ(reader.inbox.msgs.size(), 1u);
    if (!reader.inbox.msgs.empty()) EXPECT_EQ(reader.inbox.msgs[0].feed_id, c.id);
    EXPECT(!reader.inbox.unread[1]);
    EXPECT(!reader.inbox.unread[3]);
    EXPECT(reader.inbox.unread[2]);   // set again by the new week's record
    EXPECT(!reader.inbox.mute_all);
    EXPECT(reader.inbox.filter[2]);
    EXPECT_EQ(reader.purges_seen, 1u);
    // No second purge: the next drain keeps the records.
    tick.telegram_feed();
    EXPECT_EQ(reader.inbox.msgs.size(), 1u);
}

// (capture run H2, 2026-12-18): the reader open on a category across the weekly
// purge 0x482450 keeps its display list. 0x482450 frees the records and clears the unread bytes, and
// 0x69B4B0 rebuilds the panel's list only when the shown category's unread byte is set, so
// the counter and the shown message stay ("6 / 7" over an emptied inbox) until a record of the shown
// category arrives (0x481E20 sets the byte) or the reader is reopened (0x482770 -> 0x69BF60).
GOC_TEST(gapbook_reader_open_across_the_purge_keeps_its_list_until_rebuilt_0x69B4B0) {
    rev3::BookRig r("gapbook_purge_open");
    if (!r.assets_ok) { std::printf("  (skipped: shell assets)\n"); return; }
    goc::game::ui::MsgReader reader{*r.ctx, r.cues};
    for (int i = 0; i < 3; ++i)
        reader.enqueue(4, "biz" + std::to_string(i), "body" + std::to_string(i), 20 + i, 20);
    reader.enqueue(8, "police", "police body", 25, 20);   // category 2
    reader.open_on_category(1);
    reader.nav(-1);                                          // 2 / 3
    EXPECT_EQ(reader.shown_count(), 3);
    EXPECT_EQ(reader.shown_pos(), 2);
    reader.weekly_purge();
    EXPECT(reader.inbox.msgs.empty());
    EXPECT(!reader.inbox.unread[1]);
    // The open reader: same counter, same record, the bar walks the kept list.
    EXPECT_EQ(reader.shown_count(), 3);
    EXPECT_EQ(reader.shown_pos(), 2);
    EXPECT(reader.current_msg() != nullptr);
    if (reader.current_msg()) EXPECT_EQ(reader.current_msg()->title, std::string("biz1"));
    reader.nav(2);
    EXPECT_EQ(reader.shown_pos(), 3);
    reader.nav(-2);
    EXPECT_EQ(reader.shown_pos(), 1);
    // A record of ANOTHER category does not rebuild the list.
    reader.enqueue(9, "civic", "civic body", 26, 20);
    EXPECT_EQ(reader.shown_count(), 3);
    // A record of the shown category sets the unread byte: the list is rebuilt from the live inbox.
    reader.enqueue(4, "biz new", "body new", 27, 20);
    EXPECT_EQ(reader.shown_count(), 1);
    // A closed reader keeps nothing: the opener rebuilds (run E: "0 / 0" after a purge).
    reader.weekly_purge();
    EXPECT_EQ(reader.shown_count(), 1);   // still open on category 1: the kept one-record list
    reader.inbox.open = false;
    reader.weekly_purge();
    reader.open_on_category(1);
    EXPECT_EQ(reader.shown_count(), 0);
    EXPECT_EQ(reader.shown_pos(), 0);
}

// 0x65FA00 calls 0x482450 at every rollover (@0x65FBE1, x4 over city+0x24D4[g]).
GOC_TEST(gapbook_rollover_runs_the_weekly_purge_0x65FA00_step9) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(false);
    Telegram a = gb_record(4, "week 0", 30, 30);
    EXPECT(w.telegram_feed().insert(a));
    const double ts = w.scheduler().tick_seconds();
    int budget = 4000;
    while (w.week() == 0 && budget-- > 0) w.advance(ts);
    EXPECT_EQ(w.week(), 1u);
    EXPECT_EQ(w.telegram_feed().purges(), 1u);
    EXPECT(w.telegram_feed().purge_mark() >= a.id);
    bool still_there = false;
    for (const auto& list : w.telegram_feed().live())
        for (const Telegram& t : list)
            if (t.id == a.id) still_there = true;
    EXPECT(!still_there);
}

// Order_name 0x561450 (the order-report builders 0x481290 / 0x481860): "%s" of city+0x170C + 32 k,
// the Crime.txt row's crimeString (record +0x14, sec.5), in "%s order failed." and
// "I've completed the %s order.".
GOC_TEST(gapbook_order_telegrams_name_the_crime_string_0x561450) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    auto crimes = goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(crimes.has_value());
    if (!crimes || crimes->size() <= 0x1A) return;
    w.set_crime_table(&*crimes);
    w.set_planning_enabled(false);
    w.scheduler().set_speed_level(0);
    int hg = -1;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) hg = static_cast<int>(g);
    std::size_t rep = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && rep == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == hg)
            rep = i;
    EXPECT(hg >= 0 && rep != SIZE_MAX);
    if (rep == SIZE_MAX) return;
    w.telegram_feed().composed().clear();
    goc::core::TelegramRawEvent ev;
    ev.reporter_index1 = static_cast<std::uint32_t>(rep) + 1;
    ev.kind = goc::core::TelegramKind::OrderFailed;
    ev.order_kind = 0x1A;   // Kill person
    w.telegram_feed().push_raw(ev);
    ev.kind = goc::core::TelegramKind::OrderCompleted;
    ev.order_kind = 0x12;   // Extort business
    w.telegram_feed().push_raw(ev);
    w.advance(w.scheduler().tick_seconds());
    const std::string failed = (*crimes)[0x1A].crime + " order failed.";
    const std::string done = "I've completed the " + (*crimes)[0x12].crime + " order.";
    bool saw_failed = false, saw_done = false;
    for (const Telegram& t : w.telegram_feed().composed()) {
        saw_failed = saw_failed || t.message == failed;
        saw_done = saw_done || t.message == done;
    }
    std::printf("  crime strings: 0x1A '%s', 0x12 '%s'\n", (*crimes)[0x1A].crime.c_str(),
                (*crimes)[0x12].crime.c_str());
    EXPECT(saw_failed);
    EXPECT(saw_done);
}

namespace {
const goc::game::BizLine* gb_row(const std::vector<goc::game::BizLine>& b, const char* t) {
    for (const auto& l : b)
        if (l.text == t) return &l;
    return nullptr;
}
}  // namespace

// 0x6B1840's type 2 / 4 pages. Ours: the control line 0x6B4D60
// and its blank row, Float (the Office) or Profit / Loss, Value (0x527530), Security, then with
// the Market row Produced / Dispatched ((v + 99) / 100 for a still; a press's Dispatched v / 100),
// Cost / Time while the works state is set; the bankrupt ender after the control line. Known, not
// ours: the enders first, then "<gang> is in control of this place.".
GOC_TEST(gapbook_buildwin_type2_premises_pages_0x6B1840) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    goc::game::WorldQueries q(w, nullptr, nullptr);
    int hg = -1;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) hg = static_cast<int>(g);
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    goc::core::Cell* hq = nullptr;
    for (auto& c : cells)
        if (c.type == 2 && c.premises && c.premises->ill_type == 10 &&
            c.premises->owner_gang == hg && c.master_col == 0xFFFF)
            hq = &c;
    EXPECT(hq != nullptr);
    if (!hq) return;
    hq->vacant = false;
    hq->closed_weeks = 0;
    EXPECT(q.biz_ours(hq));
    goc::game::CellInfo info;
    info.type = 2;
    info.security_text = "None";
    auto body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    EXPECT(!body.empty());
    if (body.empty()) return;
    std::size_t ctl = body.size();
    for (std::size_t i = 0; i < body.size(); ++i)
        if (body[i].text == "You are in control of this place.") ctl = i;
    EXPECT(ctl + 1 < body.size() && body[ctl + 1].text.empty());
    const auto* fl = gb_row(body, "Float:");
    EXPECT(fl && fl->value == goc::game::format_money(w.gangs()[static_cast<std::size_t>(hg)].cash));
    EXPECT(gb_row(body, "Profit:") == nullptr);
    EXPECT(gb_row(body, "Market:") == nullptr);   // no Market row for the Office (+0x16C = 0)
    const auto* val = gb_row(body, "Value:");
    EXPECT(val && val->value == goc::game::format_money(w.economy()->quote_empty_land(hq->land_value)));
    EXPECT(gb_row(body, "Security:") != nullptr);
    // The same cell as a still of ours.
    goc::core::CellPremises& pr = *hq->premises;
    pr.ill_type = 8;
    pr.produced = 250;
    pr.dispatched = 150;
    pr.last_profit = -40;
    pr.status = 0;
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    const auto* loss = gb_row(body, "Loss:");
    EXPECT(loss && loss->value == "$40");
    EXPECT(gb_row(body, "Market:") != nullptr);
    const auto* prod = gb_row(body, "Produced:");
    const auto* disp = gb_row(body, "Dispatched:");
    EXPECT(prod && prod->value == "3");
    EXPECT(disp && disp->value == "2");
    EXPECT(gb_row(body, "Cost:") == nullptr);
    pr.ill_type = 2;   // a press: Dispatched v / 100
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    disp = gb_row(body, "Dispatched:");
    prod = gb_row(body, "Produced:");
    EXPECT(prod && prod->value == "3");
    EXPECT(disp && disp->value == "1");
    pr.status = 4;   // vt+0xC8 set: Cost (+0x70) / Time (+0x35)
    pr.pool = 500;
    pr.count = 3;
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    const auto* cost = gb_row(body, "Cost:");
    const auto* tm = gb_row(body, "Time:");
    EXPECT(cost && cost->value == goc::game::format_money(500));
    EXPECT(tm && tm->value == "3 weeks");
    hq->closed_weeks = 2;   // vt+0xB8: the bankrupt ender, after the control line
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    EXPECT(!body.empty() && body.back().text == "Business appears to be bankrupt.");
    EXPECT(gb_row(body, "You are in control of this place.") != nullptr);
    // Known, not ours: a rival's premises the player knows.
    int rival = -1;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (static_cast<int>(g) != hg && w.gangs()[g].active) rival = static_cast<int>(g);
    if (rival < 0) return;
    hq->closed_weeks = 0;
    pr.owner_gang = static_cast<std::int8_t>(rival);
    hq->runner_gang = static_cast<std::int8_t>(rival);
    hq->racket_gang = -1;
    hq->runner_entity = 0;
    hq->known_mask = 0;
    EXPECT(!q.biz_ours(hq));
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);   // unknown: the empty line
    EXPECT(body.size() == 1 && body[0].text == "This business is empty.");
    hq->known_mask = static_cast<std::uint8_t>(1u << static_cast<unsigned>(hg));
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    const std::string ctl_txt = w.gangs()[static_cast<std::size_t>(rival)].name + " is in control of this place.";
    EXPECT(!body.empty() && body[0].text == ctl_txt);
    EXPECT(gb_row(body, "Produced:") == nullptr);   // only the ours page prints the production
    hq->vacant = true;   // the enders come first on this page
    body = q.biz_body_lines(info, hq, nullptr, 216, nullptr);
    EXPECT(body.size() == 1 && body[0].text == "Business appears to be empty.");
}

// Over one played week every press / still's stock moves by exactly what
// its weekly step produced (+0x4C, 0x6EC640 / 0x6EC740) less what the flows took out (+0x74,
// 0x6EDC40 / 0x6EE1C0 / 0x6EE210, zeroed at the top of 0x41A1D0).
GOC_TEST(gapbook_premises_stock_moves_by_produced_less_dispatched) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    w.set_ticks_per_week(500);
    w.scheduler().set_speed_level(0);
    w.set_planning_enabled(false);
    // Scene1's premises are the gangs' offices: make the rivals' offices working stills.
    int hg = -1;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) hg = static_cast<int>(g);
    for (auto& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.premises || c.premises->owner_gang == hg || c.master_col != 0xFFFF) continue;
        c.premises->ill_type = 8;
        c.premises->status = 0;
        c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x100);
    }
    struct Snap { std::size_t i; int stock; };
    const auto take = [&] {
        std::vector<Snap> v;
        const auto& cells = w.grid()->cells();
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto& c = cells[i];
            if (!c.premises || (c.premises->ill_type != 2 && c.premises->ill_type != 8)) continue;
            v.push_back({i, c.premises->ill_type == 8 ? c.premises->liquor : c.premises->cfeit});
        }
        return v;
    };
    const double ts = w.scheduler().tick_seconds();
    std::vector<Snap> before = take();
    int budget = 4000;
    while (w.week() == 0 && budget-- > 0) {
        before = take();
        w.advance(ts);
    }
    EXPECT_EQ(w.week(), 1u);
    int producing = 0;
    for (const Snap& b : before) {
        const auto& c = w.grid()->cells()[b.i];
        if (!c.premises) continue;
        const int now = c.premises->ill_type == 8 ? c.premises->liquor : c.premises->cfeit;
        EXPECT_EQ(now - b.stock, c.premises->produced - static_cast<int>(c.premises->dispatched));
        if (c.premises->produced != 0) ++producing;
    }
    std::printf("  presses / stills %zu, producing %d\n", before.size(), producing);
    EXPECT(producing > 0);
}

// GOCS v208: the premises' produced / total / dispatched words ride the save.
GOC_TEST(gapbook_v208_premises_production_round_trip) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::size_t at = SIZE_MAX;
    for (std::size_t i = 0; i < cells.size() && at == SIZE_MAX; ++i)
        if (cells[i].premises) at = i;
    EXPECT(at != SIZE_MAX);
    if (at == SIZE_MAX) return;
    cells[at].premises->produced = -7;
    cells[at].premises->produced_total = 12345;
    cells[at].premises->dispatched = 321;
    const fs::path tmp = goctest::temp_fixture("goc_gapbook_v208");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp.string()));
    World w2;
    if (!gb_load(w2, "Scene1")) return;
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp.string()));
    if (!w2.grid()) return;
    const auto& c2 = w2.grid()->cells()[at];
    EXPECT(c2.premises.has_value());
    if (!c2.premises) return;
    EXPECT_EQ(c2.premises->produced, -7);
    EXPECT_EQ(c2.premises->produced_total, 12345u);
    EXPECT_EQ(static_cast<int>(c2.premises->dispatched), 321);
}

// 0x49B700 case 0xF -> 0x4D0010: an accepted targeted Recruit's target, alive,
// of class 0x1A..0x1F and employed, has his wage demand +0x9A raised by 50 at the report walk; a
// dead man, a free man and a non-gang class are left alone; the book empties. The rollover runs
// the walk (run_weekly_takings_reports), and the book rides the v208 save.
GOC_TEST(gapbook_recruit_wage_demand_plus_50_0x4D0010) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    auto& all = w.entities_mutable().all_mutable();
    std::vector<std::size_t> men;
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 28 && e.gang >= 0 && !e.no_employer && men.size() < 3) men.push_back(i);
        if (e.raw_tag == 16 && civ == SIZE_MAX) civ = i;
    }
    EXPECT(men.size() == 3 && civ != SIZE_MAX);
    if (men.size() < 3 || civ == SIZE_MAX) return;
    all[men[1]].alive = false;          // dead: no raise
    all[men[2]].no_employer = true;     // +0x74 null: no raise
    std::vector<std::uint16_t> before;
    for (std::size_t i : men) before.push_back(all[i].wage_demand);
    const std::uint16_t civ_before = all[civ].wage_demand;
    auto& book = w.debug_recruit_wage_reports();
    for (std::size_t i : men) book[0].push_back(static_cast<std::uint32_t>(i) + 1);
    book[1].push_back(static_cast<std::uint32_t>(civ) + 1);   // class 16: no raise
    // The book rides the save.
    const fs::path tmp = goctest::temp_fixture("goc_gapbook_rw");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp.string()));
    World w2;
    if (gb_load(w2, "Scene1") && goc::core::load_world_state(w2, "Scene1", tmp.string())) {
        EXPECT_EQ(w2.debug_recruit_wage_reports()[0].size(), 3u);
        EXPECT_EQ(w2.debug_recruit_wage_reports()[1].size(), 1u);
    }
    w.debug_settle_recruit_wage_reports();
    EXPECT_EQ(static_cast<int>(all[men[0]].wage_demand), before[0] + 50);
    EXPECT_EQ(all[men[1]].wage_demand, before[1]);
    EXPECT_EQ(all[men[2]].wage_demand, before[2]);
    EXPECT_EQ(all[civ].wage_demand, civ_before);
    for (const auto& b : book) EXPECT(b.empty());
}

// A confirm page (mode 2 / 3 / 5) is the question in the body's place in a
// 148-high client (0x6B1840, 0x405FCE(w, 148)); Yes / No are Buttons.spr frames 6 / 8 at
// client (10, 120) / (w - 64, 120) (0x6B05A0 / 0x5F9B10), and a press on Yes answers the page.
GOC_TEST(gapbook_biz_confirm_buttons_0x6B05A0) {
    rev3::BookRig r("gapbook_confirm");
    if (!r.load()) { std::printf("  (skipped: shell assets / Scene1)\n"); return; }
    if (!r.assets.msgbox_buttons || r.assets.msgbox_buttons->size() < 9 || !r.assets.econ) {
        std::printf("  (skipped: Buttons.spr)\n");
        return;
    }
    const goc::core::Cell* biz = nullptr;
    for (const auto& c : r.world.grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF && r.wq->biz_ours(&c)) { biz = &c; break; }
    EXPECT(biz != nullptr);
    if (!biz) return;
    std::vector<std::size_t> roster;
    goc::game::ui::BizPopupWindow pop(*r.ctx, *r.wq, r.cues,
                                      [](const goc::core::Entity&) {
                                          return static_cast<const goc::assets::Sprite*>(nullptr);
                                      },
                                      roster);
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    sel.active = true;
    sel.fc = biz->fine_col;
    sel.fr = biz->fine_row;
    auto info = goc::game::make_cell_info(*r.world.grid(), *r.assets.econ, sel.fc, sel.fr,
                                          r.world.economy());
    EXPECT(info.has_value());
    if (!info) return;
    sel.info = *info;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    pop.draw(fc);   // seeds the berth
    pop.state.mode = 2;
    pop.state.confirm_text = "Do you really want to shut down this business?";
    const goc::game::ui::BizLayout L = pop.layout_for(sel, biz);
    EXPECT(L.strip);
    EXPECT_EQ(L.ch, 148);
    const auto rows = pop.body_rows_for(sel, biz);
    EXPECT(!rows.empty() && rows[0].text.rfind("Do you really want", 0) == 0);
    int x = 0, y = 0, w = 0, h = 0;
    const int cx0 = static_cast<int>(pop.state.x) + 4, cy0 = static_cast<int>(pop.state.y) + 21;
    EXPECT(pop.confirm_btn_rect(0, cx0, cy0, 1, x, y, w, h));
    EXPECT_EQ(x, cx0 + 10);
    EXPECT_EQ(y, cy0 + 120);
    EXPECT_EQ(w, (*r.assets.msgbox_buttons)[6].w);
    int nx = 0, ny = 0, nw = 0, nh = 0;
    EXPECT(pop.confirm_btn_rect(1, cx0, cy0, 1, nx, ny, nw, nh));
    EXPECT_EQ(nx, cx0 + goc::game::ui::kBizW - 64);
    pop.draw(fc);
    EXPECT(pop.click(fc, static_cast<float>(nx + nw / 2), static_cast<float>(ny + nh / 2)));   // No
    EXPECT_EQ(pop.state.mode, 1);
    EXPECT(pop.state.confirm_text.empty());
}

// 0x7368C0 hands the window's vt+0x78 answer for the pressed zone to the help
// window. The reader (0x69BE50): 100 -> 89, 104 -> 540, a bar button with nothing to show
// (disabled, zone 11) -> 523, the title (402) -> 533.
GOC_TEST(gapbook_street_help_ids_0x69BE50_0x6B0FA0) {
    rev3::BookRig r("gapbook_help");
    if (!r.assets_ok) { std::printf("  (skipped: shell assets)\n"); return; }
    goc::game::ui::MsgReader reader{*r.ctx, r.cues};
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    reader.inbox.open = true;
    reader.layout(fc);
    reader.draw(fc);   // places the window
    reader.layout(fc);
    EXPECT(reader.inbox.x >= 0);
    const float ox = reader.inbox.x, oy = reader.inbox.y;
    const auto at = [&](int id) {
        const auto rc = goc::game::ui::reader_control_rect(id, 1, reader.inbox.body_h);
        return reader.help_id_at(fc, ox + static_cast<float>(rc.x + rc.w / 2),
                                 oy + static_cast<float>(rc.y + rc.h / 2));
    };
    EXPECT_EQ(at(100), 89);
    EXPECT_EQ(at(102), 91);
    EXPECT_EQ(at(104), 540);
    EXPECT_EQ(at(109), 545);
    EXPECT_EQ(at(408), 523);   // an empty inbox: the nav buttons are disabled (state 2)
    EXPECT_EQ(reader.help_id_at(fc, ox + 60.0f, oy + 8.0f), 533);   // the title bar
}

// 0x668350 keeps a razed building's five phrases per tile (key x << 16 | y);
// the news context 0x5954E0 asks 0x668A30 first; the Begin prune 0x6686C0 keeps only the records
// whose tile a crime event names; the list rides the v208 save.
GOC_TEST(gapbook_razed_names_0x668350_0x668A30_0x6686C0) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    const auto& cells = w.grid()->cells();
    std::size_t mi = SIZE_MAX;
    for (std::size_t i = 0; i < cells.size() && mi == SIZE_MAX; ++i)
        if (cells[i].type == 3 && cells[i].master_col == 0xFFFF) mi = i;
    EXPECT(mi != SIZE_MAX);
    if (mi == SIZE_MAX) return;
    const int fc = cells[mi].fine_col, fr = cells[mi].fine_row;
    std::string before[5];
    for (int f = 0; f < 5; ++f) before[f] = w.news_cell_name(fc, fr, f);
    w.debug_memo_razed_building(mi);
    const std::size_t n = w.debug_razed_text_count();
    EXPECT(n >= 1);
    w.debug_memo_razed_building(mi);   // a same-key record is replaced, not doubled
    EXPECT_EQ(w.debug_razed_text_count(), n);
    // The cell changes under the memo: the context line still names the razed building.
    auto& mc = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()[mi];
    mc.type = 1;
    for (int f = 0; f < 5; ++f)
        if (!before[f].empty()) EXPECT_EQ(w.news_context_line(fc, fr, f), before[f]);
    // The list rides the save.
    const fs::path tmp = goctest::temp_fixture("goc_gapbook_razed");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp.string()));
    World w2;
    if (gb_load(w2, "Scene1") && goc::core::load_world_state(w2, "Scene1", tmp.string()))
        EXPECT_EQ(w2.debug_razed_text_count(), n);
    // No crime event names the tile: the prune drops the records.
    bool named = false;
    for (const auto& c : w.justice().crimes())
        if (c.col / 5 == fc / 5 && c.row / 5 == fr / 5) named = true;
    w.debug_prune_razed_texts();
    if (!named) EXPECT_EQ(w.debug_razed_text_count(), 0u);
}

// The known business page has no "Protection: ... (level n)" row (no such
// string in 0x6B1840); a known, not-ours page opens with the enders or the control line.
GOC_TEST(gapbook_biz_page_rows_no_protection_line_0x6B1840) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    World w;
    if (!gb_load(w, "Scene1")) return;
    goc::game::WorldQueries q(w, nullptr, nullptr);
    int pages = 0;
    for (const auto& c : w.grid()->cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF || !q.biz_known(&c)) continue;
        goc::game::CellInfo info;
        info.is_business = true;
        info.type = c.type;
        info.security_text = "None";
        const auto body = q.biz_body_lines(info, &c, nullptr, 216);
        for (const auto& l : body) EXPECT(l.text.rfind("Protection:", 0) != 0);
        for (const auto& l : body)
            EXPECT(l.text != "This business is empty." && l.text != "This business is bankrupt.");
        ++pages;
        if (pages >= 20) break;
    }
    EXPECT(pages > 0);
}

// UNSETTLED 0x753110: setMode 0x414BA0 case 13 (the Save & Load page) closes every building
// window; set_pages raises the flag the frame driver spends on the popup.
GOC_TEST(gapbook_saveload_closes_building_windows_0x753110) {
    goc::game::ui::book::BookState st;
    goc::game::ui::book::BookConfirm confirm;
    EXPECT(!st.close_building_windows);
    goc::game::ui::book::set_pages(st, confirm, goc::game::ui::BookLeft::Gang,
                                   goc::game::ui::BookRight::Map);
    EXPECT(!st.close_building_windows);
    goc::game::ui::book::set_pages(st, confirm, goc::game::ui::BookLeft::SaveLoad,
                                   goc::game::ui::BookRight::SaveLoad);
    EXPECT(st.close_building_windows);
}

// 0x4D2060 (round 4): an Intimidate with no target reports the keepers of its
// area that are left: & 6 (refused / resisted) listed with +0x28 bit 7 clear and code 11, & 0x10
// (intimidated) skipped, any other listed with bit 7 set; code 2 for a list without a resister,
// 1 for no list. x outer, y inner; one entry per shop. 0x439B30 prints line 2 for a bit-7 keeper.
GOC_TEST(gapbook_intimidate_report_lists_area_keepers_0x4D2060) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    using goc::core::OrderArea;
    using goc::core::OrderKind;
    World w;
    if (!gb_load(w, "Scene1")) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    std::vector<std::size_t> shops;
    for (std::size_t i = 0; i < cells.size() && shops.size() < 3; ++i) {
        const auto& c = cells[i];
        if (c.type == 3 && c.master_col == 0xFFFF && c.occupied && c.runner_gang < 0 &&
            !c.premises)
            shops.push_back(i);
    }
    EXPECT_EQ(shops.size(), 3u);
    if (shops.size() < 3) return;
    // shops are in row-major order; 0x4D2060 walks column-major, so sort by (col, row).
    std::sort(shops.begin(), shops.end(), [&](std::size_t a, std::size_t b) {
        return cells[a].fine_col != cells[b].fine_col ? cells[a].fine_col < cells[b].fine_col
                                                      : cells[a].fine_row < cells[b].fine_row;
    });
    auto& resisted = cells[shops[0]];
    auto& cowed = cells[shops[1]];
    auto& left = cells[shops[2]];
    resisted.order_flags = static_cast<std::uint16_t>((resisted.order_flags & ~0x16u) | 4u);
    cowed.order_flags = static_cast<std::uint16_t>((cowed.order_flags & ~0x16u) | 0x10u);
    left.order_flags = static_cast<std::uint16_t>(left.order_flags & ~0x16u);
    OrderArea a;
    a.resize(static_cast<std::uint16_t>(w.grid()->fine_width()),
             static_cast<std::uint16_t>(w.grid()->fine_height()));
    for (const std::size_t i : shops) a.set(cells[i].fine_col, cells[i].fine_row);
    std::vector<std::pair<std::uint16_t, std::uint16_t>> list;
    std::vector<std::uint8_t> late;
    auto& ol = w.orders();
    EXPECT_EQ(ol.intimidate_report_cells(a, list, late), goc::core::kResultLaughed);
    EXPECT_EQ(list.size(), 2u);
    EXPECT_EQ(late.size(), 2u);
    if (list.size() == 2 && late.size() == 2) {
        EXPECT(list[0] == std::make_pair(resisted.fine_col, resisted.fine_row));
        EXPECT_EQ(late[0], 0u);
        EXPECT(list[1] == std::make_pair(left.fine_col, left.fine_row));
        EXPECT_EQ(late[1], 1u);
    }
    resisted.order_flags = static_cast<std::uint16_t>(resisted.order_flags & ~0x16u);
    EXPECT_EQ(ol.intimidate_report_cells(a, list, late), goc::core::kResultOutOfTime);
    EXPECT_EQ(list.size(), 2u);
    resisted.order_flags |= 0x10;
    left.order_flags |= 0x10;
    EXPECT_EQ(ol.intimidate_report_cells(a, list, late), goc::core::kResultCompleted);
    EXPECT(list.empty());
    // The filed node: 0x4C7DE0 case 0x13 replaces the generic code with 0x4D2060's.
    resisted.order_flags = static_cast<std::uint16_t>((resisted.order_flags & ~0x16u) | 2u);
    left.order_flags = static_cast<std::uint16_t>(left.order_flags & ~0x16u);
    std::size_t rep = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && rep == SIZE_MAX; ++i)
        if (all[i].alive && all[i].gang >= 0 && all[i].gang <= 3) rep = i;
    EXPECT(rep != SIZE_MAX);
    if (rep == SIZE_MAX) return;
    ol.log_order_result(rep, all[rep], OrderKind::IntimidatePerson, resisted.fine_col,
                        resisted.fine_row, goc::core::kResultCompleted, {}, 0, &a, 0);
    const goc::core::OrderResult& n = ol.result_log().back();
    EXPECT_EQ(n.code, goc::core::kResultLaughed);
    EXPECT_EQ(n.list_cells.size(), 2u);
    EXPECT_EQ(n.list_late.size(), 2u);
    std::vector<std::string> lines(13);
    for (int i = 0; i < 13; ++i) lines[static_cast<std::size_t>(i)] = "L" + std::to_string(i);
    lines[11] = "%s laughed";
    const auto nobody = [](std::uint32_t) { return std::string(); };
    const auto keeper = [](std::uint16_t, std::uint16_t) { return std::string("Al Smith"); };
    EXPECT_EQ(goc::core::format_order_result(n, lines, nobody, 0, keeper),
              std::string("Al Smith laughed"));
    EXPECT_EQ(goc::core::format_order_result(n, lines, nobody, 1, keeper), std::string("L2"));
    const auto gone = [](std::uint16_t, std::uint16_t) { return std::string(); };
    EXPECT_EQ(goc::core::format_order_result(n, lines, nobody, 1, gone),
              std::string("A DEAD MAN laughed"));
    // A second order reverses the live marks of both keepers. The first
    // node still has its own result code and list order (0x439B30 L86).
    const auto first = ol.result_log().size() - 1;
    resisted.order_flags = static_cast<std::uint16_t>(resisted.order_flags & ~0x16u);
    left.order_flags |= 4;
    ol.log_order_result(rep, all[rep], OrderKind::IntimidatePerson, left.fine_col,
                        left.fine_row, goc::core::kResultCompleted, {}, 0, &a, 0);
    const auto& old = ol.result_log()[first];
    EXPECT_EQ(goc::core::format_order_result(old, lines, nobody, 0, keeper), std::string("L2"));
    EXPECT_EQ(goc::core::format_order_result(old, lines, nobody, 1, keeper),
              std::string("Al Smith laughed"));
    // A person-target Intimidate keeps the generic code.
    ol.log_order_result(rep, all[rep], OrderKind::IntimidatePerson, 0xFFFF, 0xFFFF,
                        goc::core::kResultCompleted, {}, 1, nullptr, 0);
    EXPECT_EQ(ol.result_log().back().code, goc::core::kResultCompleted);
    EXPECT(ol.result_log().back().list_cells.empty());
    // The bits ride the save (GOCS v225).
    const std::size_t ni = first;   // the refreshed earlier node
    const fs::path tmp = goctest::temp_fixture("goc_gapbook_intim");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp.string()));
    World w2;
    if (gb_load(w2, "Scene1") && goc::core::load_world_state(w2, "Scene1", tmp.string())) {
        EXPECT(w2.orders().result_log().size() > ni);
        if (w2.orders().result_log().size() > ni) {
            const auto& n2 = w2.orders().result_log()[ni];
            EXPECT_EQ(n2.list_late.size(), 2u);
            if (n2.list_late.size() == 2) {
                EXPECT_EQ(n2.list_late[0], 1u);
                EXPECT_EQ(n2.list_late[1], 0u);
            }
        }
    }
}

// 0x756FA0: the Rooftop's cursor - deny while the book's verb is pending, no
// pointer over the client while the street-footprint tool is armed, else the base 0x735F80's.
GOC_TEST(gapbook_rooftop_cursor_0x756FA0) {
    using goc::game::ui::rooftop_cursor_0x756FA0;
    EXPECT_EQ(rooftop_cursor_0x756FA0(true, true, 9, 10), 9);
    EXPECT_EQ(rooftop_cursor_0x756FA0(false, true, 9, 10), -1);
    EXPECT_EQ(rooftop_cursor_0x756FA0(false, true, 402, 11), 11);   // the title keeps its arrows
    EXPECT_EQ(rooftop_cursor_0x756FA0(false, false, 9, 10), 10);
}
