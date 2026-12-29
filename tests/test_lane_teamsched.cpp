// Lane TEAMSCHED (1.4, 2026-12-08), first part - the order
// flag word (retail +0x0C is one dword: 0x20 / 0x40 / 0x80 / 0x8000 are carried) and the
// handback gates of 0x4C5D70 / 0x4DBF10 / 0x4E0AB0 (W51L066).
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "core/entity/entity.h"
#include "core/sim/command_tabs.h"
#include "core/rng/rng.h"
#include "core/sim/pool_pick.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/scenario/section15.h"
#include "game/command_log.h"
#include "game/sim_commands.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

std::optional<std::vector<goc::data::Section>> ts_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// A Scene1 gang man under a class-31 team record (box_head_of != himself): the 0x495770 team.
std::uint32_t ts_team_man(const World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 0 || e.raw_tag != 29) continue;
        const std::uint32_t h1 = goc::core::box_head_of(all, i1);
        if (h1 != 0 && h1 != i1) return i1;
    }
    return 0;
}

Order ts_collect(std::uint32_t flags) {
    Order o;
    o.kind = OrderKind::CollectProtection;
    o.flags = flags;
    return o;
}

}  // namespace

// Retail's flag word is a dword (0x4CB870 tests 0x1 / 0x20 / 0x80 / 0x100 /
// 0x8000 on one +0x0C), so the recode's Order::flags is 32 bits wide and carries retail 0x80,
// 0x40 and 0x8000 above the recode's own marks (bits 6 / 7 / 15 stay kOrderFbiDetail /
// kOrderAutoIssued / kOrderPoliceSquad). The phase field (bits 10-14) leaves them alone.
GOC_TEST(teamsched_070_flag_word_holds_the_retail_bits) {
    Order o;
    o.flags = goc::core::kOrderReport | goc::core::kOrderCopy80 | goc::core::kOrderReleased40 |
              goc::core::kOrderHandedBack;
    o.set_phase(31);
    o.set_phase(3);
    EXPECT_EQ(o.phase(), 3);
    EXPECT((o.flags & goc::core::kOrderCopy80) != 0);
    EXPECT((o.flags & goc::core::kOrderReleased40) != 0);
    EXPECT((o.flags & goc::core::kOrderHandedBack) != 0);
    o.flags |= goc::core::kOrderDone;
    EXPECT((o.flags & goc::core::kOrderHandedBack) != 0);
    // 0x4C5D70: 0x20 && (!0x80 || 0x8000).
    using goc::core::handback_at_order_end;
    EXPECT(!handback_at_order_end(0));
    EXPECT(handback_at_order_end(goc::core::kOrderReport));
    EXPECT(!handback_at_order_end(goc::core::kOrderReport | goc::core::kOrderCopy80));
    EXPECT(handback_at_order_end(goc::core::kOrderReport | goc::core::kOrderCopy80 |
                                 goc::core::kOrderHandedBack));
    EXPECT(!handback_at_order_end(goc::core::kOrderCopy80 | goc::core::kOrderHandedBack));
    // The recode's own marks are not retail 0x80 / 0x8000.
    EXPECT(handback_at_order_end(goc::core::kOrderReport | goc::core::kOrderAutoIssued |
                                 goc::core::kOrderPoliceSquad));
}

// 0x4C5D70 (@0x4C5E74-@0x4C5E83): the order's end runs 0x402040 -> 0x495770 only for a
// schedule order (0x20) that is not a street copy (0x80) unless 0x4CB870 handed it back first
// (0x8000), and only with a team (+0xC0). A street Collect's till stays on the runner.
GOC_TEST(teamsched_070_order_end_handback_needs_the_schedule_bit) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    World w;
    EXPECT(w.load(*secs));
    const std::uint32_t m1 = ts_team_man(w);
    EXPECT(m1 != 0);
    if (m1 == 0) return;
    auto& all = w.entities_mutable().all_mutable();
    const std::uint32_t h1 = goc::core::box_head_of(all, m1);
    auto& orders = w.orders();
    const auto run = [&](std::uint32_t flags) {
        all[m1 - 1].till = 500;
        all[h1 - 1].team_box = 0;
        orders.order_end_handback(m1 - 1, ts_collect(flags));
        return all[h1 - 1].team_box;
    };
    using namespace goc::core;
    EXPECT_EQ(run(0), 0);
    EXPECT_EQ(all[m1 - 1].till, 500);
    EXPECT_EQ(run(kOrderReport), 500);
    EXPECT_EQ(all[m1 - 1].till, 0);
    EXPECT_EQ(run(kOrderReport | kOrderCopy80), 0);
    EXPECT_EQ(run(kOrderReport | kOrderCopy80 | kOrderHandedBack), 500);
    EXPECT_EQ(run(kOrderCopy80 | kOrderHandedBack), 0);
    // The Buy / Donate record (0x4C5D70 -> 0x495770 onto +0xC0's +0x258 book): same gate.
    Order buy;
    buy.kind = OrderKind::BuyPremises;
    buy.set_phase(4);
    const std::size_t n0 = orders.buy_book().size();
    EXPECT(!orders.book_at_order_end(m1, buy, "buy"));
    buy.flags = kOrderReport | kOrderCopy80;
    EXPECT(!orders.book_at_order_end(m1, buy, "buy"));
    EXPECT_EQ(orders.buy_book().size(), n0);
    buy.flags = kOrderReport;
    EXPECT(orders.book_at_order_end(m1, buy, "buy"));
    EXPECT_EQ(orders.buy_book().size(), n0 + 1);
}

// 0x4DBF10 (Cancel Order): a schedule order (0x20) hands back with a team whatever its
// 0x80 / 0x8000 (no copy test on this site), then L80 sets 0x40 before the order is freed.
GOC_TEST(teamsched_070_cancel_hands_back_a_schedule_order) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    World w;
    EXPECT(w.load(*secs));
    const std::uint32_t m1 = ts_team_man(w);
    EXPECT(m1 != 0);
    if (m1 == 0) return;
    auto& all = w.entities_mutable().all_mutable();
    const std::uint32_t h1 = goc::core::box_head_of(all, m1);
    auto& orders = w.orders();
    const auto run = [&](std::uint32_t flags) {
        all[m1 - 1].till = 300;
        all[h1 - 1].team_box = 0;
        orders.clear(m1 - 1);
        orders.assign(m1 - 1, ts_collect(flags));
        EXPECT(orders.cancel_current(m1 - 1));
        return all[h1 - 1].team_box;
    };
    using namespace goc::core;
    EXPECT_EQ(run(0), 0);
    EXPECT_EQ(all[m1 - 1].till, 300);
    EXPECT_EQ(run(kOrderReport), 300);
    EXPECT_EQ(run(kOrderReport | kOrderCopy80), 300);
    EXPECT_EQ(all[m1 - 1].till, 0);
}

// 0x4E0AB0 (the return to base): the handback needs only !0x80 and a team; no 0x20 test.
GOC_TEST(teamsched_070_return_to_base_ignores_the_schedule_bit) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    World w;
    EXPECT(w.load(*secs));
    const std::uint32_t m1 = ts_team_man(w);
    EXPECT(m1 != 0);
    if (m1 == 0) return;
    auto& all = w.entities_mutable().all_mutable();
    const std::uint32_t h1 = goc::core::box_head_of(all, m1);
    auto& orders = w.orders();
    const auto run = [&](std::uint32_t flags) {
        goc::core::DefaultRng rng(7);
        all[m1 - 1].till = 200;
        all[h1 - 1].team_box = 0;
        orders.clear(m1 - 1);
        orders.assign(m1 - 1, ts_collect(flags));
        orders.return_to_base(m1 - 1, w.movement(), w.entities_mutable(), rng);
        return all[h1 - 1].team_box;
    };
    using namespace goc::core;
    EXPECT_EQ(run(0), 200);
    EXPECT_EQ(run(kOrderCopy80), 0);
    EXPECT_EQ(all[m1 - 1].till, 200);
    EXPECT_EQ(run(kOrderReport | kOrderCopy80 | kOrderHandedBack), 0);
}

// GOCS v219: the order record's flag word is saved as 32 bits, so 0x80 / 0x40 / 0x8000 survive.
GOC_TEST(teamsched_gocs219_order_flags_round_trip) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    World w;
    EXPECT(w.load(*secs));
    const std::uint32_t m1 = ts_team_man(w);
    EXPECT(m1 != 0);
    if (m1 == 0) return;
    using namespace goc::core;
    const std::uint32_t f = kOrderReport | kOrderCopy80 | kOrderReleased40 | kOrderHandedBack;
    w.orders().clear(m1 - 1);
    w.orders().assign(m1 - 1, ts_collect(f));
    w.orders().assign(m1 - 1, ts_collect(kOrderReport | kOrderHandedBack));
    const fs::path p = goctest::temp_fixture("goc_teamsched_gocs219");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World w2;
    EXPECT(w2.load(*secs));
    EXPECT(load_world_state(w2, "Scene1", p.string()));
    const OrderQueue* q = w2.orders().queue(m1 - 1);
    EXPECT(q && q->current());
    if (q && q->current()) {
        EXPECT_EQ(q->current()->flags & 0xFFFF0000u, f & 0xFFFF0000u);
        EXPECT_EQ(q->pending_count(), 1u);
        if (q->pending_count() == 1)
            EXPECT((q->pending().front().flags & kOrderHandedBack) != 0);
    }
    std::error_code ec;
    fs::remove(p, ec);
    EXPECT_EQ(goc::core::current_save_version(), 308u);   // w51left v233; civilians r3 v234; cards r2 v236; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
}

// ---- Round 2, the live team schedule ---------------------------------------------
namespace {

// Up to `n` Scene1 gang-0 hoods of one class-31 team record (their box head), queues cleared.
std::vector<std::uint32_t> ts_team_men(World& w, std::uint32_t& team1, std::size_t n) {
    const auto& all = w.entities().all();
    team1 = 0;
    std::vector<std::uint32_t> men;
    for (std::size_t i = 0; i < all.size() && men.empty(); ++i) {
        const Entity& e = all[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 0 || e.raw_tag != 29 ||
            !e.on_map())
            continue;
        const std::uint32_t h1 = goc::core::box_head_of(all, i1);
        if (h1 == 0 || h1 == i1) continue;
        team1 = h1;
        men.push_back(i1);
    }
    // Scene1's gang-0 team holds one hood at load: other hoods (any gang's) are put on it.
    for (std::size_t i = 0; i < all.size() && !men.empty() && men.size() < n; ++i) {
        const Entity& e = all[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 && e.on_map() &&
            i1 != men.front())
            men.push_back(i1);
    }
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    for (const std::uint32_t m1 : men) {
        mall[m1 - 1].gang = 0;
        mall[m1 - 1].crew_leader_index1 = team1;
        mall[m1 - 1].raw_tag = 29;
        mall[m1 - 1].type_index = 29;
    }
    std::printf("  team #%u, %zu men\n", team1 - 1, men.size());
    for (const std::uint32_t m1 : men) w.orders().clear(m1 - 1);
    return men;
}

goc::core::TeamRecord ts_record(OrderKind k, int crew, std::uint16_t serial, int col, int row) {
    goc::core::TeamRecord r;
    r.c.order.kind = k;
    r.c.order.crew = static_cast<std::uint8_t>(crew);
    r.c.order.serial = serial;
    r.c.order.dest_col = static_cast<std::uint16_t>(col);
    r.c.order.dest_row = static_cast<std::uint16_t>(row);
    return r;
}

constexpr std::uint32_t kTsWaitGoTo =
    goc::core::kOrderReport | goc::core::kOrderCopy80 | goc::core::kOrderHandedBack;

}  // namespace

// (0x496310 / 0x495770): a crew-3 record is handed only when its three rows hold it as
// their current record in one state. Row 0 has a crew-1 record first: rows 1-2 get the waiting
// GoTo (kind 0, 0x20 | 0x80 | 0x8000, fL690-fL760) to the record's start point and go to state
// 1; row 0's record end clears its slot and opens the row (fL110-fL145), and row 0 then waits
// too; each waiting GoTo's end puts its rows to state 2 (fL172-fL187); with all three rows in
// state 2 the record goes to the group's head with the other two as his seats (fL569-fL626).
GOC_TEST(teamsched_064_crew3_record_waits_for_its_rows) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(3);
    for (std::size_t r = 0; r < 3; ++r) t.rows[r].man1 = men[r];
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 1, 4101, 40, 40));
    t.recs.push_back(ts_record(OrderKind::ExtortBusiness, 3, 4102, 60, 52));
    t.rows[0].slot[0] = 1;
    for (std::size_t r = 0; r < 3; ++r) t.rows[r].slot[1] = 2;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    std::vector<CapturedOrder> out;
    w.team_handout(ts, out);
    EXPECT_EQ(out.size(), 3u);
    if (out.size() != 3) return;
    EXPECT_EQ(out[0].unit_index1, men[0]);
    EXPECT(out[0].order.kind == OrderKind::CollectProtection);
    EXPECT(out[1].order.kind == OrderKind::GoTo);
    EXPECT_EQ(out[1].order.flags & kTsWaitGoTo, kTsWaitGoTo);
    EXPECT_EQ(out[1].order.dest_col, 60);
    EXPECT_EQ(out[1].order.dest_row, 52);
    EXPECT(is_squad_seat(out[2]));
    EXPECT_EQ(static_cast<int>(ts.rows[0].state), static_cast<int>(kRowHanded));
    EXPECT_EQ(static_cast<int>(ts.rows[1].state), static_cast<int>(kRowWaiting));
    EXPECT_EQ(static_cast<int>(ts.rows[2].state), static_cast<int>(kRowWaiting));
    EXPECT(ts.recs[0].handed && !ts.recs[1].handed);
    // The waiting men walk their GoTo (the release); the Collect man is busy on his record.
    w.orders().assign(men[0] - 1, out[0].order);
    w.orders().assign(men[1] - 1, out[1].order);
    w.orders().assign(men[2] - 1, out[1].order);
    // Row 0's Collect ends (0x4C5D70 -> 0x495770, a record: 0x80 clear).
    Order done = booked_order(ts.recs[0].c.order);
    w.team_handback(men[0] - 1, done);
    EXPECT_EQ(ts.rows[0].slot[0], 0);
    EXPECT_EQ(ts.rows[0].slot[1], 2);
    EXPECT_EQ(static_cast<int>(ts.rows[0].state), static_cast<int>(kRowOpen));
    EXPECT(ts.recs[0].done && ts.want_handout);
    out.clear();
    w.team_handout(ts, out);
    EXPECT_EQ(out.size(), 1u);
    if (out.size() == 1) {
        EXPECT_EQ(out[0].unit_index1, men[0]);
        EXPECT(out[0].order.kind == OrderKind::GoTo);
    }
    EXPECT_EQ(static_cast<int>(ts.rows[0].state), static_cast<int>(kRowWaiting));
    w.orders().assign(men[0] - 1, out[0].order);   // he walks it
    // The waiting GoTos come back (0x4CB870's done arm -> 0x495770 with 0x80, 0x40 clear).
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = kTsWaitGoTo;
    for (const std::uint32_t m1 : men) w.team_handback(m1 - 1, go);
    for (std::size_t r = 0; r < 3; ++r)
        EXPECT_EQ(static_cast<int>(ts.rows[r].state), static_cast<int>(kRowGathered));
    out.clear();
    w.team_handout(ts, out);
    EXPECT_EQ(out.size(), 3u);
    if (out.size() == 3) {
        EXPECT(out[0].order.kind == OrderKind::ExtortBusiness);
        EXPECT_EQ(static_cast<int>(out[0].order.crew), 3);
        EXPECT((out[0].order.flags & kOrderReport) != 0);
        EXPECT(is_squad_seat(out[1]) && is_squad_seat(out[2]));
    }
    for (std::size_t r = 0; r < 3; ++r)
        EXPECT_EQ(static_cast<int>(ts.rows[r].state), static_cast<int>(kRowHanded));
    EXPECT(ts.recs[1].handed);
}

// 0x495770 fL185-fL187 - a waiting GoTo that comes back with 0x40 (Cancel, 0x4DBF10
// L80) opens its rows (state 0) instead of gathering them (2); an order with no 0x20 hands
// nothing back; a squad copy (the recode's kOrderAutoIssued clone, run goals-only in retail)
// neither.
GOC_TEST(teamsched_064_handback_gates) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(1);
    t.rows[0].man1 = men[0];
    t.rows[0].state = kRowWaiting;
    t.recs.push_back(ts_record(OrderKind::ExtortBusiness, 2, 4201, 60, 52));
    t.rows[0].slot[0] = 1;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = kTsWaitGoTo & ~kOrderReport;   // no 0x20
    w.team_handback(men[0] - 1, go);
    EXPECT_EQ(static_cast<int>(ts.rows[0].state), static_cast<int>(kRowWaiting));
    EXPECT(!ts.want_handout);
    go.flags = kTsWaitGoTo | kOrderAutoIssued;   // a squad copy
    w.team_handback(men[0] - 1, go);
    EXPECT(!ts.want_handout);
    go.flags = kTsWaitGoTo | kOrderReleased40;
    w.team_handback(men[0] - 1, go);
    EXPECT_EQ(static_cast<int>(ts.rows[0].state), static_cast<int>(kRowOpen));
    EXPECT_EQ(ts.rows[0].slot[0], 1);   // a GoTo clears no record slot
    EXPECT(ts.want_handout && !ts.recs[0].done);
}

// 0x4C3DD0's orderless arm (fL205-fL209, @0x4C4D33) - a class-28 row man with no order
// who stands off the cell 0x6E1350 returns sets his team's +0x179, and the team tick 0x496DF0
//hands his row's record; on that cell nothing is handed.
GOC_TEST(teamsched_064_orderless_row_head_off_base_pokes_the_team) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    Entity& m = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[men[0] - 1];
    m.raw_tag = 28;
    m.type_index = 28;
    int bc = -1, br = -1;
    EXPECT(w.orders().gang_base_of(m, bc, br));
    if (bc < 0) return;
    m.fine_col = static_cast<std::uint16_t>(bc);
    m.fine_row = static_cast<std::uint16_t>(br);
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(1);
    t.rows[0].man1 = men[0];
    t.rows[0].state = kRowHanded;
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 1, 4301, 60, 52));
    t.rows[0].slot[0] = 1;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    w.pump_team_schedules();
    const OrderQueue* q = w.orders().queue(men[0] - 1);
    EXPECT(!q || !q->has_current());
    m.fine_col = static_cast<std::uint16_t>(bc + 3);
    w.pump_team_schedules();
    q = w.orders().queue(men[0] - 1);
    EXPECT(q && q->has_current());
    if (q && q->current()) {
        EXPECT(q->current()->kind == OrderKind::CollectProtection);
        EXPECT((q->current()->flags & kOrderReport) != 0);
    }
    EXPECT(w.team_schedules().front().recs[0].handed);
}

