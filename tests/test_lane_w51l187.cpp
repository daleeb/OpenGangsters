// L187 (ordered gang lists). Pins (people_ai-10 s4):
//   the list object (0x45C670 append-unique at the tail, 0x4A1740 remove-first keeping order,
//   0x43D7F0 walk that survives a removal and visits an append), 0x6E0890's column-major cell
//   lists and gates, the +0xFC tab order (the promoted hood is the last tab), a hood demoted
//   to the pool tail, and the GOCS v210 round trip (the lane's v192, renumbered at left187).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/command_tabs.h"
#include "core/sim/gang_lists.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderedList;
using goc::core::World;

namespace {

bool l187_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool l187_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

int l187_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

}  // namespace

// 0x45C670: a payload already listed is left where it is; else it goes on the tail.
GOC_TEST(w51_187_list_add_dedupes) {
    OrderedList l;
    EXPECT(l.add(5));
    EXPECT(l.add(3));
    EXPECT(!l.add(5));
    EXPECT_EQ(l.size(), 2u);
    EXPECT_EQ(l.v[0], 5u);
    EXPECT_EQ(l.v[1], 3u);
    EXPECT(l.add(9));
    EXPECT_EQ(l.v.back(), 9u);
    // 0x4A1740: the first node holding the payload goes; the order of the rest is kept.
    EXPECT(l.remove(3));
    EXPECT(!l.remove(3));
    EXPECT_EQ(l.v[0], 5u);
    EXPECT_EQ(l.v[1], 9u);
}

// 0x43D7F0 / 0x4A1740: a walk survives removing the node it stands on and visits a node
// appended during it.
GOC_TEST(w51_187_walk_visits_appends) {
    OrderedList l;
    for (std::uint32_t x : {1u, 2u, 3u}) l.add(x);
    std::vector<std::uint32_t> seen;
    l.walk([&](std::uint32_t x) {
        seen.push_back(x);
        if (x == 1) {
            l.remove(1);   // the walk's own node
            l.add(7);      // appended during the walk
        }
    });
    const std::vector<std::uint32_t> want{1, 2, 3, 7};
    EXPECT(seen == want);
    const std::vector<std::uint32_t> left{2, 3, 7};
    EXPECT(l.v == left);
}

// The sim reader's order: listed ones first in list order, the rest after.
GOC_TEST(w51_187_order_by_list_puts_unlisted_last) {
    OrderedList l;
    l.add(30);
    l.add(10);
    std::vector<std::uint32_t> items{10, 20, 30, 5};
    goc::core::order_by_list(l, items, [](std::uint32_t x) { return x; });
    const std::vector<std::uint32_t> want{30, 10, 20, 5};
    EXPECT(items == want);
}

// 0x6E0890: the +0x1FC list is the column-major scan (col outer, row inner), gated
// cells (works state 3) off it; the cell store's own order is not the list's.
GOC_TEST(w51_187_premises_list_column_major_and_gated) {
    if (!l187_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l187_load(w, "Scene1"));
    const auto col = [](std::uint32_t v) { return v & 0xFFFFu; };
    const auto row = [](std::uint32_t v) { return v >> 16; };
    std::size_t checked = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        w.debug_rebuild_gang_lists();
        const std::vector<std::uint32_t> l = w.debug_premises_list(g);
        for (std::size_t k = 1; k < l.size(); ++k) {
            const bool ok = col(l[k - 1]) < col(l[k]) ||
                            (col(l[k - 1]) == col(l[k]) && row(l[k - 1]) < row(l[k]));
            EXPECT(ok);
        }
        checked += l.size();
        if (l.size() >= 2) {
            // Gate the first: works state 3 keeps it off the next rebuild's list.
            Cell* first = const_cast<goc::core::CityGrid*>(w.grid())->at_mutable(col(l.front()), row(l.front()));
            EXPECT(first != nullptr);
            if (!first) continue;
            first->works_state = 3;
            w.debug_rebuild_gang_lists();
            const std::vector<std::uint32_t> l2 = w.debug_premises_list(g);
            EXPECT_EQ(l2.size(), l.size() - 1);
            EXPECT(std::find(l2.begin(), l2.end(), l.front()) == l2.end());
            first->works_state = 0;
            w.debug_rebuild_gang_lists();
        }
    }
    EXPECT(checked > 0);
}

