// Telegram generation-side mutes + the 12 message builders
// (sim lane follow-on). Pins:
//   1. the twelve verbatim builder strings + the record type bytes
//      (0x480360..0x481860 corpus, type = record byte +1 = 0..11), the
//      From "rank \"nick\" surname" slot and the Location slot;
//   2. the gates in build order: human-inbox (SP: one inbox), the
//      generation mutes (+146..149 colour row for member reports, +150
//      police / +151 FBI for the raid pair; mute = NOTHING built), the
//      same-week insert dedup (0x481E20 class);
//   3. the order-report family lifecycle through the real OrderSystem
//      watch (Priority bookings only, real holds keep their own Waiting notice);
//   4. the seen-rival producer (0x5A3C90 event-9 model: cell entry onto a
//      human-run site, stealth-gated by a pure hash — no RNG draw).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::Telegram;
using goc::core::TelegramKind;
using goc::core::TelegramRawEvent;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// First live member of `gang` with one of the given tags (entity index).
std::size_t find_member(const goc::core::World& w, int gang,
                        bool want_human_side) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.custody)
            continue;
        if (e.raw_tag != 28 && e.raw_tag != 29) continue;
        if (want_human_side ? e.gang == gang : (e.gang >= 0 && e.gang != gang))
            return i;
    }
    return SIZE_MAX;
}

std::vector<Telegram> drain(goc::core::World& w) {
    std::vector<Telegram> out = w.telegram_feed().composed();
    w.telegram_feed().composed().clear();
    return out;
}

int count_msg(const std::vector<Telegram>& v, const std::string& msg) {
    int n = 0;
    for (const Telegram& t : v)
        if (t.message == msg) ++n;
    return n;
}

}  // namespace