// The waiting GoTo's end (0x4CB870: the done bit with 0x20 | 0x80 | 0x8000)
// hands back (his row -> 2) and the order becomes a Guard (kind 0x1E, phase 0, 0x8000 kept).
GOC_TEST(teamsched_064_waiting_goto_ends_as_a_guard) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    // The first tick runs the weekly: 0x6D6860 commits every team, the orderless ones too
    // (0x48FF60 replaces the gang's row tables), so the table below is staged after it.
    w.advance(0.03);
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    Entity& m = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[men[0] - 1];
    m.raw_tag = 28;
    m.type_index = 28;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(1);
    t.rows[0].man1 = men[0];
    t.rows[0].state = kRowWaiting;
    t.recs.push_back(ts_record(OrderKind::ExtortBusiness, 2, 4401, 60, 52));
    t.rows[0].slot[0] = 1;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = kTsWaitGoTo;
    go.dest_col = m.fine_col;   // he stands on it: the walk is over at once
    go.dest_row = m.fine_row;
    w.orders().assign(men[0] - 1, go);
    bool guard = false;
    for (int i = 0; i < 400 && !guard; ++i) {
        w.advance(0.03);
        const OrderQueue* q = w.orders().queue(men[0] - 1);
        guard = q && q->current() && q->current()->kind == OrderKind::GuardPosition;
    }
    EXPECT(guard);
    const OrderQueue* q = w.orders().queue(men[0] - 1);
    if (q && q->current()) {
        EXPECT((q->current()->flags & kOrderHandedBack) != 0);
        EXPECT((q->current()->flags & kOrderDone) == 0);
    }
    EXPECT_EQ(static_cast<int>(w.team_schedules().front().rows[0].state),
              static_cast<int>(kRowGathered));
}

// GOCS v237: the team row tables round-trip (rows, slots, states, records, +0x179).
GOC_TEST(teamsched_gocs228_team_table_round_trip) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.want_handout = true;
    t.rows.resize(2);
    t.rows[0].man1 = men[0];
    t.rows[1].man1 = men[1];
    t.rows[1].state = kRowGathered;
    t.recs.push_back(ts_record(OrderKind::ExtortBusiness, 2, 4501, 60, 52));
    t.recs[0].c.order.flags = kOrderReport | kOrderHandedBack;
    t.recs[0].c.order.area.resize(10, 10);
    t.recs[0].c.order.area.set(3, 4);
    t.recs[0].handed = true;
    t.rows[0].slot[5] = 1;
    t.rows[1].slot[5] = 1;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    const fs::path p = goctest::temp_fixture("goc_teamsched_gocs237");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World w2;
    EXPECT(w2.load(*secs));
    EXPECT(load_world_state(w2, "Scene1", p.string()));
    EXPECT_EQ(w2.team_schedules().size(), 1u);
    if (w2.team_schedules().size() == 1) {
        const TeamSchedule& b = w2.team_schedules().front();
        EXPECT_EQ(b.head1, team1);
        EXPECT(b.want_handout);
        EXPECT_EQ(b.rows.size(), 2u);
        EXPECT_EQ(b.recs.size(), 1u);
        if (b.rows.size() == 2 && b.recs.size() == 1) {
            EXPECT_EQ(b.rows[1].man1, men[1]);
            EXPECT_EQ(static_cast<int>(b.rows[1].state), static_cast<int>(kRowGathered));
            EXPECT_EQ(b.rows[0].slot[5], 1);
            EXPECT_EQ(b.recs[0].c.order.serial, 4501);
            EXPECT_EQ(b.recs[0].c.order.flags, kOrderReport | kOrderHandedBack);
            EXPECT(b.recs[0].c.order.area.test(3, 4));
            EXPECT(b.recs[0].handed && !b.recs[0].done);
        }
    }
    std::error_code ec;
    fs::remove(p, ec);
    EXPECT_EQ(goc::core::current_save_version(), 308u);   // gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
}

// ---- Round 3, the team cars (0x49C530 deal, 0x496310 car pass, 0x495C00 copy) -----
namespace {

// `n` gang vehicles of gang 0 put on the team record's +0x220 list in order (car_seq 1..n).
std::vector<std::uint32_t> ts_team_cars(World& w, std::uint32_t team1, std::size_t n) {
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::vector<std::uint32_t> cars;
    for (std::size_t i = 0; i < mall.size() && cars.size() < n; ++i) {
        Entity& e = mall[i];
        if (e.kind != EntityKind::Vehicle || !e.alive || (e.raw_tag != 12 && e.raw_tag != 13))
            continue;
        e.gang = 0;
        e.car_holder1 = team1;
        e.car_seq = static_cast<std::uint32_t>(cars.size()) + 1;
        cars.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    for (Entity& e : mall)   // nothing else on his list
        if (e.kind == EntityKind::Vehicle && e.car_holder1 == team1 &&
            std::find(cars.begin(), cars.end(),
                      static_cast<std::uint32_t>(&e - mall.data()) + 1) == cars.end())
            e.car_holder1 = 0;
    return cars;
}

}  // namespace

// 0x49C530 deals the team record's +0x220 cars by the rows' slot-0 record: a crew-2
// record over rows 0-1 takes car 1 for both, row 2's own record car 2, row 3 (slot 0 empty, its
// record at slot 3) none; the team record, no row's man, takes car 3 (L111). Then 0x496310's car
// pass keeps them per group and 0x495C00 stores each group head's row car in his +0x154.
GOC_TEST(teamsched_483_commit_deals_one_car_per_slot0_group) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 4);
    EXPECT_EQ(men.size(), 4u);
    const auto cars = ts_team_cars(w, team1, 3);
    EXPECT_EQ(cars.size(), 3u);
    if (men.size() != 4 || cars.size() != 3) return;
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    mall[team1 - 1].car_slot1 = 0;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(4);
    for (std::size_t r = 0; r < 4; ++r) t.rows[r].man1 = men[r];
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 2, 4801, 40, 40));
    t.recs.back().rows = 2;
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 1, 4802, 44, 40));
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 1, 4803, 48, 40));
    t.rows[0].slot[0] = 1;
    t.rows[1].slot[0] = 1;
    t.rows[2].slot[0] = 2;
    t.rows[3].slot[3] = 3;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    w.deal_team_cars(ts);
    EXPECT_EQ(ts.rows[0].car1, cars[0]);
    EXPECT_EQ(ts.rows[1].car1, cars[0]);
    EXPECT_EQ(ts.rows[2].car1, cars[1]);
    EXPECT_EQ(ts.rows[3].car1, 0u);
    EXPECT_EQ(mall[team1 - 1].car_slot1, cars[2]);
    std::vector<CapturedOrder> out;
    w.team_handout(ts, out);
    EXPECT_EQ(ts.rows[0].car1, cars[0]);
    EXPECT_EQ(ts.rows[1].car1, cars[0]);
    EXPECT_EQ(ts.rows[2].car1, cars[1]);
    EXPECT_EQ(ts.rows[3].car1, 0u);
    int heads = 0;
    for (const CapturedOrder& c : out) {
        if (is_squad_seat(c)) continue;
        ++heads;
        const std::uint32_t want = c.order.serial == 4801   ? cars[0]
                                   : c.order.serial == 4802 ? cars[1]
                                                            : 0u;
        EXPECT_EQ(mall[c.unit_index1 - 1].car_slot1, want);
    }
    EXPECT_EQ(heads, 3);
    // With the team record a row's man (the latch v19) he takes no leftover car.
    mall[team1 - 1].car_slot1 = 0;
    TeamSchedule t2;
    t2.gang = 0;
    t2.head1 = team1;
    t2.rows.resize(1);
    t2.rows[0].man1 = team1;
    t2.recs.push_back(ts_record(OrderKind::CollectProtection, 1, 4804, 40, 40));
    t2.rows[0].slot[0] = 1;
    w.deal_team_cars(t2);
    EXPECT_EQ(t2.rows[0].car1, cars[0]);
    EXPECT_EQ(mall[team1 - 1].car_slot1, 0u);
}

// 0x496310 fL211-fL327 - adjacent groups that hold the same car: rows X, X, Y all on
// car c. X keeps c (v2), Y's first row opens a group whose car equals v2, so Block := 1 and its
// car := 0; the last group is not flushed, so Y's row keeps 0 and Y's head is stored 0.
GOC_TEST(teamsched_483_handout_pass_dedupes_adjacent_groups) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 3);
    const auto cars = ts_team_cars(w, team1, 1);
    EXPECT_EQ(men.size(), 3u);
    EXPECT_EQ(cars.size(), 1u);
    if (men.size() != 3 || cars.size() != 1) return;
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(3);
    for (std::size_t r = 0; r < 3; ++r) {
        t.rows[r].man1 = men[r];
        t.rows[r].car1 = cars[0];
    }
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 2, 4811, 40, 40));
    t.recs.back().rows = 2;
    t.recs.push_back(ts_record(OrderKind::CollectProtection, 1, 4812, 44, 40));
    t.rows[0].slot[0] = 1;
    t.rows[1].slot[0] = 1;
    t.rows[2].slot[0] = 2;
    mall[men[2] - 1].car_slot1 = cars[0];   // overwritten with the row's 0 by 0x495C00
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    std::vector<CapturedOrder> out;
    w.team_handout(ts, out);
    EXPECT_EQ(ts.rows[0].car1, cars[0]);
    EXPECT_EQ(ts.rows[1].car1, cars[0]);
    EXPECT_EQ(ts.rows[2].car1, 0u);
    for (const CapturedOrder& c : out) {
        if (is_squad_seat(c)) continue;
        EXPECT_EQ(mall[c.unit_index1 - 1].car_slot1, c.order.serial == 4811 ? cars[0] : 0u);
    }
}

// GOCS v249: the car slots and the rows' cars round-trip.
GOC_TEST(teamsched_gocs240_car_slots_round_trip) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    const auto cars = ts_team_cars(w, team1, 2);
    if (men.size() != 2 || cars.size() != 2) return;
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    mall[men[0] - 1].car_slot1 = cars[1];
    mall[team1 - 1].car_slot1 = cars[0];
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(2);
    t.rows[0].man1 = men[0];
    t.rows[1].man1 = men[1];
    t.rows[1].car1 = cars[1];
    t.recs.push_back(ts_record(OrderKind::ExtortBusiness, 1, 4821, 60, 52));
    t.rows[1].slot[0] = 1;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    const fs::path p = goctest::temp_fixture("goc_teamsched_gocs240");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World r;
    EXPECT(r.load(*secs));
    EXPECT(load_world_state(r, "Scene1", p.string()));
    EXPECT_EQ(r.entities().all()[men[0] - 1].car_slot1, cars[1]);
    EXPECT_EQ(r.entities().all()[team1 - 1].car_slot1, cars[0]);
    EXPECT_EQ(r.entities().all()[men[1] - 1].car_slot1, 0u);
    EXPECT_EQ(r.team_schedules().size(), 1u);
    if (!r.team_schedules().empty()) {
        EXPECT_EQ(r.team_schedules().front().rows[0].car1, 0u);
        EXPECT_EQ(r.team_schedules().front().rows[1].car1, cars[1]);
    }
    std::error_code ec;
    fs::remove(p, ec);
    EXPECT_EQ(goc::core::current_save_version(), 308u);   // simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
}

// W51L474 item 1's score arm, with the draw fixed (lane teamsched r3, the merge-81 red's rule):
// 0x49B540 keeps the first man whose average exceeds `best`, which starts at -1 (strict >); a
// draw at the bottom of the spread (noise = -spread / 2) leaves every average below 0 for men
// of intelligence 0 and masked skills 0, so it returns null; the top of the spread picks the
// first of them.
namespace {
struct TsFixedRng final : goc::core::IRng {
    std::uint32_t v = 0;
    std::uint32_t next_u32() override { return v; }
    void seed(std::uint32_t) override {}
};
}  // namespace

GOC_TEST(teamsched_w51l474_pool_pick_returns_null_when_no_average_reaches_zero) {
    using namespace goc::core;
    std::vector<Entity> all(4);
    for (Entity& e : all) {
        e.kind = EntityKind::Person;
        e.alive = true;
        e.gang = 0;
        e.intelligence = 0;
        e.set_hood_skills({0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    }
    Entity& team = all[0];
    team.attitude_hostility[0] = 255;   // spread (255 - 0) / 16 + 32 / 4 + 128 / 16 = 31
    team.attitude_fear[0] = 0;
    const std::vector<std::uint32_t> pool{2, 3, 4};
    TsFixedRng lo;
    lo.v = 0;    // noise = 0 - 15
    for (int tier = 0; tier < 3; ++tier) EXPECT_EQ(pool_pick_position(team, tier, pool, all, lo), -1);
    TsFixedRng hi;
    hi.v = 30;   // noise = 30 - 15
    for (int tier = 0; tier < 3; ++tier) EXPECT_EQ(pool_pick_position(team, tier, pool, all, hi), 0);
    TsFixedRng mid;
    mid.v = 14;  // noise = -1: averages -k / (k + 1) truncate to 0 > -1, so the first man
    for (int tier = 0; tier < 3; ++tier) EXPECT_EQ(pool_pick_position(team, tier, pool, all, mid), 0);
}

// ---- Round 4: P3, the meeting cadence ----------------------------------------------

// 0x663EF0 L547: a meeting's update runs when ((its +0x20 byte) + (city+0x504 >> 1)) & 0xF == 0.
// Id 5 fires at phase 11 and 27 (city+0x504 22 / 23 and 54 / 55), not at 12; only the id's low
// byte counts.
GOC_TEST(teamsched_069_update_phase_follows_id_and_city_tick) {
    using goc::core::MeetingSystem;
    EXPECT(MeetingSystem::update_due(5, 11));
    EXPECT(!MeetingSystem::update_due(5, 12));
    EXPECT(MeetingSystem::update_due(5, 27));
    EXPECT(MeetingSystem::update_due(0x105, 11));
    int fires = 0;
    for (int p = 0; p < 256; ++p) fires += MeetingSystem::update_due(9, static_cast<std::uint8_t>(p)) ? 1 : 0;
    EXPECT_EQ(fires, 16);
}

// P3: the rollover's World_cleanup_week 0x663A00 deletes every +0x2A8 meeting
// with its captured orders, whatever its list A holds.
GOC_TEST(teamsched_069_rollover_purge_deletes_every_meeting) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    all[men[1] - 1].fine_col = static_cast<std::uint16_t>(all[men[0] - 1].fine_col + 30);
    CapturedOrder c;
    c.unit_index1 = men[0];
    c.order.kind = OrderKind::CollectProtection;
    c.order.crew = 1;
    DefaultRng rng(7);
    const std::size_t before = w.meetings().meetings().size();
    const std::uint32_t id = w.meetings().create(0, men[0], {men[1]}, {c}, ents, w.orders(),
                                                 w.movement(), rng);
    EXPECT(id != 0);
    EXPECT_EQ(w.meetings().meetings().size(), before + 1);
    w.meetings().purge_week();
    EXPECT(w.meetings().meetings().empty());
}

// (round 4): the commit's weekly re-park, 0x48FF60: every car of the team
// record's +0x220 list is set down by vt+0x3C (0x614E10, the 0x6161E0 spiral) from the team
// position; a car somebody drives keeps its trip (named).
GOC_TEST(teamsched_483_commit_reparks_team_cars) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    const auto cars = ts_team_cars(w, team1, 2);
    EXPECT_EQ(cars.size(), 2u);
    if (men.empty() || cars.size() != 2) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const Entity& head = all[team1 - 1];
    const auto cheb = [&](const Entity& c) {
        return std::max(std::abs(static_cast<int>(c.fine_col) - head.fine_col),
                        std::abs(static_cast<int>(c.fine_row) - head.fine_row));
    };
    // Both cars away from him; the second one is being driven.
    for (const std::uint32_t c1 : cars) {
        all[c1 - 1].fine_col = static_cast<std::uint16_t>(head.fine_col > 60 ? head.fine_col - 50
                                                                              : head.fine_col + 50);
    }
    all[cars[1] - 1].driver_index1 = men[0];
    const int far0 = cheb(all[cars[0] - 1]);
    const auto before1 = std::make_pair(all[cars[1] - 1].fine_col, all[cars[1] - 1].fine_row);
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    w.repark_team_cars(t, head.fine_col, head.fine_row);
    std::printf("  car 0: %d -> %d cells from the team record\n", far0, cheb(all[cars[0] - 1]));
    EXPECT(cheb(all[cars[0] - 1]) < far0);
    EXPECT(cheb(all[cars[0] - 1]) <= 20);
    EXPECT(std::make_pair(all[cars[1] - 1].fine_col, all[cars[1] - 1].fine_row) == before1);
}

// ---- Round 5: P1 + P2 ---------------------------------------------------------------

namespace {

void ts_pump_meetings(World& w, int times) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    for (int i = 0; i < times; ++i)
        w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid());
}

}  // namespace

