// Lane gaps1to1 round 10. Retail-rule pins for the three claims the
// row made, each shown already retail (no src change): 0x48FF60 has no empty-list exit, a 0
// return releases the team (0x6D87A0), and the pool-empty fallback (roster / recruit list) is
// 0x6D7080's quota pass, not 0x6D4690's bind.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CapturedOrder;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

std::optional<World> r10_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.reanchor_systems();
    return w;
}

// n pool hoods of the first AI gang (class 29, on the map, unparked), staged as the AI weekly
// leaves them: no order, no team, a high Intelligence so 0x49B540's average clears its floor.
std::vector<std::size_t> r10_men(World& w, std::size_t& g, std::size_t n) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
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
    for (const std::size_t i : men) {
        w.orders().clear(i);
        all[i].intelligence = 200;
        all[i].crew_leader_index1 = 0;
        all[i].held_list = false;
    }
    return men;
}

CapturedOrder r10_goto(const Entity& lead, int dc) {
    CapturedOrder c;
    c.order.kind = OrderKind::GoTo;   // 0x4917D0 prices it at the whole week
    c.order.crew = 1;
    c.order.dest_col = static_cast<std::uint16_t>(lead.fine_col + dc);
    c.order.dest_row = lead.fine_row;
    return c;
}

}  // namespace

// 0x6D4690 L907 @0x6D4F97 commits every manned group's team, its kept list empty or not (0x48FF60
// has no empty-list exit: the copies walk is skipped, @0x490D0B picks the rows). So "no order
// kept" is not a drop: the lieutenant stays on his gang with his drafted man on his +0x1A0, and
// 0x6D87A0 (the 0-return release) is not run.
GOC_TEST(gaps1to1_r10_manned_group_with_no_order_kept_is_committed_not_released) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    std::size_t g = 0;
    const auto men = r10_men(*w, g, 2);
    EXPECT_EQ(men.size(), std::size_t{2});
    if (men.size() != 2) return;
    w->team_schedules_mutable().clear();
    w->debug_muster_ai_team(g, men, {});
    const auto& all = w->entities().all();
    EXPECT_EQ(all[men[0]].gang, static_cast<int>(g));
    EXPECT(all[men[0]].alive);
    EXPECT_EQ(static_cast<int>(all[men[0]].raw_tag), 28);
    EXPECT_EQ(all[men[1]].crew_leader_index1, static_cast<std::uint32_t>(men[0]) + 1);
    EXPECT_EQ(all[men[1]].gang, static_cast<int>(g));
}

// 0x48FF60's 0 return (@0x4909F7: a second failed 0x49B540 pick of a whole-week crew, @0x49132E)
// is the only way a team loses his record: 0x6D4690 @0x6D4F9C runs 0x6D87A0 on it. A team of the
// lieutenant alone with two crew-1 whole-week orders: the first is led by the team record (the
// v208 latch), the second finds the pool empty and the commit returns 0 -> released.
GOC_TEST(gaps1to1_r10_a_failed_commit_releases_the_team_record_0x6d87a0) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no Scene1)\n"); return; }
    std::size_t g = 0;
    const auto men = r10_men(*w, g, 1);
    EXPECT_EQ(men.size(), std::size_t{1});
    if (men.size() != 1) return;
    const Entity& lead = w->entities().all()[men[0]];
    const CapturedOrder a = r10_goto(lead, 2), b = r10_goto(lead, 3);
    w->team_schedules_mutable().clear();
    w->debug_muster_ai_team(g, men, {a, b});
    const Entity& after = w->entities().all()[men[0]];
    // released from the gang's rosters (0x6D87A0 -> vt+0x108): no longer a gang member's record
    const bool released = after.gang != static_cast<int>(g) || !after.alive ||
                          static_cast<int>(after.raw_tag) != 28;
    EXPECT(released);
    std::printf("  lead #%zu after: gang %d tag %d alive %d\n", men[0], after.gang,
                static_cast<int>(after.raw_tag), after.alive ? 1 : 0);
}

// The pool-empty fallback is 0x6D7080's quota pass (ai_quota_lieutenants), not 0x6D4690's bind
// (whose disassembly holds no +0xFC / +0x27C operand): with the pool empty the recruit list
// +0x27C is walked from its head and the first class-29 man becomes a quota team on +0x11C
// (arm 2; the +0xFC arm is dead, 0x6D6DA0 having emptied it).
GOC_TEST(gaps1to1_r10_pool_empty_quota_takes_the_first_recruit_hood_onto_0x11c) {
    auto w = r10_scene1();
    if (!w || !w->grid()) { std::printf("  (skipped: no Scene1)\n"); return; }
    const std::size_t g = 2;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 2; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0 &&
            all[i].on_map())
            men.push_back(i);
    EXPECT_EQ(men.size(), std::size_t{2});
    if (men.size() < 2) return;
    all[men[0]].raw_tag = 27;
    all[men[0]].wage = 40;
    all[men[1]].raw_tag = 29;
    all[men[1]].wage = 70;
    for (const std::size_t i : men) w->debug_list_recruit(g, static_cast<std::uint32_t>(i) + 1);
    w->debug_set_gang_budget(g, 100000);
    std::vector<std::size_t> pool;
    const auto made = w->debug_ai_quota_lieutenants(g, pool);
    EXPECT_EQ(made.size(), std::size_t{1});
    if (made.size() != 1) return;
    EXPECT_EQ(made[0], men[1]);
    EXPECT(w->gang_lists(g).lt_11c.contains(static_cast<std::uint32_t>(men[1]) + 1));
    EXPECT(!w->gang_lists(g).lt_fc.contains(static_cast<std::uint32_t>(men[1]) + 1));
}
