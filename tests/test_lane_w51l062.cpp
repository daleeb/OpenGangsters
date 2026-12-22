// L062 (0x4917D0 pass 2 / 0x499820). Pins:
//   - 0x499820: the team start is the HQ point or an Office premises, the later candidate winning
//     only when its route over the list is strictly shorter, the route in LIST order;
//   - 0x4917D0 pass 2: the groups run in the assignee's +0x40 id order (0x4939D0, drawing the LCG)
//     and each is priced from its own start; pass 3's packer starts at the last group's start,
//     0x48FF60's (commit) at the pass-1 snapshot; a refused group leaves its own start behind;
//   - the booking's team start reads the gang HQ and the Office premises in +0x1FC list order.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/orders/group_time.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc::core;

namespace {

Order goto_at(int col, int row) {
    Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(col);
    o.dest_row = static_cast<std::uint16_t>(row);
    o.crew = 1;
    return o;
}

GroupTimeTeam routed_team(int hq_col, int hq_row, std::vector<std::pair<int, int>> offices) {
    GroupTimeTeam t;
    t.route_start = true;
    t.hq_col = hq_col;
    t.hq_row = hq_row;
    t.offices = std::move(offices);
    t.people = 3;
    t.cash = 100000;
    return t;
}

struct CountingRng final : IRng {
    std::uint32_t n = 0;
    std::uint32_t next_u32() override { return 0x1234567u * ++n; }
    void seed(std::uint32_t) override {}
};

}  // namespace

// 0x499820: the HQ is the first candidate, an Office premises replaces it only on a
// STRICTLY shorter route (L157 `best > sum`); with no records every route is 0 and the HQ stays.
GOC_TEST(w51_062_team_start_picks_the_shorter_office_route) {
    const OrderTimeEnv env;
    const Order r = goto_at(105, 100);
    GroupTimeTeam t = routed_team(0, 0, {{100, 100}});
    TeamStart s = team_start(t, {&r}, env);
    EXPECT_EQ(s.col, 100);   // the Office is 5 cells from the record, the HQ 105 + 100
    EXPECT_EQ(s.row, 100);
    // A tie keeps the HQ: both are 10 cells from the record.
    const Order mid = goto_at(100, 100);
    t = routed_team(90, 100, {{110, 100}});
    s = team_start(t, {&mid}, env);
    EXPECT_EQ(s.col, 90);
    // No records: every route sums 0, the HQ stays.
    s = team_start(t, {}, env);
    EXPECT_EQ(s.col, 90);
    // The later of two shorter Offices wins only when shorter again.
    t = routed_team(0, 0, {{100, 100}, {104, 100}});
    s = team_start(t, {&r}, env);
    EXPECT_EQ(s.col, 104);
    t = routed_team(0, 0, {{104, 100}, {106, 100}});
    s = team_start(t, {&r}, env);
    EXPECT_EQ(s.col, 104);   // 106 is as far from 105 as 104 is: strict, the first stays
    // Without route_start the given position is the start (unit-test and commit callers).
    GroupTimeTeam fixed;
    fixed.from_col = 7;
    fixed.from_row = 9;
    s = team_start(fixed, {&r}, env);
    EXPECT_EQ(s.col, 7);
    EXPECT_EQ(s.row, 9);
}

// 0x499D30 compares a record with itself (edi = [ecx] twice), so the route never reorders: the
// list [A(100,0), B(0,0)] is cheap from the Office (0 + 9600) and dear from the HQ (9600 + 9600),
// the reverse list [B, A] the other way round.
GOC_TEST(w51_062_team_start_route_keeps_list_order) {
    const OrderTimeEnv env;
    const Order a = goto_at(100, 0), b = goto_at(0, 0);
    const GroupTimeTeam t = routed_team(0, 0, {{100, 0}});
    EXPECT_EQ(team_start(t, {&a, &b}, env).col, 100);
    EXPECT_EQ(team_start(t, {&b, &a}, env).col, 0);
}