// P1 / P2: no host at creation (0x521F90 L64); list A is the leader's +0x114 men, then
// the leader (0x6DA6D0 @0x6DB0F6 / @0x6DB1CE); only the leader's mode is set and his GoTo carries
// 0x20 | 0x80 | 0x10 (0x4C3DD0 @0x4C4E02-@0x4C4E1A). A hood with no order does not check in (a
// 0xCC's vt+0x4C is 0x6F22D0); the leader does once his GoTo has gone (mode 2), hosts
// (@0x522D3D), and his +0x114 men leave list A with him (@0x522D72); the meeting then finishes on
// its update (list A empty, 0x522EA0) and his seat joins his squad. No meeting without
// a leader.
GOC_TEST(teamsched_069_host_is_seated_at_the_leaders_check_in) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2 || team1 == 0) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    const std::uint32_t seat = men[0], other = men[1];
    all[seat - 1].week_order_mode = kModeNormal;
    all[other - 1].week_order_mode = kModeNormal;
    DefaultRng rng(17);
    EXPECT_EQ(w.meetings().create(0, 0, {seat}, {}, ents, w.orders(), w.movement(), rng), 0u);
    std::vector<CapturedOrder> cap(2);
    cap[0].unit_index1 = team1;
    cap[0].order.kind = OrderKind::CollectProtection;
    cap[0].order.crew = 2;
    cap[0].order.dest_col = all[team1 - 1].fine_col;
    cap[0].order.dest_row = all[team1 - 1].fine_row;
    cap[1] = cap[0];
    cap[1].unit_index1 = seat;
    cap[1].order.crew = 0;   // his seat (0x48FF60 @0x491334: the head's +0x114)
    w.meetings().purge_week();
    const std::uint32_t id = w.meetings().create(0, team1, {seat, other}, cap, ents, w.orders(),
                                                 w.movement(), rng);
    EXPECT(id != 0);
    if (id == 0 || w.meetings().meetings().size() != 1) return;
    {
        const Meeting& m = w.meetings().meetings().back();
        EXPECT_EQ(m.host_index1, 0u);
        EXPECT_EQ(m.en_route.size(), 3u);
        if (m.en_route.size() == 3) {
            EXPECT_EQ(m.en_route[0], seat);
            EXPECT_EQ(m.en_route[1], other);
            EXPECT_EQ(m.en_route[2], team1);
        }
    }
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode), static_cast<int>(kModeGoingToMeeting));
    EXPECT_EQ(static_cast<int>(all[seat - 1].week_order_mode), static_cast<int>(kModeNormal));
    const OrderQueue* lq = w.orders().queue(team1 - 1);
    EXPECT(lq && lq->has_current());
    if (lq && lq->has_current()) {
        const std::uint32_t f = lq->current()->flags;
        EXPECT_EQ(f & (kOrderReport | kOrderCopy80 | kOrderPlanned | kOrderNoDistract | kOrderAutoIssued),
                  static_cast<std::uint32_t>(kOrderReport | kOrderCopy80 | kOrderPlanned));
    }
    // A hood whose walk is over does not check in; the leader still walking does not either.
    w.orders().clear(seat - 1);
    ts_pump_meetings(w, 40);
    EXPECT_EQ(w.meetings().meetings().size(), 1u);
    if (w.meetings().meetings().size() == 1) {
        EXPECT_EQ(w.meetings().meetings().back().host_index1, 0u);
        EXPECT_EQ(w.meetings().meetings().back().en_route.size(), 3u);
    }
    // The leader's GoTo has gone: he checks in on the next update, hosts, and his seat leaves
    // list A; the man of no group stays.
    w.orders().clear(team1 - 1);
    ts_pump_meetings(w, 1);
    EXPECT_EQ(w.meetings().meetings().size(), 1u);
    if (w.meetings().meetings().size() == 1) {
        const Meeting& m = w.meetings().meetings().back();
        EXPECT_EQ(m.host_index1, team1);
        EXPECT_EQ(m.en_route.size(), 1u);
        if (m.en_route.size() == 1) EXPECT_EQ(m.en_route[0], other);
        EXPECT(std::find(m.arrived.begin(), m.arrived.end(), seat) != m.arrived.end());
    }
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode), static_cast<int>(kModeAtMeeting));
    // He leaves list A (custody): the meeting finishes; the Collect goes to the leader with his
    // seat as his squad.
    all[other - 1].custody = true;
    ts_pump_meetings(w, 32);
    EXPECT(w.meetings().meetings().empty());
    const OrderQueue* q = w.orders().queue(team1 - 1);
    const bool got = q && q->has_current() && q->current()->kind == OrderKind::CollectProtection;
    EXPECT(got);
    EXPECT_EQ(all[seat - 1].squad_leader1, team1);
    std::printf("  leader got the Collect %d, seat's squad head #%u\n", got ? 1 : 0,
                all[seat - 1].squad_leader1);
}

// P1: a leader lost on the way never hosted (the host is written only by a check-in), so
// his men stay in list A, the meeting stands with its captured week (no watchdog, 0x522EA0)
// and the rollover's 0x663A00 deletes it. Was (retired): the first arrival
// was seated as a successor.
GOC_TEST(teamsched_069_leader_lost_on_the_way_holds_the_meeting_to_the_purge) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    if (men.empty() || team1 == 0) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    all[men[0] - 1].head_index1 = team1;   // his +0x114 man
    w.meetings().purge_week();
    DefaultRng rng(19);
    CapturedOrder c;
    c.unit_index1 = team1;
    c.order.kind = OrderKind::CollectProtection;
    c.order.crew = 1;
    const std::uint32_t id = w.meetings().create(0, team1, {men[0]}, {c}, ents, w.orders(),
                                                 w.movement(), rng);
    EXPECT(id != 0);
    all[team1 - 1].alive = false;
    w.orders().clear(men[0] - 1);
    ts_pump_meetings(w, 200);
    EXPECT_EQ(w.meetings().meetings().size(), 1u);
    if (w.meetings().meetings().size() == 1) {
        const Meeting& m = w.meetings().meetings().back();
        EXPECT_EQ(m.host_index1, 0u);
        EXPECT_EQ(m.en_route.size(), 1u);   // the leader purged, his man left
        EXPECT_EQ(m.captured.size(), 1u);
    }
    EXPECT_EQ(static_cast<int>(all[men[0] - 1].raw_tag), 29);   // nobody promoted
    w.meetings().purge_week();
    EXPECT(w.meetings().meetings().empty());
}

// P2 (site 2, LABEL_49 only): 0x4CB870's done arm turns a class 28 / 31 man's
// arrived GoTo holding 0x20 and 0x80 (no 0x8000 / 0x100: the meeting GoTo) into a 32 Stand, then
// the order ends. A GoTo with 0x100 still ends at once; a 0x20-only GoTo keeps the
// recode's end (LABEL_46 stays held).
GOC_TEST(teamsched_069_meeting_goto_stands_32_then_ends) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    for (int pass = 0; pass < 3; ++pass) {
        World w;
        EXPECT(w.load(*secs));
        w.reanchor_systems();
        std::uint32_t team1 = 0;
        const auto men = ts_team_men(w, team1, 1);
        if (team1 == 0) return;
        const Entity& e = w.entities().all()[team1 - 1];
        EXPECT(e.raw_tag == 28 || e.raw_tag == 31);
        w.orders().clear(team1 - 1);
        Order go;
        go.kind = OrderKind::GoTo;
        go.dest_col = e.fine_col;
        go.dest_row = e.fine_row;
        go.flags = pass == 0   ? (kOrderReport | kOrderCopy80 | kOrderPlanned)
                   : pass == 1 ? (kOrderReport | kOrderCopy80 | kOrderNoDistract)
                               : static_cast<std::uint32_t>(kOrderReport);
        w.orders().assign(team1 - 1, go);
        int stand_at = -1, end_at = -1;
        // gaps1to1 r4: 200 -> 600 ticks. The man stands on the HQ cell;
        // 0x564060's start arm walks him out to the door (0x565120, L74) where the recode set
        // him down at once: the arrival moved from tick 3 to ~195.
        for (int t = 0; t < 600 && end_at < 0; ++t) {
            w.advance(w.scheduler().tick_seconds());
            const OrderQueue* q = w.orders().queue(team1 - 1);
            const Order* o = q ? q->current() : nullptr;
            if (o && o->kind == OrderKind::Stand && (o->flags & kOrderCopy80) && stand_at < 0)
                stand_at = t;
            if (!o || (o->kind != OrderKind::GoTo && o->kind != OrderKind::Stand)) end_at = t;
        }
        std::printf("  pass %d: stand at %d, ends at %d\n", pass, stand_at, end_at);
        EXPECT(end_at >= 0);
        if (pass == 0) {
            EXPECT(stand_at >= 0);
            EXPECT(end_at - stand_at >= 28);   // 32 ticks at the run's tick scale
        } else {
            EXPECT_EQ(stand_at, -1);
        }
    }
}


// ---- Round 6: the AI row packing (0x48FF60 / 0x4917D0 / 0x49B540), site 2 ---------
namespace {

// An AI gang of Scene1 and up to `n` of its live hoods on the map (the first is the lead).
std::vector<std::size_t> ts_ai_men(World& w, std::size_t& g, std::size_t n) {
    const auto& all = w.entities().all();
    std::vector<std::size_t> men;
    for (std::size_t gi = 0; gi < w.gangs().size() && men.empty(); ++gi) {
        if (w.gangs()[gi].human) continue;
        for (std::size_t i = 0; i < all.size() && men.size() < n; ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(gi) &&
                e.raw_tag == 29 && e.on_map() && !e.parked)
                men.push_back(i);
        }
        if (men.size() < n) men.clear();
        else g = gi;
    }
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    for (const std::size_t i : men) {
        w.orders().clear(i);
        // Staging: every pool man's 0x49B540 average clears the -1 floor at any noise.
        mall[i].intelligence = 200;
        mall[i].crew_leader_index1 = 0;
        mall[i].held_list = false;
    }
    return men;
}

}  // namespace

// Round 6: 0x6D4690 books an AI team's orders with 0x48F860(order, 0, 0)
// (no preferred man, @0x6D4C83) and commits the team with 0x48FF60 (@0x6D4F97), so its records
// are the team's own and 0x48FF60 picks their men. A whole-week record (a GoTo: 0x4917D0 prices
// it at the whole 12000) takes its crew first, its leader by 0x49B540, and is
// handed by 0x48FF60 itself; the rows are the pool count + 1 - the whole-week crews (@0x490D0B
// v62), one pool man a row by 0x49B540, the team record itself on the row past the spent pool
// (the v208 latch); a crew-n record spans n rows. The bound man (unit_index1 from the binding)
// no longer decides who runs it.
GOC_TEST(teamsched_aipack_commit_picks_row_men_and_spans_the_crew) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::size_t g = 0;
    const auto men = ts_ai_men(w, g, 4);
    EXPECT_EQ(men.size(), 4u);
    if (men.size() != 4) return;
    const auto& all = w.entities().all();
    const Entity& lead = all[men[0]];
    const auto mk = [&](OrderKind k, int crew, int dc) {
        CapturedOrder c;
        c.order.kind = k;
        c.order.crew = static_cast<std::uint8_t>(crew);
        c.order.dest_col = static_cast<std::uint16_t>(lead.fine_col + dc);
        c.order.dest_row = lead.fine_row;
        c.unit_index1 = static_cast<std::uint32_t>(men[3]) + 1;   // a bound man: ignored now
        return c;
    };
    const std::vector<CapturedOrder> orders = {mk(OrderKind::GoTo, 1, 2),
                                               mk(OrderKind::Raid, 2, 3),
                                               mk(OrderKind::DeliverMoney, 1, 4)};
    w.team_schedules_mutable().clear();
    w.debug_muster_ai_team(g, men, orders);
    const auto lead1 = static_cast<std::uint32_t>(men[0]) + 1;
    const TeamSchedule* ts = nullptr;
    for (const TeamSchedule& t : w.team_schedules())
        if (t.head1 == lead1) ts = &t;
    EXPECT(ts != nullptr);
    if (!ts) return;
    std::printf("  team #%zu (g%zu): %zu rows, %zu records\n", men[0], g, ts->rows.size(),
                ts->recs.size());
    EXPECT_EQ(ts->rows.size(), 3u);   // +0x1AC (3) + 1 - 1 (the GoTo's crew)
    if (ts->rows.size() != 3) return;
    std::vector<std::uint32_t> pool;
    for (std::size_t k = 1; k < 4; ++k) pool.push_back(static_cast<std::uint32_t>(men[k]) + 1);
    for (std::size_t r = 0; r < 2; ++r) {
        const auto it = std::find(pool.begin(), pool.end(), ts->rows[r].man1);
        EXPECT(it != pool.end());   // each pool man once, by 0x49B540
        if (it != pool.end()) pool.erase(it);
    }
    EXPECT_EQ(ts->rows[2].man1, lead1);   // the latch: the team record takes the last row
    // The GoTo went to the one pool man on no row, from 0x48FF60 itself.
    EXPECT_EQ(pool.size(), 1u);
    if (pool.size() == 1) {
        const OrderQueue* q = w.orders().queue(pool[0] - 1);
        const Order* cur = q ? q->current() : nullptr;
        EXPECT(cur != nullptr && cur->kind == OrderKind::GoTo);
    }
    EXPECT_EQ(ts->recs.size(), 2u);   // the binned records only
    for (std::size_t ri = 0; ri < ts->recs.size(); ++ri) {
        EXPECT_EQ(ts->recs[ri].c.unit_index1, lead1);   // the team's own record (+0x58 = 0)
        EXPECT(ts->recs[ri].c.order.kind != OrderKind::GoTo);
        int spans = 0;
        for (const TeamRow& row : ts->rows)
            for (const std::int16_t s : row.slot)
                if (s == static_cast<std::int16_t>(ri + 1)) ++spans;
        EXPECT_EQ(spans, std::max<int>(1, ts->recs[ri].c.order.crew));
    }
}

// Site 2 (the rest; held in round 3, re-applied with the AI row packing): 0x4CB870's
// done arm, the class 28 / 31 GoTo exec, on a GoTo that is a retail order. 0x20 xor
// 0x80 (LABEL_46): Guard (kind 0x1E), done / phase cleared, no 0x8000. Neither bit: Guard |
// 0x8000. 0x100 (the recode's kOrderNoDistract): the order ends (0x4067D0 = 0x4C5D70). A
// recode walk goal (kOrderAutoIssued, no 0x20) and a hood's GoTo (class 29: the goal runner,
// not 0x4CB870) end as before. (LABEL_49: teamsched_069_meeting_goto_stands_32_then_ends.)
GOC_TEST(teamsched_070_site2_goto_done_arms) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    w.team_schedules_mutable().clear();
    const std::size_t mi = men[0] - 1;
    Entity& m = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[mi];
    struct Outcome {
        bool ended = false;
        OrderKind kind = OrderKind::GoTo;
        std::uint32_t flags = 0;
    };
    const auto run = [&](std::uint32_t flags, std::uint8_t tag) {
        m.raw_tag = tag;
        m.type_index = tag;
        w.orders().clear(mi);
        Order go;
        go.kind = OrderKind::GoTo;
        go.flags = flags;
        go.dest_col = m.fine_col;   // he stands on it: the walk is over at once
        go.dest_row = m.fine_row;
        w.orders().assign(mi, go);
        Outcome out;
        for (int i = 0; i < 600; ++i) {
            w.advance(0.03);
            const OrderQueue* q = w.orders().queue(mi);
            if (!q || !q->current()) {
                out.ended = true;
                return out;
            }
            out.kind = q->current()->kind;
            out.flags = q->current()->flags;
            if (out.kind == OrderKind::GuardPosition) return out;
        }
        return out;
    };
    // 0x20 alone (a booked GoTo record) and 0x80 alone (a street Move copy): Guard, no 0x8000.
    for (const std::uint32_t f : {kOrderReport, kOrderCopy80}) {
        const Outcome o = run(f, 28);
        EXPECT(!o.ended);
        EXPECT(o.kind == OrderKind::GuardPosition);
        EXPECT((o.flags & kOrderHandedBack) == 0);
        EXPECT((o.flags & kOrderDone) == 0);
        EXPECT_EQ(static_cast<int>((o.flags & kOrderPhaseMask) >> 10), 0);
    }
    // Neither bit (a mid-week direct order): Guard | 0x8000, class 31 the same.
    for (const std::uint8_t tag : {std::uint8_t{28}, std::uint8_t{31}}) {
        const Outcome o = run(0, tag);
        EXPECT(!o.ended);
        EXPECT(o.kind == OrderKind::GuardPosition);
        EXPECT((o.flags & kOrderHandedBack) != 0);
    }
    // 0x100 ends it; a recode walk goal ends; a hood's GoTo ends.
    EXPECT(run(kOrderNoDistract, 28).ended);
    EXPECT(run(kOrderAutoIssued, 28).ended);
    EXPECT(run(0, 29).ended);
    EXPECT(run(kOrderReport, 29).ended);
}

// Round 6: 0x48FF60's whole-week test compares the record's crew with the
// live +0x1AC (`cmp ecx, [eax+1ACh]` @0x491231): each pick before it was unlinked from +0x1A0
// (0x4A1740 @0x491276, the count -1). A team of one pool man with two crew-1 whole-week GoTos:
// the first takes the pool man (1 <= 1), the second finds the count 0 and the team record leads
// it (the v208 latch) - the commit does not take the early return.
GOC_TEST(teamsched_aipack_whole_week_test_reads_the_live_pool_count) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::size_t g = 0;
    const auto men = ts_ai_men(w, g, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    const Entity& lead = w.entities().all()[men[0]];
    const auto go = [&](int dc) {
        CapturedOrder c;
        c.order.kind = OrderKind::GoTo;   // 0x4917D0 prices it at the whole 12000
        c.order.crew = 1;
        c.order.dest_col = static_cast<std::uint16_t>(lead.fine_col + dc);
        c.order.dest_row = lead.fine_row;
        return c;
    };
    w.team_schedules_mutable().clear();
    w.debug_muster_ai_team(g, men, {go(2), go(3)});
    const auto& all = w.entities().all();
    // Not released (a failed commit would take the team record off the gang, 0x6D87A0).
    EXPECT_EQ(all[men[0]].gang, static_cast<int>(g));
    for (const std::size_t i : men) {
        const OrderQueue* q = w.orders().queue(i);
        const Order* cur = q ? q->current() : nullptr;
        std::printf("  #%zu: %s\n", i, cur ? goc::core::order_name(cur->kind) : "(none)");
        EXPECT(cur != nullptr && cur->kind == OrderKind::GoTo);
    }
}

// ---- Round 7, the street group order ---------------------------------------

namespace {

goc::core::Meeting const* ts_meeting(const World& w, std::uint32_t id) {
    for (const goc::core::Meeting& m : w.meetings().meetings())
        if (m.id == id) return &m;
    return nullptr;
}

}  // namespace