// --- 1+2: verbatim strings, type bytes, From/Location, the three gates. ---
GOC_TEST(telegram_builders_verbatim_and_gates) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    const std::size_t m = find_member(*w, static_cast<int>(hg), true);
    const std::size_t rival = find_member(*w, static_cast<int>(hg), false);
    EXPECT(m != SIZE_MAX);
    EXPECT(rival != SIZE_MAX);
    if (m == SIZE_MAX || rival == SIZE_MAX) return;

    // Flush any boot-state order reports (authored walks etc.).
    w->debug_run_ticks(2);
    drain(*w);

    const auto push = [&](TelegramKind k, std::uint32_t rep1,
                          std::uint8_t ok = 0, std::int8_t seen = -1,
                          int cc = -1, int cr = -1) {
        TelegramRawEvent ev;
        ev.kind = k;
        ev.reporter_index1 = rep1;
        ev.order_kind = ok;
        ev.seen_gang = seen;
        if (cc >= 0) ev.cell_c = static_cast<std::uint16_t>(cc);
        if (cr >= 0) ev.cell_r = static_cast<std::uint16_t>(cr);
        w->telegram_feed().push_raw(ev);
    };
    const auto m1 = static_cast<std::uint32_t>(m) + 1;

    // The member-report family, verbatim (retail types 0/1/2/3/6).
    push(TelegramKind::UnderAttack, m1);
    push(TelegramKind::Dead, m1);
    push(TelegramKind::Fight, m1);
    push(TelegramKind::Kidnapped, m1);
    push(TelegramKind::Arrested, m1);
    w->debug_run_ticks(1);
    {
        const auto got = drain(*w);
        EXPECT_EQ(count_msg(got, "I'm under attack!"), 1);
        EXPECT_EQ(count_msg(got, "DEAD!"), 1);
        EXPECT_EQ(count_msg(got, "There's a fight going on!"), 1);
        EXPECT_EQ(count_msg(got, "I've been kidnapped!"), 1);
        EXPECT_EQ(count_msg(got, "I've been arrested!"), 1);
        for (const Telegram& t : got) {
            if (t.message == "I'm under attack!") {
                EXPECT_EQ(static_cast<int>(t.type), 0);
                // 0x480360: From = `Forename "Nick" Surname`, without his rank.
                EXPECT_EQ(t.from, goc::core::person_signature(w->names(), w->entities().all()[m]));
                EXPECT(!t.location.empty());
                std::printf("  from '%s' location '%s'\n", t.from.c_str(),
                            t.location.c_str());
            }
            if (t.message == "DEAD!") EXPECT_EQ(static_cast<int>(t.type), 1);
            if (t.message == "I've been arrested!")
                EXPECT_EQ(static_cast<int>(t.type), 6);
        }
    }

    // The order-report strings substitute order_name (types 8-11).
    const auto kGoTo = static_cast<std::uint8_t>(OrderKind::GoTo);
    push(TelegramKind::OrderFailed, m1, kGoTo);
    push(TelegramKind::OrderWaiting, m1, kGoTo);
    push(TelegramKind::OrderStarting, m1, kGoTo);
    push(TelegramKind::OrderCompleted, m1, kGoTo);
    w->debug_run_ticks(1);
    {
        const std::string verb = goc::core::order_name(OrderKind::GoTo);
        const auto got = drain(*w);
        EXPECT_EQ(count_msg(got, verb + " order failed."), 1);
        EXPECT_EQ(count_msg(got, "I'm waiting to do the " + verb + " order."),
                  1);
        EXPECT_EQ(
            count_msg(got, "I'm about to start the " + verb + " order."), 1);
        EXPECT_EQ(count_msg(got, "I've completed the " + verb + " order."), 1);
    }

    // Seen-rival substitutes the seen gang's display name (type 7).
    const int seen_gang = static_cast<int>(hg) == 0 ? 1 : 0;
    push(TelegramKind::SeenRival, 0, 0, static_cast<std::int8_t>(seen_gang),
         10, 10);
    w->debug_run_ticks(1);
    {
        const auto got = drain(*w);
        const std::string expect_msg =
            "I've just seen " +
            w->gangs()[static_cast<std::size_t>(seen_gang)].name +
            " moving round here!";
        EXPECT_EQ(count_msg(got, expect_msg), 1);
        for (const Telegram& t : got)
            if (t.message == expect_msg)
                EXPECT_EQ(static_cast<int>(t.type), 7);
    }
    // (0x481000 @0x48115A): with the seen PERSON known, the name
    // rides its own line in the gang's ink: `\n\x02<ink>"Nick" Surname\n
    // \x02\x01` (ink = byte_7AF9FC[colour slot]).
    {
        std::size_t seen_e = SIZE_MAX;
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size() && seen_e == SIZE_MAX; ++i)
            if (all[i].gang == seen_gang) seen_e = i;
        if (seen_e != SIZE_MAX) {
            TelegramRawEvent ev;
            ev.kind = TelegramKind::SeenRival;
            ev.seen_gang = static_cast<std::int8_t>(seen_gang);
            ev.seen_index1 = static_cast<std::uint32_t>(seen_e) + 1;
            ev.cell_c = 30;
            ev.cell_r = 30;
            w->telegram_feed().push_raw(ev);
            w->debug_run_ticks(1);
            const auto got = drain(*w);
            static constexpr unsigned char kInk[4] = {188, 8, 227, 209};
            const int slot =
                w->gangs()[static_cast<std::size_t>(seen_gang)].colour_index;
            int n = 0;
            for (const Telegram& t : got) {
                if (t.message.rfind("I've just seen \n\x02", 0) != 0) continue;
                ++n;
                EXPECT_EQ(static_cast<unsigned char>(t.message[17]),
                          kInk[slot >= 0 && slot <= 3 ? slot : 0]);
                const std::size_t tail = t.message.find("\n\x02\x01", 18);
                EXPECT(tail != std::string::npos &&
                       t.message.substr(tail + 3) == " moving round here!");
                // 0x481000 @0x48112E: `Forename "Nick" Surname`, as he would sign.
                const std::string him = goc::core::person_signature(w->names(), all[seen_e]);
                EXPECT(!him.empty() && t.message.substr(18, him.size()) == him);
            }
            EXPECT_EQ(n, 1);
        }
    }

    // GATE 1 — human inbox: a rival-gang reporter builds nothing.
    push(TelegramKind::UnderAttack, static_cast<std::uint32_t>(rival) + 1);
    w->debug_run_ticks(1);
    EXPECT_EQ(count_msg(drain(*w), "I'm under attack!"), 0);

    // GATE 2 — generation mutes. Colour row mutes the member reports...
    const int colour = w->gangs()[hg].colour_index;
    EXPECT(colour >= 0 && colour <= 3);
    w->telegram_feed().gen_mute()[static_cast<std::size_t>(colour)] = true;
    push(TelegramKind::Fight, m1);
    w->debug_run_ticks(1);
    EXPECT_EQ(count_msg(drain(*w), "There's a fight going on!"), 0);
    w->telegram_feed().gen_mute()[static_cast<std::size_t>(colour)] = false;
    // ...the raid pair rides the fixed slots +150/+151 instead.
    push(TelegramKind::PoliceRaid, 0, 0, -1, 12, 12);
    push(TelegramKind::FbiRaid, 0, 0, -1, 12, 12);
    w->debug_run_ticks(1);
    {
        const auto got = drain(*w);
        EXPECT_EQ(count_msg(got, "The police are raiding my site!"), 1);
        EXPECT_EQ(count_msg(got, "The F.B.I. are raiding my site!"), 1);
        for (const Telegram& t : got) {
            if (t.message == "The police are raiding my site!")
                EXPECT_EQ(static_cast<int>(t.type), 4);
            if (t.message == "The F.B.I. are raiding my site!")
                EXPECT_EQ(static_cast<int>(t.type), 5);
        }
    }
    w->telegram_feed().gen_mute()[4] = true;
    w->telegram_feed().gen_mute()[5] = true;
    push(TelegramKind::PoliceRaid, 0, 0, -1, 17, 12);
    push(TelegramKind::FbiRaid, 0, 0, -1, 17, 12);
    w->debug_run_ticks(1);
    {
        const auto got = drain(*w);
        EXPECT_EQ(count_msg(got, "The police are raiding my site!"), 0);
        EXPECT_EQ(count_msg(got, "The F.B.I. are raiding my site!"), 0);
    }
    w->telegram_feed().gen_mute()[4] = false;
    w->telegram_feed().gen_mute()[5] = false;

    // GATE 3 — the 0x481E20 insert. Re-pin: it dedupes ONLY types
    // 0/2/7 against the live category list (this used to pin a same-week
    // exact-key drop of EVERY kind): a repeated Kidnapped (type 3) from the
    // same member always builds...
    push(TelegramKind::Kidnapped, m1);
    push(TelegramKind::Kidnapped, m1);
    w->debug_run_ticks(1);
    EXPECT_EQ(count_msg(drain(*w), "I've been kidnapped!"), 2);
    // ...while his identical under-attack report from the same spot (the
    // earlier record still live, < 1000 px) is dropped.
    push(TelegramKind::UnderAttack, m1);
    w->debug_run_ticks(1);
    EXPECT_EQ(count_msg(drain(*w), "I'm under attack!"), 0);
    const std::size_t m2 = [&] {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (i == m) continue;
            const auto& e = all[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                !e.custody && (e.raw_tag == 28 || e.raw_tag == 29) &&
                e.gang == static_cast<int>(hg))
                return i;
        }
        return SIZE_MAX;
    }();
    if (m2 != SIZE_MAX) {
        push(TelegramKind::Kidnapped, static_cast<std::uint32_t>(m2) + 1);
        w->debug_run_ticks(1);
        EXPECT_EQ(count_msg(drain(*w), "I've been kidnapped!"), 1);
    }
}