// L560: the +0x58 groups run in 0x4939D0's order (the assignee's +0x40 id,
// ascending, not the entity index); each is priced from its own 0x499820 start and team +0x250 is
// left at the last group's start (0x4917D0), at the pass-1 start for 0x48FF60 (commit), or at the
// start of the group whose sum was refused.
GOC_TEST(w51_062_groups_run_in_id_order_from_their_own_start) {
    EntityStore store;
    Entity e1;
    e1.id = 50;
    Entity e2;
    e2.id = 10;
    store.add(e1);
    store.add(e2);
    OrderTimeEnv env;
    env.entities = &store;
    const Order a = goto_at(100, 0), b = goto_at(0, 0);
    GroupTimeTeam t = routed_team(0, 0, {{100, 0}});
    t.members = {1, 2};
    t.orders = {&a, &b};
    t.assignees = {1, 2};   // A is entity 1 (id 50), B entity 2 (id 10)
    EXPECT(group_time_check(t, env) >= 0);
    EXPECT_EQ(t.pass1_col, 0);   // [B, A] from the HQ 9600, from the Office 19200
    // Id order: B (10) then A (50); A's start is the Office, so +0x250 ends there. Entity order
    // would end at B's start, the HQ.
    EXPECT_EQ(t.left_col, 100);
    // 0x48FF60: the packer starts at the snapshot.
    t.commit = true;
    EXPECT(group_time_check(t, env) >= 0);
    EXPECT_EQ(t.left_col, 0);
    t.commit = false;
    // A second record on A's man doubles his group to 24000 > 12000: -1, and +0x250 stays at A's
    // start (writes it before the sum).
    const Order c = goto_at(100, 0);
    t.orders = {&a, &b, &c};
    t.assignees = {1, 2, 1};
    EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughTime);
    EXPECT_EQ(t.left_col, 100);
}

// L560: pass 2's list sort is 0x4A1FB0, which draws the LCG for a list of two or more records
// (the recode's ORD7 sorted with no draw). One man's group of one and one whole-week order: no
// pass-2 draw; two men's groups: the sort draws.
GOC_TEST(w51_062_pass2_sort_draws_the_list_sort) {
    EntityStore store;
    Entity e1;
    e1.id = 5;
    Entity e2;
    e2.id = 6;
    store.add(e1);
    store.add(e2);
    const Order a = goto_at(10, 10), b = goto_at(11, 10);
    auto draws = [&](std::vector<std::uint32_t> who) {
        CountingRng rng;
        OrderTimeEnv env;
        env.entities = &store;
        env.rng = &rng;
        GroupTimeTeam t = routed_team(10, 10, {});
        t.members = {1, 2};
        t.orders = {&a, &b};
        t.assignees = std::move(who);
        EXPECT(group_time_check(t, env) >= 0);
        return rng.n;
    };
    const std::uint32_t one_group = draws({1, 0});
    const std::uint32_t two_groups = draws({1, 2});
    EXPECT(two_groups > one_group);
}

namespace {

bool w_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool w_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

}  // namespace

// The booking's team start reads the gang's HQ point and the Office premises of its +0x1FC list in
// list order (0x499820), not the head's own cell.
GOC_TEST(w51_062_booking_team_start_reads_the_hq_and_the_office_list) {
    if (!w_install()) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t gangs_with_office = 0;
    for (int sc = 1; sc <= 4; ++sc) {
        World w;
        EXPECT(w_load(w, "Scene" + std::to_string(sc)));
        for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
            GroupTimeTeam t;
            w.debug_fill_team_start(g, t);
            EXPECT(t.route_start);
            EXPECT_EQ(t.hq_col, w.gangs()[g].hq_col);
            EXPECT_EQ(t.hq_row, w.gangs()[g].hq_row);
            std::vector<std::pair<int, int>> want;
            for (const std::uint32_t p : w.debug_premises_list(g)) {
                const Cell* c = w.grid()->at(p & 0xFFFFu, p >> 16);
                if (c && c->premises && c->premises->ill_type == 10)
                    want.emplace_back(static_cast<int>(p & 0xFFFFu), static_cast<int>(p >> 16));
            }
            EXPECT(t.offices == want);
            if (!want.empty()) ++gangs_with_office;
        }
    }
    EXPECT(gangs_with_office > 0);
}