// (s2 / s4): the human weekly 0x6D6860 -> 0x48FF60 hands every
// record straight to its man through 0x4C8BB0 / 0x496310, the head's own included, with no
// meeting and no +0x150 write. A Begin with the team record's own Collect and a hood's Collect
// makes no meeting; the head holds his Collect, nobody walks to a muster and nobody's mode is set.
GOC_TEST(teamsched_muster_week_hands_the_heads_own_orders_straight) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 1);
    if (men.empty() || team1 == 0) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    w.meetings().purge_week();
    w.orders().clear(team1 - 1);
    std::vector<CapturedOrder> handed(2);
    handed[0].unit_index1 = team1;
    handed[0].order.kind = OrderKind::CollectProtection;
    handed[0].order.crew = 1;
    handed[0].order.dest_col = all[team1 - 1].fine_col;
    handed[0].order.dest_row = all[team1 - 1].fine_row;
    handed[1] = handed[0];
    handed[1].unit_index1 = men[0];
    w.muster_gang_orders(0, handed);
    EXPECT(w.meetings().meetings().empty());
    const OrderQueue* hq = w.orders().queue(team1 - 1);
    const bool head_has = hq && hq->has_current() &&
                          hq->current()->kind == OrderKind::CollectProtection;
    EXPECT(head_has);
    const OrderQueue* mq = w.orders().queue(men[0] - 1);
    EXPECT(mq && mq->has_current() && mq->current()->kind == OrderKind::CollectProtection);
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
    EXPECT_EQ(static_cast<int>(all[men[0] - 1].week_order_mode), static_cast<int>(kModeNormal));
    std::printf("  meetings %zu, head's Collect %d\n", w.meetings().meetings().size(),
                head_has ? 1 : 0);
}

// The street group order 0x6DA370 -> 0x6DA6D0 on a lieutenant and one of his +0x114 men: his
// meeting is made at his spot (0x5214F0, L752) with his queue captured (0x4C8A70(0) keeps his
// 0x20 order), his +0x114 on list A; his other man stands in for him -
// made a gangster with mode 1 and no orders and he joins it (class 31);
// he is the group's new leader (a class 31 over the first man) with the order copy
// (0x80, L1241) and mode 1, the sent man his +0x114 (L1293). Then 0x4C3DD0: the stand-in (no
// order) walks (case 1) and hosts; the lieutenant, his street order done, walks with his man,
// takes the meeting over (0x5226D0 case 31: the stand-in a hood under him, his +0x114 off list
// A, @0x522CBB); list A is empty, the meeting finishes (0x522EA0) and he has his order back.
GOC_TEST(teamsched_street_group_order_makes_the_lieutenants_meeting) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2 || team1 == 0) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const std::uint32_t a = men[0], b = men[1];   // a is sent, b stands in
    all[a - 1].head_index1 = team1;
    all[b - 1].head_index1 = team1;
    w.meetings().purge_week();
    w.orders().clear(team1 - 1);
    Order booked = ts_collect(kOrderReport);
    booked.crew = 1;
    booked.dest_col = all[team1 - 1].fine_col;
    booked.dest_row = all[team1 - 1].fine_row;
    w.orders().assign(team1 - 1, booked);
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(all[team1 - 1].fine_col + 6);
    go.dest_row = all[team1 - 1].fine_row;
    EXPECT_EQ(w.street_group_order(0, {a - 1, team1 - 1}, go), 1);
    EXPECT_EQ(w.meetings().meetings().size(), 1u);
    if (w.meetings().meetings().size() != 1) return;
    const std::uint32_t id = w.meetings().meetings().front().id;
    {
        const Meeting& m = w.meetings().meetings().front();
        EXPECT_EQ(m.host_index1, 0u);
        EXPECT_EQ(m.en_route.size(), 3u);
        EXPECT(std::find(m.en_route.begin(), m.en_route.end(), a) != m.en_route.end());
        EXPECT(std::find(m.en_route.begin(), m.en_route.end(), b) != m.en_route.end());
        if (!m.en_route.empty()) EXPECT_EQ(m.en_route.back(), team1);
        EXPECT_EQ(m.captured.size(), 1u);
        if (!m.captured.empty())
            EXPECT(m.captured[0].order.kind == OrderKind::CollectProtection);
    }
    EXPECT_EQ(static_cast<int>(all[b - 1].raw_tag), 28);   // the stand-in
    EXPECT(all[b - 1].team_head_seq > 0);   // 0x6DB2AA
    EXPECT_EQ(static_cast<int>(all[b - 1].week_order_mode), static_cast<int>(kModeStreetOrder));
    EXPECT(!w.orders().queue(b - 1) || !w.orders().queue(b - 1)->has_current());
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode),
              static_cast<int>(kModeStreetOrder));
    EXPECT_EQ(all[a - 1].head_index1, team1);
    EXPECT(all[a - 1].head_seq > 0);   // 0x6DA6D0 append before form_squad
    EXPECT_EQ(all[b - 1].head_seq, 0u);   // remade as the stand-in
    EXPECT_EQ(all[a - 1].squad_leader1, team1);
    const OrderQueue* lq = w.orders().queue(team1 - 1);
    EXPECT(lq && lq->has_current() && lq->current()->kind == OrderKind::GoTo &&
           (lq->current()->flags & kOrderCopy80) != 0);
    // 0x4C3DD0 case 1 on the stand-in: the meeting GoTo (0x20 | 0x80 | 0x10), mode 2.
    ts_pump_meetings(w, 1);
    EXPECT_EQ(static_cast<int>(all[b - 1].week_order_mode),
              static_cast<int>(kModeGoingToMeeting));
    const OrderQueue* sq = w.orders().queue(b - 1);
    EXPECT(sq && sq->has_current() &&
           (sq->current()->flags & (kOrderReport | kOrderCopy80 | kOrderPlanned)) ==
               static_cast<std::uint32_t>(kOrderReport | kOrderCopy80 | kOrderPlanned));
    w.orders().clear(b - 1);   // his walk is over: he checks in and hosts
    ts_pump_meetings(w, 1);
    const Meeting* m = ts_meeting(w, id);
    EXPECT(m != nullptr);
    if (!m) return;
    EXPECT_EQ(m->host_index1, b);
    EXPECT_EQ(m->en_route.size(), 2u);
    // The street order is done: the lieutenant walks back with his man and takes over.
    w.orders().clear(team1 - 1);
    w.orders().clear(a - 1);
    ts_pump_meetings(w, 1);
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode),
              static_cast<int>(kModeGoingToMeeting));
    const OrderQueue* aq = w.orders().queue(a - 1);
    EXPECT(aq && aq->has_current() && aq->current()->kind == OrderKind::GoTo);
    w.orders().clear(team1 - 1);
    ts_pump_meetings(w, 1);
    m = ts_meeting(w, id);
    if (m) {
        EXPECT_EQ(m->host_index1, team1);
        EXPECT(m->en_route.empty());
    }
    EXPECT_EQ(static_cast<int>(all[b - 1].raw_tag), 29);
    EXPECT_EQ(all[b - 1].team_head_seq, 0u);   // 0x522C60 drops the stand-in
    EXPECT_EQ(all[b - 1].head_index1, team1);
    ts_pump_meetings(w, 32);
    EXPECT(ts_meeting(w, id) == nullptr);
    const OrderQueue* back = w.orders().queue(team1 - 1);
    const bool got = back && back->has_current() &&
                     back->current()->kind == OrderKind::CollectProtection;
    EXPECT(got);
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
    std::printf("  meeting %u: stand-in #%u hosted, lieutenant #%u took it back, Collect %d\n",
                id, b - 1, team1 - 1, got ? 1 : 0);
}

// 0x6DA370: a Kill (kind 0x1A) needs the head's own +0xC4 to be a gun; without one
// nothing is issued and no meeting is made. 0x6DA6D0: one rank-28 / 31 man riding a car
// takes the copy (0x80) and the group is left as it is (no meeting). Two street meetings take
// consecutive serials (0x5214F0, dword_79D000++).
GOC_TEST(teamsched_street_group_kill_gun_and_rider_arms) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 3);
    if (men.size() != 3 || team1 == 0) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    w.meetings().purge_week();
    Order kill;
    kill.kind = OrderKind::KillPerson;
    kill.target_index1 = men[2];
    all[team1 - 1].weapon = 0;
    EXPECT_EQ(w.street_group_order(0, {team1 - 1}, kill), 0);
    EXPECT(w.meetings().meetings().empty());
    // The rider: the lieutenant alone, aboard.
    all[team1 - 1].aboard = true;
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = all[team1 - 1].fine_col;
    go.dest_row = all[team1 - 1].fine_row;
    EXPECT_EQ(w.street_group_order(0, {team1 - 1}, go), 1);
    EXPECT(w.meetings().meetings().empty());
    const OrderQueue* q = w.orders().queue(team1 - 1);
    EXPECT(q && q->has_current() && (q->current()->flags & kOrderCopy80) != 0);
    EXPECT_EQ(static_cast<int>(all[team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
    all[team1 - 1].aboard = false;
    // Two hoods with no head are skipped (0x6DA370: a class 29 with +0xBC == 0); one each under
    // two heads gives two meetings with consecutive serials.
    for (const std::uint32_t m1 : men) all[m1 - 1].head_index1 = 0;
    EXPECT_EQ(w.street_group_order(0, {men[0] - 1}, go), 0);
    all[men[0] - 1].head_index1 = team1;
    all[men[1] - 1].raw_tag = 28;
    all[men[1] - 1].type_index = 28;
    all[men[2] - 1].head_index1 = men[1];
    EXPECT_EQ(w.street_group_order(0, {men[0] - 1, men[2] - 1}, go), 2);
    EXPECT_EQ(w.meetings().meetings().size(), 2u);
    if (w.meetings().meetings().size() == 2)
        EXPECT_EQ(w.meetings().meetings()[1].id, w.meetings().meetings()[0].id + 1);
}

// 0x48FF60 @0x490FF6 / @0x4912CB, 0x495C00 @0x495F28. New heads
// append once in issue order, independent of their slots and +0x114.
GOC_TEST(teamsched_release_heads_append_once_in_issue_order) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2 || team1 == 0) return;
    const auto first = std::max(men[0], men[1]);
    const auto second = std::min(men[0], men[1]);
    Order o = ts_collect(kOrderReport);
    o.crew = 1;
    w.meetings().release_direct(0, {{first, o}, {second, o}, {first, o}},
                                w.entities_mutable(), w.orders());
    const auto& all = w.entities().all();
    EXPECT_EQ(all[first - 1].type_index, 28);
    EXPECT_EQ(all[second - 1].type_index, 28);
    EXPECT(all[first - 1].team_head_seq > 0);
    EXPECT_EQ(all[second - 1].team_head_seq, all[first - 1].team_head_seq + 1);
}

// 0x4C3DD0 case 1 -> 0x4DC340: a street leader whose +0x114 holds a man of his own meeting and a
// man of none splits the second off: he is made a gangster (0x4D9C20), loses his order and takes
// mode 1; the leader keeps the first and walks (mode 2). The split-off head gets the bare,
// unlisted meeting of @0x4DC802-@0x4DC842 and walks to its ring from the map's corner.
GOC_TEST(teamsched_regroup_4dc340_splits_the_squad_by_meeting) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 3);
    if (men.size() != 3 || team1 == 0) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    w.meetings().purge_week();
    DefaultRng rng(5);
    const std::uint32_t lead = men[0];
    all[lead - 1].raw_tag = 28;
    all[lead - 1].type_index = 28;
    all[lead - 1].team_head_seq = 9;
    const std::uint32_t id = w.meetings().open(0, team1, {}, ents, w.movement(), rng);
    w.meetings().add_member(id, lead);
    w.meetings().add_member(id, men[1]);
    all[men[1] - 1].head_index1 = lead;
    all[men[2] - 1].head_index1 = lead;   // on no meeting
    all[lead - 1].week_order_mode = kModeStreetOrder;
    w.orders().clear(lead - 1);
    ts_pump_meetings(w, 1);
    EXPECT_EQ(static_cast<int>(all[lead - 1].week_order_mode),
              static_cast<int>(kModeGoingToMeeting));
    EXPECT_EQ(all[men[1] - 1].head_index1, lead);
    EXPECT_EQ(static_cast<int>(all[men[2] - 1].raw_tag), 28);
    EXPECT_EQ(all[men[2] - 1].team_head_seq, 10u);   // 0x4DC7FA
    EXPECT_EQ(all[men[2] - 1].head_index1, 0u);
    // (0x4DC340 @0x4DC802-@0x4DC842): the promoted head with no +0x68 gets a bare 0x521F90
    // meeting - no 0x5214F0 (ring (-1, -1), serial 0), not on city +0x2A8. His case 1 walks him
    // to its ring's first spot, the street spot the ring finds from the map's corner (was: no
    // meeting, back to Normal).
    ts_pump_meetings(w, 1);
    EXPECT_EQ(static_cast<int>(all[men[2] - 1].week_order_mode),
              static_cast<int>(kModeGoingToMeeting));
    const Meeting* u = nullptr;
    for (const Meeting& m : w.meetings().meetings())
        if (!m.listed) u = &m;
    EXPECT(u != nullptr);
    if (!u) return;
    const std::uint32_t uid = u->id;
    EXPECT(uid > MeetingSystem::kUnlistedIdBase);
    EXPECT(std::find(u->en_route.begin(), u->en_route.end(), men[2]) != u->en_route.end());
    MovementSystem::SpotRing corner{-1, -1, 48, 48, 0, 0, 0, 0};
    DefaultRng want_rng(0);
    int c = 0, r = 0, sx = 0, sy = 0;
    w.movement().spot_ring_next(corner, want_rng, c, r, sx, sy);
    const OrderQueue* q = w.orders().queue(men[2] - 1);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::GoTo);
    if (q && q->has_current()) {   // the place's words as the ring left them (signed)
        EXPECT_EQ(static_cast<int>(static_cast<std::int16_t>(q->current()->dest_col)), c);
        EXPECT_EQ(static_cast<int>(static_cast<std::int16_t>(q->current()->dest_row)), r);
    }
    // Scene1's corner holds no cell 0x60BAB0 passes within the spiral's reach (its 256-step exit
    // once the side passes 256), so the ring hands back its own off-map position: the place is
    // off the map, the recode's walk finds no anchor and ends (CAPTURE: retail's 0x564060 on an
    // off-map place is not read).
    EXPECT(c < 0 || r < 0);
    // He checks in (mode 3) and the meeting never finishes: 0x663EF0 never updates it, and the
    // rollover's 0x663A00 never deletes it.
    w.orders().clear(men[2] - 1);
    ts_pump_meetings(w, 1);
    EXPECT_EQ(static_cast<int>(all[men[2] - 1].week_order_mode),
              static_cast<int>(kModeAtMeeting));
    w.meetings().purge_week();
    ts_pump_meetings(w, 64);
    Meeting* after = w.meetings().find(uid);
    EXPECT(after != nullptr);
    if (after) {
        EXPECT_EQ(after->host_index1, men[2]);
        EXPECT(!after->done);
    }
    EXPECT_EQ(static_cast<int>(all[men[2] - 1].week_order_mode),
              static_cast<int>(kModeAtMeeting));
    std::printf("  split head #%u walks to (%d, %d), checks in to unlisted %#x for good\n",
                men[2] - 1, c, r, uid);
}

// ---- Round 8: (the street verbs through 0x6DA370) ------------------------

namespace {

// Scene1's gang-0 lieutenant (team1) with two men on his +0xBC (a, b) and a pool hood p (no
// head); every queue cleared, no meeting.
struct TsStreet {
    std::uint32_t team1 = 0, a = 0, b = 0, p = 0;
    std::uint32_t lo() const { return std::min(a, b); }
    std::uint32_t hi() const { return std::max(a, b); }
};
bool ts_street_stage(World& w, TsStreet& s) {
    w.reanchor_systems();
    const auto men = ts_team_men(w, s.team1, 3);
    if (men.size() != 3 || s.team1 == 0) return false;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    s.a = men[0];
    s.b = men[1];
    s.p = men[2];
    all[s.a - 1].head_index1 = s.team1;
    all[s.b - 1].head_index1 = s.team1;
    all[s.p - 1].head_index1 = 0;
    w.meetings().purge_week();
    for (const std::uint32_t m1 : {s.team1, s.a, s.b, s.p}) w.orders().clear(m1 - 1);
    return true;
}

}  // namespace

// The street verb goes to World::street_group_order as one command (0x487EF0
// message 10 carries the list, its handler 0x4891A0 ends in 0x6DA370). 0x6DA370 groups the list
// by head: a and b under the lieutenant are one group, the pool hood p (a class 29 with +0xBC ==
// 0) is skipped and gets nothing. 0x6DA6D0 on {lo, hi} (the +0x114 men in list order): no class
// 28 / 31 member, so lo is made a gangster and moved to the group's end; the
// lieutenant's meeting is made and he takes mode 1 (not in the group, LABEL_199), lo gets his
// own (his own leader now) and is rebuilt as a hood on it; hi is the new
// leader (made a gangster) with the order copy (0x80) and lo on his +0x114. The record
// replays on a twin world to the same state. When hi's copy is done his update runs 0x4C3DD0 case
// 1: the regroup (0x4DC340) and the walk back to the meeting (mode 2, the GoTo 0x20 | 0x80 | 0x10).
GOC_TEST(teamsched_street_group_cmd_groups_by_head_and_replays) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w, twin;
    EXPECT(w.load(*secs));
    EXPECT(twin.load(*secs));
    TsStreet s, s2;
    if (!ts_street_stage(w, s) || !ts_street_stage(twin, s2)) return;
    EXPECT(!w.planning());
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    goc::game::SimCommands sc(w);
    goc::game::CommandLog log;
    log.start_hash = goc::game::replay_state_hash(w);
    EXPECT(log.start_hash == goc::game::replay_state_hash(twin));
    sc.set_log(&log);
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(all[s.team1 - 1].fine_col + 6);
    go.dest_row = all[s.team1 - 1].fine_row;
    goc::game::StreetGroupCmd c;
    c.gang = 0;
    c.men = {s.a - 1, s.b - 1, s.p - 1};
    c.order = go;
    EXPECT(sc.street_group_order(c).ok);
    EXPECT_EQ(log.records().size(), 1u);
    if (log.records().size() == 1) {
        EXPECT(log.records()[0].id == goc::game::CmdId::ArmedMove);
        EXPECT(std::holds_alternative<goc::game::StreetGroupCmd>(log.records()[0].payload));
    }
    // Two meetings: the lieutenant's, and lo's own - made a gangster, he is his own
    // leader (list A), and as a class-28 leader in the group he is rebuilt as a hood
    // on it.
    EXPECT_EQ(w.meetings().meetings().size(), 2u);
    EXPECT_EQ(static_cast<int>(all[s.lo() - 1].raw_tag), 29);
    EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode),
              static_cast<int>(kModeStreetOrder));
    const OrderQueue* hq = w.orders().queue(s.hi() - 1);
    EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::GoTo &&
           (hq->current()->flags & kOrderCopy80) != 0);
    EXPECT_EQ(static_cast<int>(all[s.hi() - 1].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[s.hi() - 1].week_order_mode),
              static_cast<int>(kModeStreetOrder));
    EXPECT_EQ(all[s.lo() - 1].head_index1, s.hi());
    EXPECT_EQ(all[s.lo() - 1].squad_leader1, s.hi());
    // The headless pool hood: nothing.
    EXPECT(!w.orders().queue(s.p - 1) || !w.orders().queue(s.p - 1)->has_current());
    EXPECT_EQ(static_cast<int>(all[s.p - 1].raw_tag), 29);
    EXPECT_EQ(all[s.p - 1].head_index1, 0u);
    EXPECT_EQ(static_cast<int>(all[s.p - 1].week_order_mode), static_cast<int>(kModeNormal));
    // Through the file (GOCL v4) and onto the twin.
    goc::game::CommandLog file;
    EXPECT(goc::game::deserialize(goc::game::serialize(log), file));
    goc::game::SimCommands sb(twin);
    const goc::game::ReplayResult rr = goc::game::replay(twin, sb, file, w.sim_ticks());
    EXPECT(rr.ok);
    EXPECT_EQ(rr.applied, 1u);
    EXPECT(goc::game::replay_state_hash(twin) == goc::game::replay_state_hash(w));
    // hi's copy is done: the regroup and the walk back to the lieutenant's meeting.
    w.orders().clear(s.hi() - 1);
    ts_pump_meetings(w, 1);
    EXPECT_EQ(static_cast<int>(all[s.hi() - 1].week_order_mode),
              static_cast<int>(kModeGoingToMeeting));
    const OrderQueue* wq = w.orders().queue(s.hi() - 1);
    EXPECT(wq && wq->has_current() && wq->current()->kind == OrderKind::GoTo &&
           (wq->current()->flags & (kOrderReport | kOrderCopy80 | kOrderPlanned)) ==
               static_cast<std::uint32_t>(kOrderReport | kOrderCopy80 | kOrderPlanned));
    std::printf("  leader #%u (copy), #%u his man, pool hood #%u untouched, meeting %zu\n",
                s.hi() - 1, s.lo() - 1, s.p - 1, w.meetings().meetings().size());
}

