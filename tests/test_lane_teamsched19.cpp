// Lane TEAMSCHED round 19 (2026-12-16): the orderless human team's commit
// (0x6D6860 @0x6D6A18 runs 0x48FF60 on every +0xFC team), 0x48FF60's Bomb allowance exit
// (@0x4907E7-@0x4907FA) and STREET-MEETING P5, the schedule upkeep 0x494D50 at the head of
// 0x496310 / 0x495770 (TEAMSCHED round 19).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/entity/crew_list.h"
#include "core/entity/entity.h"
#include "core/sim/team_schedule.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CapturedOrder;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::TeamRecord;
using goc::core::TeamSchedule;
using goc::core::World;

namespace {

bool ts19_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// Up to `n` Scene1 gang-0 hoods of one class-31 team record (their box head), queues cleared.
std::vector<std::uint32_t> ts19_team_men(World& w, std::uint32_t& team1, std::size_t n) {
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
    for (const std::uint32_t m1 : men) w.orders().clear(m1 - 1);
    return men;
}

TeamRecord ts19_record(OrderKind k, int crew, std::uint16_t serial, int col, int row) {
    TeamRecord r;
    r.c.order.kind = k;
    r.c.order.crew = static_cast<std::uint8_t>(crew);
    r.c.order.serial = serial;
    r.c.order.dest_col = static_cast<std::uint16_t>(col);
    r.c.order.dest_row = static_cast<std::uint16_t>(row);
    return r;
}

// A kind whose authored manpower (Crime.xtx +4) is at most `max_men`.
OrderKind ts19_cheap_kind(const World& w, int max_men) {
    const OrderKind cands[] = {OrderKind::CollectProtection, OrderKind::ExtortBusiness,
                               OrderKind::GuardPosition, OrderKind::GoTo};
    for (const OrderKind k : cands) {
        int lo = 1, hi = 4;
        w.order_crew_range(k, &lo, &hi);
        if (lo <= max_men) return k;
    }
    return OrderKind::GoTo;
}

}  // namespace