// --- the 0x481C20 -> 0x481E20 insert against the live lists. ---
// Only types 0 (identical text), 2 (any fight) and 7 (any seen-rival — the
// compared 4th line is empty in every 0x481000 record) dedupe; a match under
// 1000 px (0x60ACF0: 96 px/cell + sub offsets) drops the NEW record, a
// farther one is deleted and its serial passes on; each category holds 10.
GOC_TEST(telegram_insert_dedup_types_0_2_7_spatial_flow7) {
    using goc::core::Telegram;
    using goc::core::TelegramFeed;
    const auto mk = [](std::uint8_t type, int c, int r, const char* from,
                       const char* msg, int sx = 0) {
        Telegram t;
        t.type = type;
        t.pos_c = c;
        t.pos_r = r;
        t.sub_x = sx;
        t.from = from;
        t.location = "Corner of Main";
        t.message = msg;
        return t;
    };
    {   // type 0: identical text near -> dropped, far -> replaces
        TelegramFeed feed;
        Telegram a = mk(0, 10, 10, "A", "I'm under attack!");
        EXPECT(feed.insert(a));
        Telegram b = mk(0, 15, 10, "A", "I'm under attack!");   // 480 px
        EXPECT(!feed.insert(b));
        Telegram c = mk(0, 30, 10, "A", "I'm under attack!");   // 1920 px
        EXPECT(feed.insert(c));
        EXPECT_EQ(c.serial, a.serial);                   // +20 inherited
        EXPECT_EQ(feed.retired().size(), 1u);
        EXPECT_EQ(feed.retired()[0], a.id);
        EXPECT_EQ(feed.live()[0].size(), 1u);
        Telegram d = mk(0, 30, 11, "B", "I'm under attack!");   // other text
        EXPECT(feed.insert(d));
        // The 1000 px edge counts sub-pixels: 960 + 39 = 999 is near ...
        Telegram e = mk(0, 40, 11, "B", "I'm under attack!", 39);
        EXPECT(!feed.insert(e));
        // ... and 960 + 40 = 1000 is far (retail `< 1000`).
        Telegram f = mk(0, 40, 11, "B", "I'm under attack!", 40);
        EXPECT(feed.insert(f));
    }
    {   // type 2: ANY fight near -> dropped; type 7: ANY seen-rival near
        TelegramFeed feed;
        Telegram f1 = mk(2, 50, 50, "X", "There's a fight going on!");
        Telegram f2 = mk(2, 52, 50, "Z", "There's a fight going on!");
        EXPECT(feed.insert(f1));
        EXPECT(!feed.insert(f2));
        Telegram s1 = mk(7, 5, 5, "", "I've just seen A moving round here!");
        Telegram s2 = mk(7, 6, 5, "", "I've just seen B moving round here!");
        EXPECT(feed.insert(s1));
        EXPECT(!feed.insert(s2));
    }
    {   // never-dedupe types: identical + same spot builds twice
        static constexpr std::uint8_t kNever[] = {1, 3, 4, 5, 6, 8, 9, 10, 11};
        for (const std::uint8_t t : kNever) {
            TelegramFeed feed;
            Telegram x = mk(t, 7, 7, "A", "same");
            Telegram y = mk(t, 7, 7, "A", "same");
            EXPECT(feed.insert(x));
            EXPECT(feed.insert(y));
        }
    }
    {   // 10 per category: the 11th police report evicts the oldest
        TelegramFeed feed;
        std::uint32_t first = 0;
        for (int i = 0; i < 11; ++i) {
            Telegram t = mk(8, i, 0, "A", "Move order failed.");
            EXPECT(feed.insert(t));
            if (i == 0) first = t.id;
        }
        EXPECT_EQ(feed.live()[2].size(), 10u);
        EXPECT_EQ(feed.retired().size(), 1u);
        if (!feed.retired().empty()) EXPECT_EQ(feed.retired()[0], first);
        // A reader deletion empties the slot: the duplicate rule forgets it.
        TelegramFeed f2;
        Telegram a = mk(0, 1, 1, "A", "I'm under attack!");
        EXPECT(f2.insert(a));
        f2.erase(a.id);
        Telegram b = mk(0, 1, 1, "A", "I'm under attack!");
        EXPECT(f2.insert(b));
    }
}