// A log written before GOCL v4 holds the per-man ArmedOrderCmd under the same id: it still reads
// and replays through issue_armed_order (the man's queue replaced by the copy, no meeting).
GOC_TEST(teamsched_street_v3_per_man_log_still_replays) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w, twin;
    EXPECT(w.load(*secs));
    EXPECT(twin.load(*secs));
    TsStreet s, s2;
    if (!ts_street_stage(w, s) || !ts_street_stage(twin, s2)) return;
    goc::game::SimCommands sc(w);
    goc::game::CommandLog log;
    sc.set_log(&log);
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(w.entities().all()[s.a - 1].fine_col + 4);
    go.dest_row = w.entities().all()[s.a - 1].fine_row;
    EXPECT(sc.issue_armed_order({0, s.a - 1, go}).ok);
    std::vector<std::uint8_t> bytes = goc::game::serialize(log);
    EXPECT(bytes.size() > 8);
    if (bytes.size() <= 8) return;
    EXPECT_EQ(static_cast<int>(bytes[4]), 4);
    bytes[4] = 3;   // the version word: a v3 file
    goc::game::CommandLog file;
    EXPECT(goc::game::deserialize(bytes, file));
    EXPECT_EQ(file.records().size(), 1u);
    if (file.records().size() != 1) return;
    EXPECT(file.records()[0].id == goc::game::CmdId::ArmedMove);
    EXPECT(std::holds_alternative<goc::game::ArmedOrderCmd>(file.records()[0].payload));
    goc::game::SimCommands sb(twin);
    EXPECT(goc::game::replay(twin, sb, file, w.sim_ticks()).ok);
    EXPECT(twin.meetings().meetings().empty());
    const OrderQueue* q = twin.orders().queue(s.a - 1);
    EXPECT(q && q->has_current() && (q->current()->flags & kOrderCopy80) != 0);
    EXPECT(goc::game::replay_state_hash(twin) == goc::game::replay_state_hash(w));
}

// The street stop 0x70D680 (id 18): a fresh order (0x566900: kind 0, the place (-1, -1) by
// 0x606340) with +8 |= 2 | 0x10 | 0x100 goes through 0x6DA370 like the verbs. 0x6DA6D0 snaps a
// kind-0 copy's place (0x40681B = 0x608B00 @0x6DBAB2-@0x6DBAB5, the words read signed), so the
// new leader's copy is a GoTo whose place is the street spot nearest the map's corner, and the
// men's own orders are gone. Teamsched r21: the copy keeps flag 0x100,
// so the leader's exec 0x4CB870 runs its phase-0 back-off arm and overwrites that place with
// a point 15 cells off, never walking the corner (kOrderFleeHost; teamsched21_street_stop_leader_backs_off_
// instead_of_walking_the_corner_spot): the order's place stays the snapped data this test pins.
// A pool hood alone takes nothing.
GOC_TEST(teamsched_street_stop_sends_the_leader_to_the_corner_spot) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    TsStreet s;
    if (!ts_street_stage(w, s)) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (const std::uint32_t m1 : {s.a, s.b, s.p}) {
        Order go;
        go.kind = OrderKind::GoTo;
        go.dest_col = all[m1 - 1].fine_col;
        go.dest_row = static_cast<std::uint16_t>(all[m1 - 1].fine_row + 3);
        w.orders().assign(m1 - 1, go);
    }
    goc::game::SimCommands sc(w);
    goc::game::CommandLog log;
    sc.set_log(&log);
    goc::game::StreetStopCmd only_p;
    only_p.men = {s.p - 1};
    EXPECT(!sc.street_stop(only_p).ok);
    const OrderQueue* pq = w.orders().queue(s.p - 1);
    EXPECT(pq && pq->has_current() && (pq->current()->flags & kOrderCopy80) == 0);
    goc::game::StreetStopCmd c;
    c.men = {s.a - 1, s.b - 1};
    EXPECT(sc.street_stop(c).ok);
    EXPECT_EQ(log.records().size(), 2u);
    if (log.records().size() == 2) {
        EXPECT(log.records()[1].id == goc::game::CmdId::StopUnit);
        EXPECT(std::holds_alternative<goc::game::StreetStopCmd>(log.records()[1].payload));
    }
    MovementSystem::SpotRing want;
    want.col = -1;
    want.row = -1;
    goc::core::DefaultRng rng(7);
    w.movement().spot_ring_snap(want, rng);
    const OrderQueue* hq = w.orders().queue(s.hi() - 1);
    EXPECT(hq && hq->has_current());
    if (!hq || !hq->has_current()) return;
    const Order& o = *hq->current();
    EXPECT(o.kind == OrderKind::GoTo);
    const std::uint32_t want_flags =
        kOrderCopy80 | kOrderAggressive | kOrderPlanned | kOrderNoDistract | kOrderFleeHost;
    EXPECT_EQ(o.flags & want_flags, want_flags);
    EXPECT_EQ(static_cast<int>(o.dest_col), want.col);
    EXPECT_EQ(static_cast<int>(o.dest_row), want.row);
    EXPECT(want.col >= 0 && want.col < 20 && want.row >= 0 && want.row < 20);
    EXPECT_EQ(all[s.lo() - 1].squad_leader1, s.hi());
    std::printf("  stop: leader #%u GoTo (%d, %d) flags %#x\n", s.hi() - 1, o.dest_col,
                o.dest_row, o.flags);
}

// ---- Round 9: P6, the list-less 0x4DC340 meeting, the gate ----

namespace {

// Scene1's gang-0 lieutenant (team1) with men a, b on his +0xBC and a meeting opened on him
// (0x6DA6D0's 0x5214F0) holding all three on list A; team1 in mode 1 with no order. `a` holds a
// booked Collect with a GoTo pending behind it; b holds nothing.
struct TsMeet {
    std::uint32_t team1 = 0, a = 0, b = 0, id = 0;
};
bool ts_meet_stage(World& w, TsMeet& s) {
    using namespace goc::core;
    w.reanchor_systems();
    const auto men = ts_team_men(w, s.team1, 2);
    if (men.size() != 2 || s.team1 == 0) return false;
    s.a = std::min(men[0], men[1]);
    s.b = std::max(men[0], men[1]);
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    for (std::size_t k = 0; k < all.size(); ++k)   // his +0x114 is a and b only
        if (all[k].kind == EntityKind::Person && all[k].head_index1 == s.team1)
            all[k].head_index1 = 0;
    all[s.a - 1].head_index1 = s.team1;
    all[s.b - 1].head_index1 = s.team1;
    w.meetings().purge_week();
    w.orders().clear(s.team1 - 1);
    DefaultRng rng(23);
    s.id = w.meetings().open(0, s.team1, {}, ents, w.movement(), rng);
    for (const std::uint32_t m1 : {s.a, s.b, s.team1}) w.meetings().add_member(s.id, m1);
    all[s.team1 - 1].week_order_mode = kModeStreetOrder;
    Order c = ts_collect(kOrderReport);
    c.dest_col = all[s.a - 1].fine_col;
    c.dest_row = all[s.a - 1].fine_row;
    w.orders().assign(s.a - 1, c);
    Order p;
    p.kind = OrderKind::GoTo;
    p.dest_col = all[s.a - 1].fine_col;
    p.dest_row = static_cast<std::uint16_t>(all[s.a - 1].fine_row + 2);
    w.orders().assign(s.a - 1, p);
    return s.id != 0;
}

}  // namespace

// P6: 0x4C3DD0 case 1 deals every walker's place off the meeting's own
// ring (0x404656 -> 0x60BAB0 on meeting+4): the leader's first (@0x4C4E1D), then each +0x114
// man's (@0x4C4ECB), the ring kept stepped between draws. The leader gets a new order (kind 0,
// 0x20 | 0x80 | 0x10, the walk). A man's CURRENT order is re-made in place (@0x4C4EAA-@0x4C4EF2:
// goals cleared, Stop(1, 0), the place, kind 0, |= 0x10, the walk over it) - its other flags kept
// - and his pending queue stays; a man with no order gets a new one. Was (P6 reduction):
// the leader to the anchor, each man's queue cleared and a GoTo to a +-1 jitter of it.
GOC_TEST(teamsched_meeting_walk_deals_ring_spots_and_keeps_the_mans_pending) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    TsMeet s;
    if (!ts_meet_stage(w, s)) return;
    const Meeting* m0 = w.meetings().find(s.id);
    EXPECT(m0 != nullptr);
    if (!m0) return;
    // The draws the pump's walk makes (a pin's pump passes no stream: a local DefaultRng(0)).
    MovementSystem::SpotRing ring = m0->ring;
    EXPECT_EQ(ring.side, 0);
    EXPECT_EQ(ring.axis, 0);
    DefaultRng want_rng(0);
    int sc[3], sr[3], sx[3], sy[3];
    for (int k = 0; k < 3; ++k) w.movement().spot_ring_next(ring, want_rng, sc[k], sr[k], sx[k], sy[k]);
    ts_pump_meetings(w, 1);
    const auto& all = w.entities().all();
    EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode),
              static_cast<int>(kModeGoingToMeeting));
    const OrderQueue* lq = w.orders().queue(s.team1 - 1);
    const OrderQueue* aq = w.orders().queue(s.a - 1);
    const OrderQueue* bq = w.orders().queue(s.b - 1);
    EXPECT(lq && lq->has_current() && aq && aq->has_current() && bq && bq->has_current());
    if (!lq || !lq->has_current() || !aq || !aq->has_current() || !bq || !bq->has_current()) return;
    const Order& lo = *lq->current();
    EXPECT(lo.kind == OrderKind::GoTo);
    EXPECT_EQ(static_cast<int>(lo.dest_col), sc[0]);
    EXPECT_EQ(static_cast<int>(lo.dest_row), sr[0]);
    EXPECT_EQ(static_cast<int>(lo.dest_sub_x), sx[0]);
    EXPECT_EQ(static_cast<int>(lo.dest_sub_y), sy[0]);
    EXPECT_EQ(lo.flags & (kOrderReport | kOrderCopy80 | kOrderPlanned | kOrderMeetWalk |
                          kOrderMeetStop),
              static_cast<std::uint32_t>(kOrderReport | kOrderCopy80 | kOrderPlanned |
                                         kOrderMeetWalk));
    // a: his own Collect re-made in place (its 0x20 kept), the GoTo still pending behind it.
    const Order& ao = *aq->current();
    EXPECT(ao.kind == OrderKind::GoTo);
    EXPECT_EQ(static_cast<int>(ao.dest_col), sc[1]);
    EXPECT_EQ(static_cast<int>(ao.dest_row), sr[1]);
    EXPECT_EQ(ao.flags & (kOrderReport | kOrderPlanned | kOrderMeetStop | kOrderMeetWalk),
              static_cast<std::uint32_t>(kOrderReport | kOrderPlanned | kOrderMeetStop |
                                         kOrderMeetWalk));
    EXPECT_EQ(aq->pending_count(), 1u);
    if (aq->pending_count() == 1)
        EXPECT_EQ(static_cast<int>(aq->pending().front().dest_row),
                  static_cast<int>(all[s.a - 1].fine_row + 2));
    // b: a new record with the Stop and the walk.
    const Order& bo = *bq->current();
    EXPECT(bo.kind == OrderKind::GoTo);
    EXPECT_EQ(static_cast<int>(bo.dest_col), sc[2]);
    EXPECT_EQ(static_cast<int>(bo.dest_row), sr[2]);
    EXPECT_EQ(bo.flags & (kOrderReport | kOrderMeetStop | kOrderMeetWalk),
              static_cast<std::uint32_t>(kOrderMeetStop | kOrderMeetWalk));
    // The meeting's ring is the stepped one.
    const Meeting* m1 = w.meetings().find(s.id);
    EXPECT(m1 != nullptr);
    if (m1) {
        EXPECT_EQ(m1->ring.col, ring.col);
        EXPECT_EQ(m1->ring.row, ring.row);
        EXPECT_EQ(static_cast<int>(m1->ring.sx), static_cast<int>(ring.sx));
        EXPECT_EQ(static_cast<int>(m1->ring.sy), static_cast<int>(ring.sy));
        EXPECT_EQ(m1->ring.side, ring.side);
        EXPECT_EQ(m1->ring.axis, ring.axis);
    }
    std::printf("  spots (%d,%d) (%d,%d) (%d,%d); a pending %zu\n", sc[0], sr[0], sc[1], sr[1],
                sc[2], sr[2], aq->pending_count());
}

// P6 / step 1: a walker's walk ends on 0x4C3DD0 case 1's Stop(1, 0). A hood (0x6F22D0
// runs goals only) stands on it with his order alive and his pending untouched; 0x4C5F70 counts
// a man whose top goal is that wait-byte Stop as gathered, and one still walking as not. A class
// 28 / 31 walker's Stop ends once his own vt+0xD0 holds (0x4C3DD0's goal-1 arm): his
// order goes on to its exec. A squad copy (0x4D7B90) goes over the wait (@0x4D7BD2: his +0x54
// reused), so the wait never comes back from his pending.
GOC_TEST(teamsched_meeting_stop_holds_the_hood_and_gates_the_squad) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 2);
    if (men.size() != 2 || team1 == 0) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    const std::uint32_t h = men[0], g = men[1];   // h a hood, g made a class 28
    all[g - 1].raw_tag = 28;
    all[g - 1].type_index = 28;
    all[g - 1].head_index1 = 0;
    w.orders().clear(team1 - 1);
    Order pend;
    pend.kind = OrderKind::GoTo;
    pend.dest_col = all[h - 1].fine_col;
    pend.dest_row = static_cast<std::uint16_t>(all[h - 1].fine_row + 2);
    w.orders().assign(h - 1, pend);   // becomes current, then re-made: no pending
    w.orders().assign(h - 1, pend);   // pending behind it
    for (const std::uint32_t m1 : {h, g})
        w.orders().meeting_walk_4C3DD0(m1 - 1, false, all[m1 - 1].fine_col,
                                       all[m1 - 1].fine_row, 48, 48, w.movement());
    // The leader's squad: h (the recode's +0x114 for the gate).
    all[team1 - 1].squad = {h};
    all[h - 1].squad_leader1 = team1;
    EXPECT(!w.orders().squad_gathered(all[team1 - 1]));   // the walk is on top
    int stop_at = -1, g_off = -1;
    // gaps1to1 r4: 200 -> 600 ticks, the walk out of the HQ cell to its
    // door (0x564060 L74's 0x565120) before the meeting walk.
    for (int t = 0; t < 600; ++t) {
        w.advance(w.scheduler().tick_seconds());
        const OrderQueue* hq = w.orders().queue(h - 1);
        const OrderQueue* gq = w.orders().queue(g - 1);
        if (stop_at < 0 && hq && hq->has_current() &&
            (hq->current()->flags & (kOrderMeetStop | kOrderMeetWalk)) == kOrderMeetStop)
            stop_at = t;
        if (g_off < 0 && (!gq || !gq->has_current() ||
                          (gq->current()->flags & kOrderMeetStop) == 0))
            g_off = t;
    }
    EXPECT(stop_at >= 0);
    const OrderQueue* hq = w.orders().queue(h - 1);
    EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::GoTo &&
           (hq->current()->flags & kOrderMeetStop) != 0);
    EXPECT(hq && hq->pending_count() == 1);
    EXPECT(w.orders().squad_gathered(all[team1 - 1]));   // the wait-byte Stop on top
    EXPECT(g_off >= 0);   // the class 28's Stop ended (no +0x114: his gate holds)
    // The leader's next order is copied over the wait (0x4D7B90).
    w.orders().clear(team1 - 1);
    Order lead = ts_collect(kOrderReport);
    lead.dest_col = all[team1 - 1].fine_col;
    lead.dest_row = all[team1 - 1].fine_row;
    w.orders().assign(team1 - 1, lead);
    all[team1 - 1].squad.clear();
    all[h - 1].squad_leader1 = 0;
    w.orders().form_squad(team1 - 1, {h}, ents);
    hq = w.orders().queue(h - 1);
    EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::CollectProtection);
    EXPECT(hq && hq->pending_count() == 1);
    if (hq && hq->pending_count() == 1)
        EXPECT((hq->pending().front().flags & kOrderMeetStop) == 0);
    std::printf("  hood on the Stop at %d, class 28 off it at %d\n", stop_at, g_off);
}