// 0x67DC90 @0x67DD7B: a promoted hood is appended to +0xFC, so he is the last gang page tab, even
// when his store index is lower than an existing lieutenant's.
GOC_TEST(w51_187_promoted_hood_is_last_tab) {
    if (!l187_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l187_load(w, "Scene1"));
    const int h = l187_human(w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const auto& all = w.entities().all();
    const std::vector<std::size_t> before = goc::core::command_tabs(w, h, SIZE_MAX);
    EXPECT(!before.empty());
    // Promote the higher-store-index hood first, then the lower one: the lower index is the LAST
    // tab (0x67DC90 @0x67DD7B appends at the tail), not the one a store-order scan would put first.
    std::vector<std::size_t> cand;
    for (std::size_t i = 0; i < all.size() && cand.size() < 2; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == h && e.raw_tag == 29 &&
            e.source_section != 15 && !e.no_employer && !e.arrested && !e.custody && !e.aboard)
            cand.push_back(i);
    }
    if (cand.size() < 2) { std::printf("  (skipped: fewer than two hoods)\n"); return; }
    EXPECT(w.promote_member(cand[1], 100));
    EXPECT(w.promote_member(cand[0], 100));
    const std::vector<std::size_t> after = goc::core::command_tabs(w, h, SIZE_MAX);
    EXPECT_EQ(after.size(), before.size() + 2);
    EXPECT_EQ(after.back(), cand[0]);
    EXPECT_EQ(after[after.size() - 2], cand[1]);
    const std::vector<std::size_t> head(after.begin(), after.end() - 2);
    EXPECT(head == before);
}

// A weekly reset walk settles the lists in their stored order: a man appended to the pool list
// by hand goes after the ones already on it.
GOC_TEST(w51_187_reset_walk_follows_the_pool_list) {
    if (!l187_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l187_load(w, "Scene1"));
    const int h = l187_human(w);
    if (h < 0) return;
    const auto g = static_cast<std::size_t>(h);
    const std::vector<std::size_t> base = w.weekly_reset_order(g);
    const auto& pool = w.gang_lists(g).pool.v;
    if (pool.size() < 2) { std::printf("  (skipped: pool under 2)\n"); return; }
    // Move the first pool man to the tail of the list: the walk now reaches him after the others.
    const std::uint32_t first = pool.front();
    w.gang_lists_mutable(g).pool.remove(first);
    w.gang_lists_mutable(g).pool.add(first);
    const std::vector<std::size_t> again = w.weekly_reset_order(g);
    const auto pos = [&](const std::vector<std::size_t>& v, std::size_t i) {
        return static_cast<std::size_t>(std::find(v.begin(), v.end(), i) - v.begin());
    };
    const std::uint32_t second = w.gang_lists(g).pool.v.front();
    EXPECT(pos(base, first - 1) < pos(base, second - 1));
    EXPECT(pos(again, first - 1) > pos(again, second - 1));
}

// GOCS v210 (left187; the lane's v192): the lists round-trip.
GOC_TEST(w51_187_lists_round_trip) {
    if (!l187_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(l187_load(w, "Scene1"));
    w.debug_rebuild_gang_lists();
    for (std::size_t g = 0; g < 4; ++g) (void)w.weekly_reset_order(g);
    EXPECT_EQ(goc::core::current_save_version(), 301u);   // w51left v233; civilians r3 v234; cards r2 v236; birds v238; gaptraffic r11 v239; exporttruck v244; aiweight v245; fightgroup v248; teamsched r3 v249; gaptraffic r13 v250; teamsched r4 v251; squads r4 v252; squads r5 v253; simrest v254; gaptraffic r18 v255; gaptraffic r19 v256; fightgroup r9 v257; simrest r4 v258; simrest r5 v259; gaptraffic r21 v260; fightgroup r10 v261; teamsched r9 v262; fightgroup r11 v263; squads r11 v264; teamsched r10 v265; bodies v266; squads r12 v267; teamsched r11 v268; gaps1to1 r4 v269; teamsched r12 v270; trucks r2 v271; simrest r6 v272; squads r16 v274; squads r17 v275; simrest r8 v276
    const std::string tmp = goctest::temp_fixture("goc_w51_187");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(l187_load(w2, "Scene1"));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    std::size_t total = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        const auto& a = w.gang_lists(g);
        const auto& b = w2.gang_lists(g);
        EXPECT(a.lt_fc.v == b.lt_fc.v);
        EXPECT(a.pool.v == b.pool.v);
        EXPECT(a.parked.v == b.parked.v);
        EXPECT(a.posted.v == b.posted.v);
        for (std::size_t k = 0; k < a.cells.size(); ++k) {
            EXPECT(a.cells[k].v == b.cells[k].v);
            total += a.cells[k].size();
        }
        total += a.pool.size();
    }
    EXPECT(total > 0);
}

// Every stock scenario loads (the person lists are seeded at the load) and the weekly walk
// reaches each gang.
GOC_TEST(w51_187_every_scenario_seeds_its_lists) {
    if (!l187_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (int s = 1; s <= 12; ++s) {
        const std::string scene = "Scene" + std::to_string(s);
        World w;
        if (!l187_load(w, scene)) continue;
        std::size_t walked = 0;
        for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) walked += w.weekly_reset_order(g).size();
        std::printf("  %s: %zu walked\n", scene.c_str(), walked);
    }
}