GOC_TEST(parity17_priority_completion_matches_the_order_phase_table) {
    // First qualifying phase of each untargeted order, by the 44 entries
    // at 0x5685B4. 32 is unreachable in the five-bit phase field.
    constexpr int at[] = {
        2, 2, 2, 32, 32, 32, 4, 4, 3, 2, 32, 32, 4, 32, 32, 5,
        32, 4, 4, 3, 32, 4, 32, 32, 32, 3, 32, 3, 3, 32, 32, 3,
        32, 32, 32, 32, 3, 32, 32, 32, 32, 2, 32, 32
    };
    Order o;
    o.flags = goc::core::kOrderReport | goc::core::kOrderAggressive;
    for (int i = 0; i < 44; ++i) {
        o.kind = static_cast<OrderKind>(i);
        for (int p = 0; p < 32; ++p) {
            o.set_phase(static_cast<std::uint8_t>(p));
            EXPECT_EQ(o.priority_complete(), p >= at[i]);
        }
    }
    o.kind = OrderKind::Kidnap;
    o.target_index1 = 1;
    o.set_phase(6);
    EXPECT(!o.priority_complete());
    o.set_phase(7);
    EXPECT(o.priority_complete());
    o.kind = OrderKind::BombBusiness;
    o.flags |= goc::core::kOrderAreaSmall;
    o.set_phase(3);
    EXPECT(!o.priority_complete());
    o.set_phase(4);
    EXPECT(o.priority_complete());
}