// 0x494D50 (c): a record the table can no longer fill is cut to the live rows and written back
// into the rebuilt table. Three rows, a crew-3 record unhanded in slot 0 of each, the third man
// dies: the row is dropped (@0x494DE4 +0 := 0, the table is rebuilt to the 2 live rows, @0x4954AA),
// the record's crew +17 is cut to 2 (@0x49531C-@0x495347) and the re-place (@0x4954CC) puts it
// back in slot 0 of rows 0..1, so 0x496310 hands it to the two men instead of leaving the waiting
// GoTo out for a third who never comes.
GOC_TEST(teamsched19_upkeep_cuts_and_replaces_a_record_when_a_row_man_dies) {
    World w;
    if (!ts19_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::uint32_t team1 = 0;
    const auto men = ts19_team_men(w, team1, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    const OrderKind kind = ts19_cheap_kind(w, 2);
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(3);
    for (std::size_t r = 0; r < 3; ++r) {
        t.rows[r].man1 = men[r];
        t.rows[r].slot[0] = 1;
    }
    t.recs.push_back(ts19_record(kind, 3, 5101, 60, 52));
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[men[2] - 1].alive = false;
    std::vector<CapturedOrder> out;
    w.team_handout(ts, out);
    EXPECT_EQ(ts.rows.size(), 2u);
    EXPECT_EQ(static_cast<int>(ts.recs[0].c.order.crew), 2);
    EXPECT_EQ(static_cast<int>(ts.rows[0].slot[0]), 1);
    EXPECT_EQ(static_cast<int>(ts.rows[1].slot[0]), 1);
    // The two live rows hold the cut record: it is handed (crew 2 reached), not waited for.
    EXPECT(ts.recs[0].handed);
    EXPECT_EQ(out.size(), 2u);
    if (!out.empty()) {
        EXPECT(out[0].order.kind == kind);
        EXPECT_EQ(static_cast<int>(out[0].order.crew), 2);
    }
}

// 0x494D50 (c), a handed record whose rows are all gone: kept only while a row holding a man has
// it current (+8); else its slots := 0 and +0x50 := 1 (@0x495040-@0x49507F is that arm in the
// pseudocode's `if (v86[84]) { if (!v86[80]) ... }`). Two rows, row 0's man dies, row 1 holds the
// handed record's seat: the record stays (row 1 still current). Then row 1 is held (custody,
// +0x84 & 0x80, @0x494F9C): the man leaves the row and the record is done, its slots cleared.
GOC_TEST(teamsched19_upkeep_closes_a_handed_record_with_no_live_row) {
    World w;
    if (!ts19_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::uint32_t team1 = 0;
    const auto men = ts19_team_men(w, team1, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(3);
    for (std::size_t r = 0; r < 3; ++r) t.rows[r].man1 = men[r];
    t.recs.push_back(ts19_record(OrderKind::GoTo, 2, 5201, 60, 52));
    t.recs[0].handed = true;
    t.rows[0].slot[0] = 1;
    t.rows[1].slot[0] = 1;
    t.rows[0].state = goc::core::kRowHanded;
    t.rows[1].state = goc::core::kRowHanded;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    // The two men are busy on the handed record (an order is current), so 0x496310's
    // orderless test leaves their rows alone.
    Order busy;
    busy.kind = OrderKind::GoTo;
    busy.dest_col = 60;
    busy.dest_row = 52;
    w.orders().assign(men[1] - 1, busy);
    w.orders().assign(men[2] - 1, busy);
    mall[men[0] - 1].alive = false;
    std::vector<CapturedOrder> out;
    w.team_handout(ts, out);
    EXPECT_EQ(ts.rows.size(), 2u);
    EXPECT(!ts.recs[0].done);
    EXPECT_EQ(static_cast<int>(ts.rows[0].slot[0]), 1);   // man 1's row, now row 0
    // The second row's man is held: both rows holding the record lose their man.
    mall[men[1] - 1].custody = true;
    w.team_handout(ts, out);
    EXPECT_EQ(ts.rows.size(), 1u);
    EXPECT(ts.recs[0].done);
    EXPECT_EQ(static_cast<int>(ts.rows[0].slot[0]), 0);
}

// 0x494D50 (b): a record whose +0x1C target is gone (0x404F7F -> 0x567490: the life bits set,
// not the re-made state) is deleted from the list with its slots cleared; the later records
// keep their seats under the shifted indexes.
GOC_TEST(teamsched19_upkeep_deletes_a_record_whose_target_died) {
    World w;
    if (!ts19_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::uint32_t team1 = 0;
    const auto men = ts19_team_men(w, team1, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    // The target: any other person, killed.
    std::uint32_t victim = 0;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && victim == 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang != 0 && all[i].alive)
            victim = static_cast<std::uint32_t>(i) + 1;
    EXPECT(victim != 0);
    if (victim == 0) return;
    TeamSchedule t;
    t.gang = 0;
    t.head1 = team1;
    t.rows.resize(3);
    for (std::size_t r = 0; r < 3; ++r) t.rows[r].man1 = men[r];
    t.recs.push_back(ts19_record(OrderKind::KillPerson, 1, 5301, 60, 52));
    t.recs[0].c.order.target_index1 = victim;
    t.recs.push_back(ts19_record(OrderKind::GoTo, 1, 5302, 60, 52));
    for (std::size_t r = 0; r < 3; ++r) t.rows[r].slot[0] = (r == 0) ? 1 : 2;
    t.rows[0].slot[1] = 2;
    w.team_schedules_mutable().clear();
    w.team_schedules_mutable().push_back(t);
    TeamSchedule& ts = w.team_schedules_mutable().front();
    const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[victim - 1].alive = false;
    std::vector<CapturedOrder> out;
    w.team_handout(ts, out);
    EXPECT_EQ(ts.recs.size(), 1u);
    if (ts.recs.size() == 1) EXPECT_EQ(static_cast<int>(ts.recs[0].c.order.serial), 5302);
    EXPECT_EQ(static_cast<int>(ts.rows[0].slot[0]), 0);
    EXPECT_EQ(static_cast<int>(ts.rows[0].slot[1]), 1);   // the surviving record, re-indexed
    EXPECT_EQ(static_cast<int>(ts.rows[1].slot[0]), 1);
}

// 0x48FF60's Bomb allowance exit (@0x4907E7-@0x4907FA: ++team+0x19C, `cmp [+0x198], count; jl
// loc_4909F7`): a Bomb booked past the head's held count aborts the commit before any pick, so
// no row takes a man and the head is listed as aborted (@0x4909F7, return 0); with the allowance
// held the same book commits.
GOC_TEST(teamsched19_commit_aborts_on_a_bomb_past_the_allowance) {
    for (int held = 0; held <= 1; ++held) {
        World w;
        if (!ts19_load(w)) {
            std::printf("  (no install - skip)\n");
            return;
        }
        std::uint32_t team1 = 0;
        const auto men = ts19_team_men(w, team1, 3);
        EXPECT_EQ(men.size(), 3u);
        if (men.size() != 3) return;
        auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
        Entity& head = mall[team1 - 1];
        if (!(head.raw_tag == 28 && head.type_index == 31)) {
            std::printf("  (the team record is not a class-31 head - skip)\n");
            return;
        }
        head.lt_armory[5] = held;
        std::vector<CapturedOrder> planned(1);
        planned[0].unit_index1 = team1;
        planned[0].order.kind = OrderKind::BombBusiness;
        planned[0].order.crew = 1;
        planned[0].order.dest_col = 60;
        planned[0].order.dest_row = 52;
        std::vector<CapturedOrder> view;
        std::vector<std::uint32_t> aborted;
        w.dispatch_team_orders(0, planned, &view, &aborted);
        const bool was_aborted = std::find(aborted.begin(), aborted.end(), team1) != aborted.end();
        EXPECT_EQ(was_aborted ? 1 : 0, held == 0 ? 1 : 0);
    }
}

// 0x6D6860 @0x6D6A18 runs 0x48FF60 on every team: with an empty book the copies walk is skipped
// (L605 -> LABEL_101) and 0x496310 gives every row group with no record the Return-to-Base
// (fL406). An orderless lieutenant's men away from the HQ are sent home at the commit.
GOC_TEST(teamsched19_orderless_human_team_sends_its_men_home) {
    World w;
    if (!ts19_load(w)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::uint32_t team1 = 0;
    const auto men = ts19_team_men(w, team1, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    auto& mall = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const Entity& head = mall[team1 - 1];
    if (!(head.raw_tag == 28 && head.type_index == 31)) {
        std::printf("  (the team record is not a class-31 head - skip)\n");
        return;
    }
    const auto hq = w.gangs()[0];
    for (const std::uint32_t m1 : men) {
        mall[m1 - 1].fine_col = static_cast<std::uint16_t>(hq.hq_col + 12);
        mall[m1 - 1].fine_row = static_cast<std::uint16_t>(hq.hq_row + 12);
    }
    std::vector<CapturedOrder> none;
    std::vector<CapturedOrder> view;
    std::vector<std::uint32_t> aborted;
    w.dispatch_team_orders(0, none, &view, &aborted);
    int rtb = 0;
    for (const std::uint32_t m1 : men) {
        const auto* q = w.orders().queue(m1 - 1);
        if (q && q->has_current() && q->current()->kind == OrderKind::ReturnToBase) ++rtb;
    }
    EXPECT(rtb >= 1);
}