// GOCS v262 (placeholder): each meeting's ring and its listing round-trip.
GOC_TEST(teamsched_gocs274_meeting_ring_round_trip) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    TsMeet s;
    if (!ts_meet_stage(w, s)) return;
    ts_pump_meetings(w, 1);   // the walk steps the ring
    const Meeting* m = w.meetings().find(s.id);
    EXPECT(m != nullptr);
    if (!m) return;
    const MovementSystem::SpotRing ring = m->ring;
    EXPECT(ring.side != 0);
    const fs::path p = goctest::temp_fixture("goc_teamsched_gocs274");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World r;
    EXPECT(r.load(*secs));
    EXPECT(load_world_state(r, "Scene1", p.string()));
    const Meeting* rm = r.meetings().find(s.id);
    EXPECT(rm != nullptr);
    if (rm) {
        EXPECT_EQ(rm->ring.col, ring.col);
        EXPECT_EQ(rm->ring.row, ring.row);
        EXPECT_EQ(static_cast<int>(rm->ring.sx), static_cast<int>(ring.sx));
        EXPECT_EQ(static_cast<int>(rm->ring.sy), static_cast<int>(ring.sy));
        EXPECT_EQ(rm->ring.count, ring.count);
        EXPECT_EQ(rm->ring.side, ring.side);
        EXPECT_EQ(rm->ring.axis, ring.axis);
        EXPECT_EQ(rm->ring.dir, ring.dir);
        EXPECT(rm->listed);
    }
    const OrderQueue* aq = r.orders().queue(s.a - 1);
    EXPECT(aq && aq->has_current() &&
           (aq->current()->flags & (kOrderMeetStop | kOrderMeetWalk)) ==
               static_cast<std::uint32_t>(kOrderMeetStop | kOrderMeetWalk));
    std::error_code ec;
    fs::remove(p, ec);
    EXPECT_EQ(goc::core::current_save_version(), 308u);   // teamsched r9 v262; fightgroup r11 v263; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
}

// (teamsched round 10): 0x4C3DD0 case 2 (@0x4C4F7D-@0x4C4FE0) on a
// leader in mode 2 with no +0x54: mode 3, the check-in (meeting vt+0xC), then a NEW 0x70 at +0x54,
// kind 4, 0x568870 case 4's Stop(1, 0); his pending +0x88 and his +0x114 are not touched; vt+0xC8
// (0x4D7B90, .rdata 0x77F028 / 0x77E910) copies it over each +0x114 man's +0x54 (0x568CF0), his
// pending kept. Then 0x522EA0's finish frees the host's +0x54 and ASSIGNS his +0x88 the meeting's
// list (0x569660: the old nodes freed). Was: the arrival's whole queue cleared and his squad
// links dissolved at the check-in; his men walked on.
GOC_TEST(teamsched_meeting_check_in_keeps_the_queue_and_copies_the_wait) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    TsMeet s;
    if (!ts_meet_stage(w, s)) return;
    ts_pump_meetings(w, 1);   // case 1: the walk
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    // A record booked to him on the way (behind the walk), then his walk ends (+0x54 gone).
    Order late;
    late.kind = OrderKind::GoTo;
    late.flags = kOrderReport;
    late.dest_col = all[s.team1 - 1].fine_col;
    late.dest_row = static_cast<std::uint16_t>(all[s.team1 - 1].fine_row + 3);
    w.orders().assign(s.team1 - 1, late);
    w.orders().delete_current(s.team1 - 1);
    ts_pump_meetings(w, 1);   // case 2
    EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode),
              static_cast<int>(kModeAtMeeting));
    const OrderQueue* lq = w.orders().queue(s.team1 - 1);
    EXPECT(lq && lq->has_current());
    if (!lq || !lq->has_current()) return;
    const Order lo = *lq->current();
    EXPECT(lo.kind == OrderKind::Stand);
    EXPECT_EQ(lo.flags & (kOrderReport | kOrderMeetStop | kOrderMeetWalk),
              static_cast<std::uint32_t>(kOrderMeetStop));
    EXPECT_EQ(lq->pending_count(), 1u);   // his +0x88 kept
    for (const std::uint32_t m1 : {s.a, s.b}) {
        const OrderQueue* q = w.orders().queue(m1 - 1);
        EXPECT(q && q->has_current() && q->current()->kind == OrderKind::Stand &&
               q->current()->serial == lo.serial &&
               (q->current()->flags & kOrderMeetStop) != 0);
        EXPECT_EQ(all[m1 - 1].head_index1, s.team1);   // his +0x114 kept
    }
    const OrderQueue* aq = w.orders().queue(s.a - 1);
    EXPECT(aq && aq->pending_count() == 1u);   // a's own GoTo still behind the copy
    // 0x4C5F70: kind 4 everywhere - gathered.
    all[s.team1 - 1].squad = {s.a, s.b};
    all[s.a - 1].squad_leader1 = s.team1;
    all[s.b - 1].squad_leader1 = s.team1;
    EXPECT(w.orders().squad_gathered(all[s.team1 - 1]));
    all[s.team1 - 1].squad.clear();
    all[s.a - 1].squad_leader1 = 0;
    all[s.b - 1].squad_leader1 = 0;
    // The finish (list A empty: his men left it with his check-in).
    ts_pump_meetings(w, 40);
    EXPECT(w.meetings().find(s.id) == nullptr);
    lq = w.orders().queue(s.team1 - 1);
    EXPECT(!lq || (!lq->has_current() && lq->pending_count() == 0));
    EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
    const OrderQueue* bq = w.orders().queue(s.b - 1);
    EXPECT(bq && bq->has_current() && bq->current()->kind == OrderKind::Stand);   // copies stay
    std::printf("  leader Stand serial %u, pending %zu at the check-in\n",
                static_cast<unsigned>(lo.serial), static_cast<std::size_t>(1));
}

// With Fix original bugs on: an order given to the leader while he waits for his crew takes the
// wait's place at once (SimCommands::route_order clears, then assigns), so it is his current order when
// the meeting ends. He goes on with it and the meeting's own list follows. Off: the finish wipes it.
GOC_TEST(fixes_meeting_end_keeps_the_leaders_new_order) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    for (const bool fixes : {false, true}) {
        for (const bool behind : {false, true}) {   // behind: the order waits behind the leader's Stop
            World w;
            EXPECT(w.load(*secs));
            w.set_fix_original_bugs(fixes);
            TsMeet s;
            if (!ts_meet_stage(w, s)) return;
            ts_pump_meetings(w, 1);
            auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
            w.orders().delete_current(s.team1 - 1);   // his walk ends
            ts_pump_meetings(w, 1);                   // he waits
            Meeting* m = w.meetings().find(s.id);
            EXPECT(m != nullptr);
            if (!m) return;
            Order booked = ts_collect(kOrderReport);   // what the meeting is about
            booked.dest_col = all[s.team1 - 1].fine_col;
            booked.dest_row = all[s.team1 - 1].fine_row;
            booked.crew = 1;
            m->captured.push_back({s.team1, booked});
            Order mine;
            mine.kind = OrderKind::GoTo;
            mine.dest_col = static_cast<std::uint16_t>(all[s.team1 - 1].fine_col + 1);
            mine.dest_row = static_cast<std::uint16_t>(all[s.team1 - 1].fine_row + 4);
            if (!behind) w.orders().clear(s.team1 - 1);
            w.orders().assign(s.team1 - 1, mine);
            ts_pump_meetings(w, 40);
            EXPECT(w.meetings().find(s.id) == nullptr);
            const OrderQueue* q = w.orders().queue(s.team1 - 1);
            EXPECT(q && q->has_current());
            if (!q || !q->has_current()) continue;
            std::printf("  fixes %d, %s: now %s, %zu waiting\n", fixes ? 1 : 0,
                        behind ? "behind the wait" : "over the wait", order_name(q->current()->kind),
                        q->pending_count());
            const auto is_mine = [&](const Order& o) {
                return o.kind == OrderKind::GoTo && o.dest_row == mine.dest_row &&
                       (o.flags & (kOrderMeetStop | kOrderMeetWalk)) == 0;
            };
            if (!fixes) {   // retail: the list replaces everything he had
                EXPECT(q->current()->kind == OrderKind::CollectProtection);
                EXPECT_EQ(q->pending_count(), 0u);
            } else if (behind) {
                EXPECT(q->current()->kind == OrderKind::CollectProtection);
                EXPECT(q->pending_count() == 1 && is_mine(q->pending().front()));
            } else {
                EXPECT(is_mine(*q->current()));
                EXPECT(q->pending_count() == 1 &&
                       q->pending().front().kind == OrderKind::CollectProtection);
            }
            EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
        }
    }
}

// Teamsched round 10: 0x4C3DD0 case 3 (@0x4C4FF2-@0x4C5043): a class 28 / 31 man in mode 3 with
// no +0x54 (his meeting not done) takes the kind-4 order over Stop(1, 0) again, and its copy goes
// over his +0x114. Was: not made (he stood with no order).
GOC_TEST(teamsched_meeting_case3_remakes_the_idle_wait) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    TsMeet s;
    if (!ts_meet_stage(w, s)) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    // Mode 3 with no order, his meeting live; b no order, a his own.
    all[s.team1 - 1].week_order_mode = kModeAtMeeting;
    w.orders().clear(s.team1 - 1);
    w.orders().clear(s.b - 1);
    ts_pump_meetings(w, 1);
    const OrderQueue* lq = w.orders().queue(s.team1 - 1);
    EXPECT(lq && lq->has_current() && lq->current()->kind == OrderKind::Stand &&
           (lq->current()->flags & kOrderMeetStop) != 0);
    const OrderQueue* aq = w.orders().queue(s.a - 1);
    const OrderQueue* bq = w.orders().queue(s.b - 1);
    EXPECT(aq && aq->has_current() && aq->current()->kind == OrderKind::Stand);
    EXPECT(aq && aq->pending_count() == 1u);
    EXPECT(bq && bq->has_current() && bq->current()->kind == OrderKind::Stand);
    // His meeting gone with his kind-4 order on: his pending goes (to +0x140, not
    // kept), the record is re-made kind 16 to the gang's base spot, the mode cleared.
    Order late;
    late.kind = OrderKind::GoTo;
    late.dest_col = all[s.team1 - 1].fine_col;
    late.dest_row = all[s.team1 - 1].fine_row;
    w.orders().assign(s.team1 - 1, late);
    w.meetings().purge_week();
    ts_pump_meetings(w, 1);
    lq = w.orders().queue(s.team1 - 1);
    EXPECT(lq && lq->has_current() && lq->current()->kind == OrderKind::ReturnToBase &&
           (lq->current()->flags & kOrderMeetStop) == 0);
    EXPECT(lq && lq->pending_count() == 0u);
    EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
    // No meeting and no order: case 3 is not reached (drops the mode).
    all[s.team1 - 1].week_order_mode = kModeAtMeeting;
    w.orders().clear(s.team1 - 1);
    ts_pump_meetings(w, 1);
    lq = w.orders().queue(s.team1 - 1);
    EXPECT(!lq || !lq->has_current());
    EXPECT_EQ(static_cast<int>(all[s.team1 - 1].week_order_mode), static_cast<int>(kModeNormal));
}

// Teamsched round 16: the vt+0x80 calls of 0x4C3DD0 case 2 / 3 draw. 0x4D7B90 (vt+0xC8) calls each
// live man's vt+0x80 after the copy (@0x4D7C20), and the case calls the arrival's own after
// vt+0xC8 (@0x4C4FDA / @0x4C503D); each holds a +0x54 under a Stop, so 0x6F65C0 -> 0x5D7110 draws
// rand(0x296) once (L86). Was: no draw at either, the stream one draw per man short.
GOC_TEST(teamsched_meeting_stand_draws_each_vt80) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    TsMeet s;
    if (!ts_meet_stage(w, s)) return;
    struct CountRng final : IRng {
        std::uint32_t next_u32() override {
            ++draws;
            return 0;
        }
        void seed(std::uint32_t) override {}
        int draws = 0;
    } rng;
    w.orders().clear(s.team1 - 1);
    w.orders().clear(s.a - 1);
    w.orders().clear(s.b - 1);
    w.orders().meeting_stand_4C3DD0(s.team1 - 1, {s.a, s.b}, w.movement(), rng);
    EXPECT_EQ(rng.draws, 3);   // a, b, then the arrival
    w.orders().meeting_stand_4C3DD0(s.team1 - 1, {s.a}, w.movement(), rng);
    EXPECT_EQ(rng.draws, 5);
}

// Teamsched round 10 (the r9 politics question): 0x48FF60 seats a crew order's man by taking him
// OFF the team's +0x1A0 (0x40600A on team+0x1A0 @0x491341) and onto the row head's +0x114
// (0x40385F @0x491353, +0xBC := the head @0x491362). The recode's form_squad writes head_index1
// and keeps crew_leader_index1, so the list walk (0x632940 / 0x631830's sequence) must walk a
// seated man under his head only. Was: under both (+0x1A0 and the head's +0x114).
GOC_TEST(teamsched_seated_man_leaves_the_team_walk) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::uint32_t team1 = 0;
    const auto men = ts_team_men(w, team1, 3);
    if (men.size() != 3 || team1 == 0) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    const auto count = [&](std::uint32_t m1) {
        const std::vector<std::size_t> seq = w.gang_list_sequence(0);
        return static_cast<int>(std::count(seq.begin(), seq.end(), m1 - 1));
    };
    for (const std::uint32_t m1 : men) all[m1 - 1].head_index1 = 0;
    const int before = count(men[0]);
    EXPECT_EQ(before, 1);   // on +0x1A0
    // Seated on the team record's own +0x114.
    Order lead = ts_collect(kOrderReport);
    lead.dest_col = all[team1 - 1].fine_col;
    lead.dest_row = all[team1 - 1].fine_row;
    w.orders().clear(team1 - 1);
    w.orders().assign(team1 - 1, lead);
    w.orders().form_squad(team1 - 1, {men[0]}, ents);
    EXPECT_EQ(all[men[0] - 1].head_index1, team1);
    EXPECT_EQ(count(men[0]), 1);
    // Seated on a +0x1C0 head of the team (class 28, his +0xC0 the team).
    const std::uint32_t h1 = men[1];
    all[h1 - 1].raw_tag = 28;
    all[h1 - 1].type_index = 28;
    all[h1 - 1].head_index1 = 0;
    all[men[2] - 1].head_index1 = h1;
    EXPECT_EQ(count(h1), 1);
    EXPECT_EQ(count(men[2]), 1);
    std::printf("  seat x%d, head's man x%d\n", count(men[0]), count(men[2]));
}

// Teamsched round 10 (the muster listing; lane gaps1to1's finding): 0x6D5870 takes the AI team's
// lead off the pool +0x13C (@0x6D59A1-@0x6D5AF8) and appends the NEW 0x284 to the gang's +0xFC
// (0x402202 = 0x68BE60 with `lea ecx, [esi+0FCh]` @0x6D5B5C). A pool man who had carried an
// authored owner / second-list id (an earlier record, released to the pool by 0x6D6DA0 or the
// +0x1BC re-make) is a fresh record there: he is a +0xFC lieutenant, so 0x6DBFE0's walk reaches
// his records. Was: no list write; the recode's derived lists kept him off both by his old id.
GOC_TEST(teamsched_muster_lead_is_appended_to_the_fc_list) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    if (!w.scenario_extras().gang_detail.ok) {
        std::printf("  (no gang detail - skip)\n");
        return;
    }
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    // An AI gang's authored owner / second-list man, re-made a pool hood.
    std::size_t g = SIZE_MAX, lead = SIZE_MAX;
    for (std::size_t gi = 0; gi < w.gangs().size() && gi < 4 && lead == SIZE_MAX; ++gi) {
        if (w.gangs()[gi].human) continue;
        const auto& gd = w.scenario_extras().gang_detail.gangs[gi];
        std::vector<std::uint32_t> ids;
        for (const auto& m : gd.owners) ids.push_back(m.id);
        for (std::size_t k = gd.lieutenants_first; k < gd.lieutenants.size(); ++k)
            ids.push_back(gd.lieutenants[k].id);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(gi) &&
                e.source_section == 6 + static_cast<int>(gi) && e.on_map() &&
                std::find(ids.begin(), ids.end(), e.id) != ids.end()) {
                g = gi;
                lead = i;
                break;
            }
        }
    }
    if (lead == SIZE_MAX) {
        std::printf("  (no authored AI owner / second man - skip)\n");
        return;
    }
    std::vector<std::size_t> men = {lead};
    for (std::size_t i = 0; i < all.size() && men.size() < 2; ++i)
        if (i != lead && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == 29 && all[i].on_map())
            men.push_back(i);
    for (const std::size_t i : men) {
        all[i].raw_tag = 29;
        all[i].type_index = 29;
        all[i].crew_leader_index1 = 0;
        all[i].head_index1 = 0;
        all[i].second_list = false;
        w.orders().clear(i);
    }
    const auto lead1 = static_cast<std::uint32_t>(lead) + 1;
    w.gang_lists_mutable(g).pool.add(lead1);
    w.team_schedules_mutable().clear();
    w.debug_muster_ai_team(g, men, {}, 0);   // promoted first (0x6D5870)
    EXPECT_EQ(static_cast<int>(all[lead].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[lead].type_index), 31);
    EXPECT(all[lead].fc_listed);
    const std::vector<std::size_t> tabs = command_tabs(w, static_cast<int>(g), SIZE_MAX);
    EXPECT(std::find(tabs.begin(), tabs.end(), lead) != tabs.end());
    std::vector<std::size_t> fc, second;
    w.gang_lieutenant_lists(static_cast<int>(g), fc, second);
    EXPECT(std::find(fc.begin(), fc.end(), lead) != fc.end());
    EXPECT(w.gang_lists(g).lt_fc.contains(lead1));
    EXPECT(!w.gang_lists(g).pool.contains(lead1));
    // GOCS v265 (placeholder): the mark round-trips.
    const fs::path p = goctest::temp_fixture("goc_teamsched_gocs285");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World r;
    EXPECT(r.load(*secs));
    EXPECT(load_world_state(r, "Scene1", p.string()));
    EXPECT(r.entities().all()[lead].fc_listed);
    std::error_code ec;
    fs::remove(p, ec);
    EXPECT_EQ(goc::core::current_save_version(), 308u);   // teamsched r10 v265 (placeholder); bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    std::printf("  g%zu lead #%zu (id %u) on +0xFC\n", g, lead, all[lead].id);
}