// --- 3: the order-report lifecycle through the real OrderSystem watch. ---
GOC_TEST(telegram_order_reports_lifecycle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    const std::size_t m = find_member(*w, static_cast<int>(hg), true);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    EXPECT(goctest::link_test_man(*w, m));

    w->debug_run_ticks(2);
    drain(*w);
    w->orders().clear(m);
    w->debug_run_ticks(1);
    drain(*w);

    // #1 GoTo with no destination (completes at dispatch), #2 queued
    // behind it (AdjustProtection — the other instant executor).
    Order o1;
    o1.kind = OrderKind::GoTo;
    o1.dest_col = 0xFFFF;
    o1.dest_row = 0xFFFF;
    Order o2;
    o2.kind = OrderKind::AdjustProtection;
    const auto chain = [&](std::uint32_t flags, int starts, int ends) {
        o1.flags = o2.flags = flags;
        o1.set_phase(2);
        w->orders().assign(m, o1);
        w->orders().assign(m, o2);
        w->debug_run_ticks(4);
        const auto got = drain(*w);
        const std::string go = goc::core::order_name(o1.kind);
        const std::string adj = goc::core::order_name(o2.kind);
        EXPECT_EQ(count_msg(got, "I'm waiting to do the " + adj + " order."), 0);
        EXPECT_EQ(count_msg(got, "I'm about to start the " + go + " order."), starts);
        EXPECT_EQ(count_msg(got, "I've completed the " + go + " order."), ends);
        EXPECT_EQ(count_msg(got, "I'm about to start the " + adj + " order."), starts);
        // 0x5683C7: Adjust Protection never qualifies for a completion message.
        EXPECT_EQ(count_msg(got, "I've completed the " + adj + " order."), 0);
        EXPECT_EQ(count_msg(got, go + " order failed."), 0);
    };
    constexpr auto priority = goc::core::kOrderReport | goc::core::kOrderAggressive;
    chain(0, 0, 0);
    chain(goc::core::kOrderReport, 0, 0);
    chain(goc::core::kOrderAggressive, 0, 0);
    chain(priority, 1, 1);
    chain(priority | goc::core::kOrderCopy80, 0, 0);
    chain(priority | goc::core::kOrderAutoIssued, 0, 0);

    // Auto-issued hosts stay silent (retail reactions ride the goal
    // stack — no new order, no report).
    Order oa;
    oa.kind = OrderKind::GoTo;
    oa.dest_col = 0xFFFF;
    oa.dest_row = 0xFFFF;
    oa.flags = goc::core::kOrderAutoIssued;
    w->orders().assign(m, oa);
    w->debug_run_ticks(2);
    {
        const auto got = drain(*w);
        const std::string goto_v = goc::core::order_name(OrderKind::GoTo);
        EXPECT_EQ(count_msg(got,
                            "I'm about to start the " + goto_v + " order."),
                  0);
        EXPECT_EQ(count_msg(got, "I've completed the " + goto_v + " order."),
                  0);
    }
}