// ---- steps 2-4 (teamsched round 11) -------------------------------------
namespace {

// A street line of 13 walkable cells (c..c+12, r) on Scene1, and the team's head with `n` hoods
// seated on his +0x114 (form_squad), every order cleared.
struct R11Squad {
    std::uint32_t head1 = 0;
    std::vector<std::uint32_t> men;
    int c = -1, r = -1;
};

bool r11_line(const World& w, int& c, int& r) {
    const auto& mv = w.movement();
    for (int row = 20; row < 140; ++row)
        for (int col = 20; col < 170; ++col) {
            bool ok = true;
            for (int k = 0; k <= 12 && ok; ++k) ok = mv.walkable(col + k, row);
            if (ok) {
                c = col;
                r = row;
                return true;
            }
        }
    return false;
}

void r11_put(World& w, std::uint32_t i1, int col, int row) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    Entity& e = all[i1 - 1];
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
    w.movement().reset_agent(i1 - 1);
}

R11Squad r11_squad(World& w, std::size_t n) {
    R11Squad q;
    // OFFICE-01 (1.6): the week's first tick runs every team's commit, which sets the row men down on the
    // team's start (0x48FF60). The staging comes after it, as a street order does in the game.
    w.advance(w.scheduler().tick_seconds());
    q.men = ts_team_men(w, q.head1, n);
    if (q.men.size() != n || q.head1 == 0 || !r11_line(w, q.c, q.r)) {
        q.men.clear();
        return q;
    }
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    w.meetings().purge_week();
    w.orders().clear(q.head1 - 1);
    all[q.head1 - 1].squad.clear();
    for (const std::uint32_t m1 : q.men) {
        w.orders().clear(m1 - 1);
        all[m1 - 1].squad.clear();
        all[m1 - 1].squad_leader1 = 0;
        all[m1 - 1].head_index1 = 0;
    }
    return q;
}

int r11_cheb(const Entity& a, int col, int row) {
    return std::max(std::abs(static_cast<int>(a.fine_col) - col),
                    std::abs(static_cast<int>(a.fine_row) - row));
}

bool r11_parked(const World& w, std::uint32_t m1) {
    const goc::core::OrderQueue* q = w.orders().queue(m1 - 1);
    return q && q->has_current() && q->current()->kind == OrderKind::Stand;
}

// The walk-family pin: the head's order of `kind` to (dc, dr), crew 3; man 0 `back` cells behind
// the head on the line, man 1 on the head's cell. Returns false when the setup fails.
struct R11Run {
    int park_at = -1, go_at = -1, at_end = -1, wait_seen = -1, done_at = -1;
    bool copy_to_end = false, men_left_behind = false;
};

R11Run r11_walk_family(World& w, const R11Squad& q, OrderKind kind, int hc, int dc, int dr,
                       int ticks) {
    R11Run out;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, hc, q.r);
    r11_put(w, a, q.c, q.r);
    r11_put(w, b, hc, q.r);
    Order o;
    o.kind = kind;
    o.crew = 3;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w.orders().assign(h - 1, o);
    w.orders().form_squad(h - 1, {a, b}, ents);
    for (int t = 0; t < ticks; ++t) {
        w.advance(w.scheduler().tick_seconds());
        const auto hv = w.orders().gather_view(h - 1);
        if (out.park_at < 0 && r11_parked(w, a) && r11_parked(w, b)) out.park_at = t;
        if (out.go_at < 0 && hv.gate_state == 1) {
            out.go_at = t;
            const auto av = w.orders().gather_view(a - 1);
            const auto bv = w.orders().gather_view(b - 1);
            out.copy_to_end = av.copy_walk && bv.copy_walk && av.copy_col == bv.copy_col &&
                              av.copy_row == bv.copy_row;
            out.men_left_behind = r11_cheb(all[a - 1], all[h - 1].fine_col,
                                           all[h - 1].fine_row) >= 2;
        }
        if (hv.gate_state == 2 && out.wait_seen < 0 && !r11_parked(w, a)) out.wait_seen = t;
        const goc::core::OrderQueue* hq = w.orders().queue(h - 1);
        const bool live = hq && hq->has_current() && hq->current()->kind == kind;
        if (out.at_end < 0 && r11_cheb(all[h - 1], dc, dr) <= 1) out.at_end = t;
        if (out.go_at >= 0 && !live) {
            out.done_at = t;
            break;
        }
    }
    return out;
}

}  // namespace

// 0x4CB870 (GoTo, kind 0): phase 0 reads vt+0xD0 (L212) after the unset-place exit and walks
// (0x401389 = 0x4C5810: 0x401B5E, then vt+0xC8 = 0x4D7B90 copies the order with its goals, the
// route re-rooted at each man by 0x565F00); phase 1 reads it again (L99) before the arrival,
// LABEL_39's Stop(1, 0) while it is closed. Each man's copy at the order set (0x4C8A70 L57)
// has no goals: 0x6F22D0 parks him at once (@0x6F6236: Stop(1, 0), kind 4). So the head leaves
// without gathering his men; they walk to the walk's end; the head stands there until the last
// of them has parked. Was: hold_for_squad walked the men to the head first.
GOC_TEST(teamsched_r11_goto_walks_at_once_and_waits_for_the_men_at_phase1) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) {
        std::printf("  (no squad / no street line - skip)\n");
        return;
    }
    const R11Run run = r11_walk_family(w, q, OrderKind::GoTo, q.c + 2, q.c + 5, q.r, 1500);
    EXPECT(run.park_at >= 0);
    EXPECT(run.go_at >= 0);
    EXPECT(run.park_at <= run.go_at);    // the gate opens on the parked copies
    EXPECT(run.go_at <= 4);              // no walk to the head first
    EXPECT(run.men_left_behind);
    EXPECT(run.copy_to_end);             // the copied walk: the head's walk end
    EXPECT(run.at_end >= 0);
    EXPECT(run.wait_seen >= 0);          // at the end, waiting on the gate (phase 1)
    EXPECT(run.done_at > run.wait_seen);
    const auto& all = w.entities().all();
    EXPECT(r11_cheb(all[q.men[0] - 1], q.c + 5, q.r) <= 1);   // the man came to the end
    std::printf("  parked %d, head off %d, at the end %d, waits %d, done %d\n", run.park_at,
                run.go_at, run.at_end, run.wait_seen, run.done_at);
}

// 0x4CED60 (Return to Base, kind 0x10): the gate at phase 0 (L67, before the watch scatter L74)
// and at phase 1 (L58). The same copy and park as the GoTo.
GOC_TEST(teamsched_r11_return_to_base_gates_its_phases) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    // The first tick runs the weekly, whose commit now hands the orderless teams their
    // Return-to-Base (0x6D6860 @0x6D6A18); the squad is staged after it.
    w.advance(0.03);
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) return;
    const R11Run run =
        r11_walk_family(w, q, OrderKind::ReturnToBase, q.c + 2, q.c + 5, q.r, 1500);
    EXPECT(run.go_at >= 0 && run.go_at <= 4);
    EXPECT(run.men_left_behind);
    EXPECT(run.copy_to_end);
    EXPECT(run.wait_seen >= 0);
    EXPECT(run.done_at > run.wait_seen);
    std::printf("  head off %d, waits %d, done %d\n", run.go_at, run.wait_seen, run.done_at);
}

// 0x4CC070 Run (L143 / L63), 0x4CC470 Buy (L55 / L72), 0x4CE040 Deliver (L49 / L66), 0x4CCEF0
// Set Up (L186 / L75), 0x4CEB50 Work (L83 / L52): the same phase-0 gate and 0x4C5810 copy - the
// head leaves for the building's pavement point without first gathering his men, and each man's
// copy walks to the same point.
GOC_TEST(teamsched_r11_site_execs_leave_at_once_with_the_copied_walk) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    for (const OrderKind k : {OrderKind::RunBusiness, OrderKind::BuyPremises,
                              OrderKind::DeliverMoney, OrderKind::SetUpBusiness,
                              OrderKind::WorkAtBusiness}) {
        World w;
        EXPECT(w.load(*secs));
        w.reanchor_systems();
        const R11Squad q = r11_squad(w, 2);
        if (q.men.size() != 2) return;
        // A building beside the line's far end (its pavement point is on the line).
        int bc = -1, br = -1;
        for (int dr = -2; dr <= 2 && bc < 0; ++dr)
            for (int dc = -1; dc <= 1 && bc < 0; ++dc)
                if (w.movement().building_cell(q.c + 10 + dc, q.r + dr)) {
                    bc = q.c + 10 + dc;
                    br = q.r + dr;
                }
        if (bc < 0) {
            std::printf("  (no building by the line - skip)\n");
            return;
        }
        const R11Run run = r11_walk_family(w, q, k, q.c + 4, bc, br, 12);
        EXPECT(run.go_at >= 0 && run.go_at <= 4);
        EXPECT(run.men_left_behind);
        EXPECT(run.copy_to_end);
        std::printf("  kind %d: head off %d\n", static_cast<int>(k), run.go_at);
    }
}

// 0x4E2240 (the street dispatch's gather, 0x6DA6D0 L1244): Stop(1, 0) on the leader; a man
// within 96 px of him stops (parks), a man further off walks to the ring's next spot; the
// leader's Stop ends through 0x4C3DD0's goal-1 arm once his vt+0xD0 holds, and only then does
// his order's exec run (here a GoTo: its phase-0 gate passes and he walks).
GOC_TEST(teamsched_r11_street_dispatch_gathers_before_the_exec) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) return;
    auto& all = const_cast<EntityStore&>(w.entities()).all_mutable();
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, q.c + 6, q.r);
    r11_put(w, a, q.c + 4, q.r);   // 2 cells off: walks to a ring spot
    r11_put(w, b, q.c + 6, q.r);   // on his cell: stops
    all[a - 1].head_index1 = h;
    all[b - 1].head_index1 = h;
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(q.c + 12);
    go.dest_row = static_cast<std::uint16_t>(q.r);
    EXPECT_EQ(w.street_group_order(0, {a - 1, b - 1, h - 1}, go), 1);
    const auto hv = w.orders().gather_view(h - 1);
    EXPECT(hv.gather_stop);
    EXPECT_EQ(w.orders().walk_parents(h - 1)[0], 1);   // 0x4E2240 L30
    if (w.movement().quad_walkable(q.c + 6, q.r, 48, 48)) EXPECT_EQ(hv.gather_col, 0xFFFF);
    const auto av = w.orders().gather_view(a - 1);
    EXPECT(av.copy_walk);
    if (av.copy_walk) EXPECT(std::abs(static_cast<int>(av.copy_col) - (q.c + 6)) <= 3);
    EXPECT(r11_parked(w, b));
    // GOCS v268 (placeholder): the gather state round-trips.
    {
        const fs::path p = goctest::temp_fixture("goc_teamsched_gocs300");
        EXPECT(save_world_state(w, "Scene1", p.string()));
        World r;
        EXPECT(r.load(*secs));
        EXPECT(load_world_state(r, "Scene1", p.string()));
        const auto rh = r.orders().gather_view(h - 1);
        const auto ra = r.orders().gather_view(a - 1);
        EXPECT(rh.gather_stop);
        EXPECT_EQ(r.orders().walk_parents(h - 1)[0], 1);
        EXPECT_EQ(rh.gather_col, hv.gather_col);
        EXPECT(ra.copy_walk);
        EXPECT_EQ(ra.copy_col, av.copy_col);
        EXPECT_EQ(ra.copy_row, av.copy_row);
        std::error_code ec;
        fs::remove(p, ec);
        EXPECT_EQ(goc::core::current_save_version(), 308u);   // teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    }
    const int h0 = all[h - 1].fine_col;
    int a_parked = -1, released = -1, moved = -1;
    for (int t = 0; t < 1500; ++t) {
        w.advance(w.scheduler().tick_seconds());
        if (a_parked < 0 && r11_parked(w, a)) a_parked = t;
        if (released < 0 && !w.orders().gather_view(h - 1).gather_stop) released = t;
        if (moved < 0 && all[h - 1].fine_col != h0) moved = t;
        if (moved >= 0) break;
    }
    EXPECT(a_parked >= 0);
    EXPECT(released >= a_parked);   // the Stop holds until the gate does
    EXPECT(moved >= released);
    std::printf("  man parked %d, leader's Stop ended %d, he moved %d\n", a_parked, released,
                moved);
}

// The pool walk for a pool man given a head by the street dispatch or the check-in: retail never
// takes him off the command's +0x13C. 0x6DA6D0's seat (@0x6DBA1C-@0x6DBA41) is
// 0x40600A with ecx = the group list (esi = a2), then 0x40385F onto the leader's +0x114 and +0xBC
// := him; 0x5226D0 case 29 (@0x522AF2-@0x522B07) is 0x40385F onto the host's +0x114
// and +0xBC with no removal at all. So the member walk meets him on +0x13C and again under his
// head's +0x114 (unlike 0x48FF60's seat, which takes him off the team's +0x1A0 first).
GOC_TEST(teamsched_r11_pool_man_seated_by_the_street_dispatch_stays_on_the_pool_walk) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::vector<std::size_t> fc, second;
    w.gang_lieutenant_lists(0, fc, second);
    const auto seq0 = w.gang_list_sequence(0);
    const auto& all = w.entities().all();
    std::size_t p = SIZE_MAX;
    for (const std::size_t i : seq0)
        if (all[i].raw_tag == 29 && all[i].crew_leader_index1 == 0 && all[i].head_index1 == 0 &&
            all[i].on_map()) {
            p = i;
            break;
        }
    if (fc.empty() || p == SIZE_MAX) {
        std::printf("  (no lieutenant / pool man - skip)\n");
        return;
    }
    const std::size_t lt = fc.front();
    const auto count = [](const std::vector<std::size_t>& v, std::size_t i) {
        return std::count(v.begin(), v.end(), i);
    };
    EXPECT_EQ(count(seq0, p), 1);
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = all[lt].fine_col;
    go.dest_row = all[lt].fine_row;
    w.meetings().purge_week();
    w.orders().clear(lt);
    w.orders().clear(p);
    // 0x6DA6D0 itself (the selection walk 0x6DA370 groups class-29 men by their +0xBC, so a
    // pool hood reaches a group only with a head): p first, the class-31 lieutenant takes it.
    const int heads = w.street_dispatch_6DA6D0(
                          0, {static_cast<std::uint32_t>(p + 1), static_cast<std::uint32_t>(lt + 1)},
                          go) != 0
                          ? 1
                          : 0;
    std::printf("  heads %d, +0xBC %u, class %d / %d\n", heads, all[p].head_index1,
                static_cast<int>(all[lt].raw_tag), static_cast<int>(all[lt].type_index));
    EXPECT_EQ(all[p].head_index1, static_cast<std::uint32_t>(lt + 1));
    EXPECT_EQ(all[p].crew_leader_index1, 0u);
    const auto seq1 = w.gang_list_sequence(0);
    EXPECT_EQ(count(seq1, p), 2);   // +0x13C and the leader's +0x114
    std::printf("  pool man #%zu under lieutenant #%zu: walked %d times\n", p, lt,
                static_cast<int>(count(seq1, p)));
}

// ---- round 12: the shared arm for the other execs ---------------------------------
namespace {

// A building cell beside the line's far end (its door point on the line), or false.
bool r12_building(const World& w, const R11Squad& q, int& bc, int& br) {
    for (int dr = -2; dr <= 2; ++dr)
        for (int dc = -1; dc <= 1; ++dc)
            if (w.movement().building_cell(q.c + 10 + dc, q.r + dr)) {
                bc = q.c + 10 + dc;
                br = q.r + dr;
                return true;
            }
    return false;
}

}  // namespace

// 0x4CBD00 (Guard, kind 1): phase 0 reads vt+0xD0 (L154) before the walk L170 (0x401389 =
// 0x4C5810: the walk, then vt+0xC8 copies it to the men), phase 1 reads it once the walk is
// spent (L79), LABEL_30's Stop(1, 0) while closed. Was: hold_for_squad walked the men to the
// head before he left.
GOC_TEST(teamsched_r12_guard_gates_both_phases_with_the_copied_walk) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) {
        std::printf("  (no squad / no street line - skip)\n");
        return;
    }
    const R11Run run =
        r11_walk_family(w, q, OrderKind::GuardLocation, q.c + 2, q.c + 5, q.r, 1500);
    EXPECT(run.go_at >= 0 && run.go_at <= 4);   // no walk to the head first
    EXPECT(run.men_left_behind);
    EXPECT(run.copy_to_end);
    EXPECT(run.at_end >= 0);
    EXPECT(run.wait_seen >= 0);                 // on post, waiting on phase 1's gate
    const auto& all = w.entities().all();
    EXPECT(r11_cheb(all[q.men[0] - 1], q.c + 5, q.r) <= 1);   // the man came to the post
    EXPECT_EQ(w.orders().gather_view(q.head1 - 1).gate_state, 0);   // phase 1 passed
    std::printf("  head off %d, on post %d, waits %d\n", run.go_at, run.at_end, run.wait_seen);
}

// The door-point execs (0x4D2250 Raid L79 / L86 / L94, 0x4D3290 Smash L78 / L338 / L87, 0x4D3AB0
// Torch L83 / L411 / L92, 0x4D2950 Bomb L79 / L362 / L88): phase 0's vt+0xD0, then 0x4C5810's
// walk to the converted door point, copied to the men; the head leaves without first gathering
// his men and each man's copy walks to the head's walk end.
GOC_TEST(teamsched_r12_door_point_execs_copy_the_walk_to_the_men) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    for (const OrderKind k : {OrderKind::Raid, OrderKind::SmashUpBusiness,
                              OrderKind::TorchBusiness, OrderKind::BombBusiness}) {
        World w;
        EXPECT(w.load(*secs));
        w.reanchor_systems();
        const R11Squad q = r11_squad(w, 2);
        if (q.men.size() != 2) return;
        int bc = -1, br = -1;
        if (!r12_building(w, q, bc, br)) {
            std::printf("  (no building by the line - skip)\n");
            return;
        }
        const R11Run run = r11_walk_family(w, q, k, q.c + 4, bc, br, 12);
        EXPECT(run.go_at >= 0 && run.go_at <= 4);
        EXPECT(run.men_left_behind);
        EXPECT(run.copy_to_end);
        std::printf("  kind %d: head off %d\n", static_cast<int>(k), run.go_at);
    }
}