// --- 4: the seen-rival producer (cell entry onto a human-run site). ---
GOC_TEST(telegram_seen_rival_site_scan) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    const std::size_t rival = find_member(*w, static_cast<int>(hg), false);
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;

    // Mint a human-run site: claim a business master cell's racket for the
    // human gang (the extort-flip write pattern).
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    EXPECT(grid != nullptr);
    if (!grid) return;
    // The keeper lives on an OCCUPIED type-3/9 master (0x5A3C90's
    // GetType gate; the vt+0xA8 occupier receives the broadcast).
    goc::core::Cell* site = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || !c.occupied) continue;
        if (c.type != 3 && c.type != 9) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        site = &c;
        break;
    }
    EXPECT(site != nullptr);
    if (!site) return;
    site->racket_gang = static_cast<std::int8_t>(hg);

    w->debug_run_ticks(2);
    drain(*w);

    // Teleport three rival members onto the site cell with stealth 0 (the
    // retail gate `(rand & 255) > stealth` spots them near-certainly; the
    // pure-hash roll is deterministic per (id, cell, week)).
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    int placed = 0;
    std::vector<std::size_t> staged;
    for (std::size_t i = 0; i < all.size() && placed < 3; ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.custody)
            continue;
        if (e.gang < 0 || e.gang == static_cast<int>(hg)) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        EXPECT(goctest::link_test_man(*w, i));
        e.fine_col = static_cast<std::uint16_t>(site->fine_col);
        e.fine_row = static_cast<std::uint16_t>(site->fine_row);
        e.stealth = 0;
        ++placed;
        staged.push_back(i);
    }
    EXPECT(placed > 0);
    // 0x6F22D0 @0x6F2559-@0x6F2597: the cell-change broadcast is the man's own MOVE STEP changing his cell
    // inside his update, not a position write (round 11, the per-actor update): each man is sent to a street
    // cell beside the site, so his first step crosses a cell within radius 1 of the keeper.
    {
        int nc = -1, nr = -1;
        for (int d = 1; d <= 3 && nc < 0; ++d)
            for (int dy = -d; dy <= d && nc < 0; ++dy)
                for (int dx = -d; dx <= d && nc < 0; ++dx) {
                    const int c = static_cast<int>(site->fine_col) + dx, r = static_cast<int>(site->fine_row) + dy;
                    if (c >= 0 && r >= 0 && w->movement().walkable(c, r)) { nc = c; nr = r; }
                }
        EXPECT(nc >= 0);
        for (const std::size_t i : staged) {
            w->movement().ensure_agent(i);
            (void)w->movement().order_goto(i, nc, nr);
        }
    }
    // The entry broadcast only fills the keeper's mailbox; the
    // keeper's 64-heavy-tick boundary (128 ticks) delivers it.
    w->debug_run_ticks(132);
    {
        const auto got = drain(*w);
        int sightings = 0;
        for (const Telegram& t : got)
            if (t.message.rfind("I've just seen ", 0) == 0 &&
                t.message.find(" moving round here!") != std::string::npos) {
                ++sightings;
                EXPECT_EQ(static_cast<int>(t.type), 7);
                // 0x481000: signed by whoever keeps the shop, not by a name made up for the street outside.
                EXPECT_EQ(t.from, w->owner_at(site->fine_col, site->fine_row).name);
                std::printf("  sighting: '%s' from '%s' at '%s'\n",
                            t.message.c_str(), t.from.c_str(),
                            t.location.c_str());
            }
        EXPECT(sightings >= 1);   // dedup keys the site cell: one per week
    }

    // A human member standing on the same site is NOT a sighting.
    const std::size_t own = find_member(*w, static_cast<int>(hg), true);
    if (own != SIZE_MAX) {
        EXPECT(goctest::link_test_man(*w, own));
        all[own].fine_col = static_cast<std::uint16_t>(site->fine_col);
        all[own].fine_row = static_cast<std::uint16_t>(site->fine_row);
        all[own].stealth = 0;
        w->debug_run_ticks(132);
        for (const Telegram& t : drain(*w))
            EXPECT(t.message.find(
                       w->gangs()[hg].name + " moving round here!") ==
                   std::string::npos);
    }
}

// The protected-site sighting gate is a BYTE roll — (rand & 255) >
// stealth (0x5A3C90 @0x5A3CDB..0x5A3CFD; the 0x1C4 in ecx is a call-site
// tag the LCG ignores). A 255-stealth rival can never be seen (the old
// `% 452` spotted ~43% of them: rolls 256..451); stealth 0 almost always.
GOC_TEST(telegram_seen_rival_gate_is_a_byte_ai9) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    EXPECT(grid != nullptr);
    if (!grid) return;
    // The keeper lives on an OCCUPIED type-3/9 master (0x5A3C90's
    // GetType gate; the vt+0xA8 occupier receives the broadcast).
    goc::core::Cell* site = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || !c.occupied) continue;
        if (c.type != 3 && c.type != 9) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        site = &c;
        break;
    }
    EXPECT(site != nullptr);
    if (!site) return;
    site->racket_gang = static_cast<std::int8_t>(hg);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // Every rival made man maxes his stealth (nobody can be seen anywhere);
    // twelve of them walk onto the site.
    std::vector<std::size_t> movers;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.custody)
            continue;
        if (e.gang < 0 || e.gang == static_cast<int>(hg)) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        e.stealth = 255;
        if (movers.size() < 12) movers.push_back(i);
    }
    EXPECT(movers.size() >= 3);
    w->debug_run_ticks(2);
    drain(*w);
    const auto sightings = [&]() {
        int n = 0;
        for (const Telegram& t : drain(*w))
            if (t.message.rfind("I've just seen ", 0) == 0) ++n;
        return n;
    };
    for (std::size_t i : movers) {
        all[i].fine_col = static_cast<std::uint16_t>(site->fine_col);
        all[i].fine_row = static_cast<std::uint16_t>(site->fine_row);
    }
    w->debug_run_ticks(132);   // A 64-heavy-tick delivery
    EXPECT_EQ(sightings(), 0);
    // Step them off (still unseeable), then back on at stealth 0: an entry
    // the byte roll sees (the per-site weekly dedup is still unused).
    for (std::size_t i : movers)
        all[i].fine_col = static_cast<std::uint16_t>(site->fine_col + 1);
    w->debug_run_ticks(2);
    EXPECT_EQ(sightings(), 0);
    for (std::size_t i : movers) {
        all[i].fine_col = static_cast<std::uint16_t>(site->fine_col);
        all[i].stealth = 0;
    }
    // Round 13 (keeper phase = the keeper's own +0x44 byte): the entry broadcast fires only when a man's own move
    // step changes his cell (0x6F22D0 @0x6F2559-@0x6F2597), and the men teleported here moved by their orders'
    // luck, which the keepers' new phases (and the new list order) shuffled. The retail rule under test is the
    // gate, so each man's tail reports the move (vt+0x88 code 9) and the keeper's next look (<= 64 passes) sees it.
    auto& gangs_mut = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    for (std::size_t i : movers)
        w->witnesses().gangster_tail(i, true, const_cast<goc::core::EntityStore&>(w->entities()), *grid, gangs_mut);
    w->debug_run_ticks(132);
    EXPECT(sightings() >= 1);
}

// In a match each player gets the messages of his own men and places, and no others.
GOC_TEST(mp15_03_each_player_reads_his_own_telegrams) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int first = static_cast<int>(human_gang(*w));
    const std::size_t mine = find_member(*w, first, true), his = find_member(*w, first, false);
    EXPECT(mine != SIZE_MAX && his != SIZE_MAX);
    if (mine == SIZE_MAX || his == SIZE_MAX) return;
    const int other = w->entities().all()[his].gang;
    EXPECT(w->set_human_gangs(static_cast<std::uint8_t>((1u << first) | (1u << other))));
    const auto read_as = [&](int gang) {
        w->set_local_gang(gang);
        w->debug_run_ticks(1);
        drain(*w);
        TelegramRawEvent ev;
        ev.kind = TelegramKind::Dead;
        ev.reporter_index1 = static_cast<std::uint32_t>(mine) + 1;
        w->telegram_feed().push_raw(ev);
        ev.kind = TelegramKind::Kidnapped;
        ev.reporter_index1 = static_cast<std::uint32_t>(his) + 1;
        w->telegram_feed().push_raw(ev);
        w->debug_run_ticks(1);
        const auto got = drain(*w);
        return std::pair{count_msg(got, "DEAD!"), count_msg(got, "I've been kidnapped!")};
    };
    EXPECT((read_as(first) == std::pair{1, 0}));
    EXPECT((read_as(other) == std::pair{0, 1}));
}