// The Raid's done bit (0x4D2250): with the bit set the order ends (0x4067D0) only when
// vt+0xD0 holds; otherwise the exec returns and the order waits, the bit kept. Here the bit is
// set while a man still walks his copied walk: the order stays until he has parked.
GOC_TEST(teamsched_r12_raid_done_bit_waits_for_the_men) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) return;
    int bc = -1, br = -1;
    if (!r12_building(w, q, bc, br)) {
        std::printf("  (no building by the line - skip)\n");
        return;
    }
    auto& ents = const_cast<EntityStore&>(w.entities());
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, q.c + 4, q.r);
    r11_put(w, a, q.c, q.r);
    r11_put(w, b, q.c + 4, q.r);
    Order o;
    o.kind = OrderKind::Raid;
    o.crew = 3;
    o.dest_col = static_cast<std::uint16_t>(bc);
    o.dest_row = static_cast<std::uint16_t>(br);
    w.orders().assign(h - 1, o);
    w.orders().form_squad(h - 1, {a, b}, ents);
    int copied = -1;
    for (int t = 0; t < 40 && copied < 0; ++t) {
        w.advance(w.scheduler().tick_seconds());
        if (w.orders().gather_view(h - 1).gate_state == 1 &&
            w.orders().gather_view(a - 1).copy_walk && !r11_parked(w, a))
            copied = t;
    }
    EXPECT(copied >= 0);
    if (copied < 0) return;
    Order* ho = w.orders().current_mutable(h - 1);
    EXPECT(ho != nullptr);
    if (!ho) return;
    ho->flags |= kOrderDone;
    int held = 0, ended = -1, a_parked = -1;
    for (int t = 0; t < 3000; ++t) {
        w.advance(w.scheduler().tick_seconds());
        const OrderQueue* hq = w.orders().queue(h - 1);
        const bool live = hq && hq->has_current() && hq->current()->kind == OrderKind::Raid;
        if (a_parked < 0 && r11_parked(w, a)) a_parked = t;
        if (!live) {
            ended = t;
            break;
        }
        if (a_parked < 0) ++held;
    }
    EXPECT(held > 0);            // the order outlived the bit while the man walked
    EXPECT(a_parked >= 0);
    EXPECT(ended >= a_parked);   // it ends once the gate holds
    std::printf("  held %d ticks, man parked %d, order ended %d\n", held, a_parked, ended);
}

// 0x4D6E40 (Kill, weapon codes 1 / 2 / 3 / 9 / 10: phase 0 L241 / copy L278) and 0x4D6060
// (Assault, the person arm: L252 / L326; a gunless Kill is retyped to it, @0x4D73F2, as this
// head is once the tick unarms him): phase 0 reads vt+0xD0, pushes the pursuit goal 0x401B77
// and copies it with vt+0xC8: each man's copy holds the pursuit on the same target (re-rooted
// at him by 0x565F00). The copied pursuit round-trips (GOCS v270, placeholder).
GOC_TEST(teamsched_r12_person_exec_copies_the_pursuit_goal_to_the_men) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    // 0x4D6E40 needs the hit tables (a world without them holds the Kill unrun).
    const auto combat = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    if (!combat) {
        std::printf("  (no hit tables - skip)\n");
        return;
    }
    w.set_combat_tables(&*combat);
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    // A target: an on-map person of no gang (a civilian), set down at the line's far end.
    std::uint32_t t1 = 0;
    for (std::size_t i = 0; i < all.size() && t1 == 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang < 0 && all[i].raw_tag >= 26 && all[i].raw_tag <= 27)
            t1 = static_cast<std::uint32_t>(i + 1);
    if (t1 == 0) {
        std::printf("  (no civilian - skip)\n");
        return;
    }
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, q.c + 2, q.r);
    r11_put(w, a, q.c, q.r);
    r11_put(w, b, q.c + 2, q.r);
    r11_put(w, t1, q.c + 12, q.r);
    w.orders().clear(t1 - 1);
    all[h - 1].weapon = 1;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.crew = 3;
    o.target_index1 = t1;
    o.target_id = all[t1 - 1].id;
    w.orders().assign(h - 1, o);
    w.orders().form_squad(h - 1, {a, b}, ents);
    int copied = -1;
    for (int t = 0; t < 40 && copied < 0; ++t) {
        w.advance(w.scheduler().tick_seconds());
        const auto av = w.orders().gather_view(a - 1);
        if (av.copy_walk && av.copy_target1 == t1) copied = t;
    }
    std::printf("  pursuit copied at %d (head kind %d)\n", copied,
                w.orders().queue(h - 1) && w.orders().queue(h - 1)->has_current()
                    ? static_cast<int>(w.orders().queue(h - 1)->current()->kind)
                    : -1);
    EXPECT(copied >= 0);
    if (copied < 0) return;
    const OrderQueue* hq = w.orders().queue(h - 1);
    EXPECT(hq && hq->has_current() && (hq->current()->kind == OrderKind::KillPerson ||
                                       hq->current()->kind == OrderKind::AssaultPerson));
    EXPECT_EQ(w.orders().gather_view(b - 1).copy_target1, t1);
    EXPECT_EQ(w.orders().walk_parents(b - 1)[0], 6);   // 0x4D7B90
    const fs::path p = goctest::temp_fixture("goc_teamsched_gocs320");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World r;
    EXPECT(r.load(*secs));
    EXPECT(load_world_state(r, "Scene1", p.string()));
    EXPECT_EQ(r.orders().gather_view(a - 1).copy_target1, w.orders().gather_view(a - 1).copy_target1);
    EXPECT_EQ(r.orders().walk_parents(b - 1)[0], 6);
    EXPECT_EQ(r.orders().gather_view(h - 1).gate_state, w.orders().gather_view(h - 1).gate_state);
    std::error_code ec;
    fs::remove(p, ec);
}

// 0x4C8A70 L57 copies every order set to the +0x114 men and 0x4C5F70 reads the list whatever
// the crew byte: a crew-1 GoTo of a head with men still copies its walk and gates phase 1 (the
// recode cloned and gated crew > 1 orders only).
GOC_TEST(teamsched_r12_crew_one_order_still_copies_and_gates) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, q.c + 2, q.r);
    r11_put(w, a, q.c, q.r);
    r11_put(w, b, q.c + 2, q.r);
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 1;
    o.dest_col = static_cast<std::uint16_t>(q.c + 6);
    o.dest_row = static_cast<std::uint16_t>(q.r);
    w.orders().assign(h - 1, o);
    w.orders().form_squad(h - 1, {a, b}, ents);
    bool copied = false, waited = false;
    for (int t = 0; t < 1500; ++t) {
        w.advance(w.scheduler().tick_seconds());
        if (w.orders().gather_view(a - 1).copy_walk) copied = true;
        if (w.orders().gather_view(h - 1).gate_state == 2) waited = true;
        const OrderQueue* hq = w.orders().queue(h - 1);
        if (!hq || !hq->has_current() || hq->current()->kind != OrderKind::GoTo) break;
    }
    EXPECT(copied);
    EXPECT(waited);
    std::printf("  copied %d, waited at phase 1 %d\n", copied ? 1 : 0, waited ? 1 : 0);
}

// 0x4CB0C0 (GuardPos, kind 0x1E; read in full): no vt+0xD0, no vt+0xC8. Phase 0 sets the target
// to his own position and, when vt+0xF4 = 0x4E2550 holds (he and every +0x114 man on a walkable
// quadrant or in a building), goes straight to phase 1 (LABEL_29): no ring, no walk for anyone.
GOC_TEST(teamsched_r12_guard_pos_rings_the_men_only_off_the_street) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    const R11Squad q = r11_squad(w, 2);
    if (q.men.size() != 2) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, q.c + 4, q.r);
    r11_put(w, a, q.c, q.r);
    r11_put(w, b, q.c + 8, q.r);
    Order o;
    o.kind = OrderKind::GuardPosition;
    o.crew = 3;
    o.dest_col = static_cast<std::uint16_t>(q.c + 12);   // not where he stands
    o.dest_row = static_cast<std::uint16_t>(q.r);
    w.orders().assign(h - 1, o);
    w.orders().form_squad(h - 1, {a, b}, ents);
    for (int t = 0; t < 20; ++t) w.advance(w.scheduler().tick_seconds());
    const OrderQueue* hq = w.orders().queue(h - 1);
    EXPECT(hq && hq->has_current() && hq->current()->kind == OrderKind::GuardPosition);
    if (!hq || !hq->has_current()) return;
    EXPECT_EQ(hq->current()->phase(), 1);
    EXPECT(hq->current()->dest_col != static_cast<std::uint16_t>(q.c + 12));   // not the old place
    // vt+0xF4 (0x4E2550) as retail reads it: 0x606450 or 0x6064C0 under each of the three.
    const auto& mv = w.movement();
    const auto stands = [&](int col) {
        return mv.quad_walkable(col, q.r, 48, 48) || mv.building_cell(col, q.r);
    };
    const bool held = stands(q.c + 4) && stands(q.c) && stands(q.c + 8);
    const auto av = w.orders().gather_view(a - 1);
    const auto bv = w.orders().gather_view(b - 1);
    std::printf("  vt+0xF4 %d: men's ring walks %d / %d\n", held ? 1 : 0, av.copy_walk ? 1 : 0,
                bv.copy_walk ? 1 : 0);
    if (held) {   // LABEL_29: nobody walks
        EXPECT(!av.copy_walk && !bv.copy_walk);
        EXPECT(r11_parked(w, a) && r11_parked(w, b));
    } else {      // the ring: each man walks to his own next spot
        EXPECT(av.copy_walk && bv.copy_walk);
        // (the ring's spots step 16 sub units: two men's spots may share a cell)
        EXPECT(std::abs(static_cast<int>(av.copy_col) - (q.c + 4)) <= 3);
        EXPECT(std::abs(static_cast<int>(bv.copy_col) - (q.c + 4)) <= 3);
    }
}

// ---- round 13: Bribe / Intimidate / Kidnap / Export on the shared arm ---------------
// 0x4D45B0 phase 0 reads vt+0xD0 (L217) and pushes the pursuit goal (0x401B77), which vt+0xC8
// copies to the men (L249); 0x4D1200's second machine reads it at L332 and copies its walk
// (L350). The four kinds no longer hold the head until the men stand at him (hold_for_squad).
GOC_TEST(teamsched_r13_kidnap_and_intimidate_copy_to_the_men_without_the_old_hold) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    for (const OrderKind kind : {OrderKind::Kidnap, OrderKind::IntimidatePerson}) {
        using namespace goc::core;
        World w;
        EXPECT(w.load(*secs));
        w.reanchor_systems();
        const R11Squad q = r11_squad(w, 2);
        if (q.men.size() != 2) return;
        auto& ents = const_cast<EntityStore&>(w.entities());
        auto& all = ents.all_mutable();
        std::uint32_t t1 = 0;
        for (std::size_t i = 0; i < all.size() && t1 == 0; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
                all[i].gang < 0 && all[i].raw_tag >= 26 && all[i].raw_tag <= 27)
                t1 = static_cast<std::uint32_t>(i + 1);
        if (t1 == 0) {
            std::printf("  (no target - skip)\n");
            return;
        }
        const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
        r11_put(w, h, q.c + 2, q.r);
        r11_put(w, a, q.c, q.r);
        r11_put(w, b, q.c + 2, q.r);
        r11_put(w, t1, q.c + 12, q.r);
        w.orders().clear(t1 - 1);
        Order o;
        o.kind = kind;
        o.crew = 3;
        o.target_index1 = t1;
        o.target_id = all[t1 - 1].id;
        w.orders().assign(h - 1, o);
        w.orders().form_squad(h - 1, {a, b}, ents);
        int copied = -1;
        for (int t = 0; t < 40 && copied < 0; ++t) {
            w.advance(w.scheduler().tick_seconds());
            if (w.orders().gather_view(a - 1).copy_walk) copied = t;
        }
        std::printf("  kind %d: walk copied at %d, +0x154 target %u\n", static_cast<int>(kind),
                    copied, w.orders().gather_view(a - 1).copy_target1);
        EXPECT(copied >= 0);
        if (copied < 0) return;
        EXPECT_EQ(w.orders().gather_view(b - 1).copy_walk, true);
        EXPECT_EQ(w.orders().gather_view(a - 1).copy_target1, kind == OrderKind::Kidnap ? t1 : 0u);
    }
}

GOC_TEST(r7_detail_pursuit_in_world) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    // 0x4D6E40 needs the hit tables (a world without them holds the Kill unrun).
    const auto combat = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    if (!combat) {
        std::printf("  (no hit tables - skip)\n");
        return;
    }
    w.set_combat_tables(&*combat);
    const R11Squad q = r11_squad(w, 2);
    EXPECT_EQ(q.men.size(), 2u);
    if (q.men.size() != 2) return;
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    // A target: an on-map person of no gang (a civilian), set down at the line's far end.
    std::uint32_t t1 = 0;
    for (std::size_t i = 0; i < all.size() && t1 == 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang < 0 && all[i].raw_tag >= 26 && all[i].raw_tag <= 27)
            t1 = static_cast<std::uint32_t>(i + 1);
    if (t1 == 0) {
        std::printf("  (no civilian - skip)\n");
        return;
    }
    const std::uint32_t h = q.head1, a = q.men[0], b = q.men[1];
    r11_put(w, h, q.c + 2, q.r);
    r11_put(w, a, q.c, q.r);
    r11_put(w, b, q.c + 2, q.r);
    r11_put(w, t1, q.c + 12, q.r);
    w.orders().clear(t1 - 1);
    all[h - 1].weapon = 1;
    Order o;
    o.kind = OrderKind::KillPerson;
    FbiDetailRec detail;
    detail.id = 0x80000001u;
    detail.raid = true;
    detail.bodies = {h, a, b};
    w.justice().fbi().details.push_back(detail);
    for (auto id : detail.bodies) {
        all[id - 1].raw_tag = id == h ? 20 : 19;
        all[id - 1].gang = -1;
        all[id - 1].squad.clear();
        w.orders().clear(id - 1);
    }
    o.flags = kOrderAutoIssued | kOrderFbiDetail;
    o.target_index1 = t1;
    o.target_id = all[t1 - 1].id;
    w.orders().assign(h - 1, o);
    constexpr auto flags = kOrderFbiDetail | kOrderSquadCopy | kOrderSquadPursuit;
    const auto received = [&](World& game, std::size_t id) {
        const Order* cur = game.orders().current_mutable(id - 1);
        return cur && cur->kind == OrderKind::KillPerson && (cur->flags & flags) == flags &&
               cur->target_index1 == t1;
    };
    for (int tick = 0; tick < 50 && !received(w, b); ++tick)
        w.advance(w.scheduler().tick_seconds());
    EXPECT(received(w, a));
    EXPECT(received(w, b));
    if (!received(w, a) || !received(w, b)) return;
    const fs::path p = goctest::temp_fixture("goc_detail_pursuit");
    EXPECT(save_world_state(w, "Scene1", p.string()));
    World restored;
    EXPECT(restored.load(*secs));
    EXPECT(load_world_state(restored, "Scene1", p.string()));
    EXPECT(received(restored, a));
    EXPECT(received(restored, b));
    const auto& saved = restored.justice().fbi().details;
    EXPECT(!saved.empty() && saved.back().bodies == detail.bodies);
    fs::remove(p);
}

// OFFICE-01 (GitHub #6 / #10): 0x48FF60 puts the men it picks on the start its timing used (0x499820: the HQ or
// an Office of the gang, setPos @0x491024 / @0x49113F / @0x4912D9 / @0x4914C2) before it hands their orders.
GOC_TEST(teamsched_the_week_starts_from_the_nearer_office) {
    const auto secs = ts_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    using namespace goc::core;
    World w;
    EXPECT(w.load(*secs));
    w.reanchor_systems();
    std::size_t g = 0;
    const auto men = ts_ai_men(w, g, 4);
    EXPECT_EQ(men.size(), 4u);
    if (men.size() != 4) return;
    GroupTimeTeam t;
    w.debug_fill_team_start(g, t);
    EXPECT(!t.offices.empty());
    if (t.offices.empty()) return;
    const auto [oc, orow] = t.offices.front();
    // Staging: the HQ point is another gang's, far off; the jobs are beside the Office.
    std::size_t far = SIZE_MAX;
    int best = 0;
    for (std::size_t k = 0; k < w.gangs().size(); ++k) {
        const int d = std::abs(static_cast<int>(w.gangs()[k].hq_col) - oc) +
                      std::abs(static_cast<int>(w.gangs()[k].hq_row) - orow);
        if (d > best) {
            best = d;
            far = k;
        }
    }
    EXPECT(best > 20);
    if (far == SIZE_MAX) return;
    auto& gd = const_cast<std::vector<GangDef>&>(w.gangs())[g];
    gd.hq_col = w.gangs()[far].hq_col;
    gd.hq_row = w.gangs()[far].hq_row;
    auto& mall = const_cast<EntityStore&>(w.entities()).all_mutable();
    for (const std::size_t i : men) {
        mall[i].fine_col = static_cast<std::uint16_t>(gd.hq_col);
        mall[i].fine_row = static_cast<std::uint16_t>(gd.hq_row);
    }
    const auto mk = [&](OrderKind k, int dc) {
        CapturedOrder c;
        c.order.kind = k;
        c.order.crew = 1;
        c.order.dest_col = static_cast<std::uint16_t>(oc + dc);
        c.order.dest_row = static_cast<std::uint16_t>(orow);
        return c;
    };
    w.team_schedules_mutable().clear();
    w.debug_muster_ai_team(g, men, {mk(OrderKind::Raid, 3), mk(OrderKind::DeliverMoney, 4)});
    const TeamSchedule* ts = nullptr;
    for (const TeamSchedule& s : w.team_schedules())
        if (s.head1 == static_cast<std::uint32_t>(men[0]) + 1) ts = &s;
    EXPECT(ts != nullptr);
    if (!ts) return;
    int out = 0;
    for (const auto& row : ts->rows) {
        if (row.man1 == 0) continue;
        const Entity& e = w.entities().all()[row.man1 - 1];
        std::printf("  #%u at (%u,%u), office (%d,%d), HQ (%u,%u)\n", row.man1 - 1, e.fine_col, e.fine_row, oc,
                    orow, gd.hq_col, gd.hq_row);
        EXPECT_EQ(static_cast<int>(e.fine_col), oc);
        EXPECT_EQ(static_cast<int>(e.fine_row), orow);
        ++out;
    }
    EXPECT(out > 0);
}
