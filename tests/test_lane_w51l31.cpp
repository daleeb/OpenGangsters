// L31 (2026-12-04): people_ai items (heir test = life state alone),
// (A: the no-heir hand-over to +0x1A0), (0x675870's first-block-plus-spiral pick
// for the AI Patrol batch).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/area_claim.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderArea;
using goc::core::World;

namespace {

using Blocks = std::vector<std::pair<int, int>>;

OrderArea l31_bitmap(const Blocks& b, int w = 40, int h = 32) {
    OrderArea a;
    a.resize(static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h));
    for (const auto& p : b) a.set(p.first, p.second);
    return a;
}

// The retail batch loop (0x675A30) on a bare bitmap: the orders' block lists, row-major sorted
// only for comparison.
std::vector<Blocks> l31_batch(const Blocks& in, int n) {
    OrderArea scratch = l31_bitmap(in);
    std::vector<Blocks> out;
    while (scratch.count() > 0) {
        OrderArea o = l31_bitmap({});
        int fx = -1, fy = -1;
        goc::core::claim_blocks_675870(scratch, o, n, fx, fy);
        Blocks one;
        for (int x = 0; x < o.w; ++x)
            for (int y = 0; y < o.h; ++y)
                if (o.test(x, y)) one.emplace_back(x, y);
        if (one.empty()) break;
        out.push_back(one);
    }
    return out;
}

bool l31_has(const Blocks& b, int x, int y) {
    return std::find(b.begin(), b.end(), std::make_pair(x, y)) != b.end();
}

bool l31_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct L31Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<L31Ctx> l31_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<L31Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

// A head of class 28 (or 31) plus three hoods of his gang, staged as his squad.
struct L31Team {
    std::size_t head = SIZE_MAX;
    std::vector<std::size_t> men;
};

L31Team l31_stage(World& w, int head_type) {
    L31Team t;
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size() && t.head == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.raw_tag == 28 &&
            p.type_index == head_type && p.gang >= 0 && p.gang < 4 && p.squad.empty() &&
            p.squad_leader1 == 0 &&
            w.designated_boss_index1(static_cast<std::size_t>(p.gang)) != i + 1)
            t.head = i;
    }
    if (t.head == SIZE_MAX) return t;
    const int g = all[t.head].gang;
    for (std::size_t i = 0; i < all.size() && t.men.size() < 3; ++i) {
        const Entity& p = all[i];
        if (i == t.head || p.kind != EntityKind::Person || !p.alive || p.gang != g ||
            p.raw_tag != 29 || !p.squad.empty() || p.squad_leader1 != 0)
            continue;
        t.men.push_back(i);
    }
    if (t.men.size() != 3) {
        t.head = SIZE_MAX;
        return t;
    }
    auto& h = all[t.head];
    h.squad.clear();
    for (const std::size_t m : t.men) {
        h.squad.push_back(static_cast<std::uint32_t>(m) + 1);
        all[m].squad_leader1 = static_cast<std::uint32_t>(t.head) + 1;
        all[m].head_index1 = static_cast<std::uint32_t>(t.head) + 1;
    }
    return t;
}

}  // namespace

// 0x675870 takes the first set block in column order, then the ring walk from
// (x0 + 1, y0 + 1), which never takes column 0 (0x675930 skips x <= 0).
GOC_TEST(w51_c01_first_block_then_spiral) {
    const Blocks in{{0, 7}, {0, 8}, {2, 5}, {3, 4}, {3, 5}, {3, 10}, {4, 4}, {5, 5}, {6, 6}, {10, 10}};
    const auto orders = l31_batch(in, 8);
    EXPECT_EQ(orders.size(), 2u);
    if (orders.size() != 2) return;
    EXPECT_EQ(orders[0].size(), 8u);
    for (const auto& b : Blocks{{0, 7}, {3, 10}, {2, 5}, {3, 5}, {3, 4}, {4, 4}, {5, 5}, {6, 6}})
        EXPECT(l31_has(orders[0], b.first, b.second));
    EXPECT_EQ(orders[1].size(), 2u);
    EXPECT(l31_has(orders[1], 0, 8));
    EXPECT(l31_has(orders[1], 10, 10));
}

GOC_TEST(w51_c01_column0_only_by_scan) {
    const auto orders = l31_batch({{0, 3}, {0, 5}, {0, 9}}, 8);
    EXPECT_EQ(orders.size(), 3u);
    for (const auto& o : orders) EXPECT_EQ(o.size(), 1u);
}

GOC_TEST(w51_c01_ring_order_ties) {
    const Blocks in{{5, 5}, {5, 6}, {6, 5}, {7, 7}, {9, 9}, {5, 20}};
    const auto orders = l31_batch(in, 3);
    EXPECT_EQ(orders.size(), 2u);
    if (orders.size() != 2) return;
    EXPECT(l31_has(orders[0], 5, 5));
    EXPECT(l31_has(orders[0], 6, 5));
    EXPECT(l31_has(orders[0], 5, 6));
    EXPECT_EQ(orders[0].size(), 3u);
    EXPECT(l31_has(orders[1], 5, 20));
    EXPECT(l31_has(orders[1], 9, 9));
    EXPECT(l31_has(orders[1], 7, 7));
}

GOC_TEST(w51_c01_n10) {
    const Blocks in{{2, 2}, {3, 3}, {3, 4}, {3, 5}, {4, 3}, {4, 4}, {4, 5}, {5, 3}, {5, 4}, {5, 5}, {6, 6}};
    const auto orders = l31_batch(in, 10);
    EXPECT_EQ(orders.size(), 2u);
    if (orders.size() != 2) return;
    EXPECT_EQ(orders[0].size(), 10u);
    EXPECT_EQ(orders[1].size(), 1u);
    EXPECT(l31_has(orders[1], 6, 6));
}

// 0x496FF0 L244 / 0x4C7700 L207 take the first man with state & 0x38000000 == 0. The
// arrest writes no life state, so a held or delivered man is the heir.
GOC_TEST(w51_248_arrested_crewman_is_the_heir) {
    if (!l31_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = l31_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const L31Team t = l31_stage(w, 28);
    EXPECT(t.head != SIZE_MAX);
    if (t.head == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[t.men[0]].arrested = true;
    all[t.men[1]].custody = true;
    all[t.head].alive = false;
    w.orders().head_fell(t.head, w.entities_mutable());
    const auto a1 = static_cast<std::uint32_t>(t.men[0]) + 1;
    EXPECT_EQ(all[t.men[0]].raw_tag, 28);
    EXPECT_EQ(all[t.men[1]].head_index1, a1);
    EXPECT_EQ(all[t.men[2]].head_index1, a1);
    EXPECT(all[t.head].squad.empty());
}

GOC_TEST(w51_248_custody_crewman_is_the_heir) {
    if (!l31_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = l31_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const L31Team t = l31_stage(w, 28);
    EXPECT(t.head != SIZE_MAX);
    if (t.head == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[t.men[0]].custody = true;
    all[t.head].alive = false;
    w.orders().head_fell(t.head, w.entities_mutable());
    EXPECT_EQ(all[t.men[0]].raw_tag, 28);
    EXPECT_EQ(all[t.men[1]].head_index1, static_cast<std::uint32_t>(t.men[0]) + 1);
}

GOC_TEST(w51_248_dying_and_burning_are_skipped) {
    if (!l31_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = l31_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const L31Team t = l31_stage(w, 28);
    EXPECT(t.head != SIZE_MAX);
    if (t.head == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    all[t.men[0]].alive = false;
    all[t.head].alive = false;
    w.orders().head_fell(t.head, w.entities_mutable());
    EXPECT_EQ(all[t.men[1]].raw_tag, 28);
    EXPECT_EQ(all[t.men[2]].head_index1, static_cast<std::uint32_t>(t.men[1]) + 1);
}

// A: with no heir (every man has a life state), the men leave the fallen man's +0x114
// for his +0x1A0 (class 31) / his team's +0x1A0 (class 28, only when he has a team), +0xBC kept.
GOC_TEST(w51_249_no_heir_dead_men_go_to_the_fallen_lieutenants_team) {
    if (!l31_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = l31_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const L31Team t = l31_stage(w, 31);
    EXPECT(t.head != SIZE_MAX);
    if (t.head == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    for (const std::size_t m : t.men) all[m].alive = false;
    const auto head1 = static_cast<std::uint32_t>(t.head) + 1;
    all[t.head].alive = false;
    w.orders().head_fell(t.head, w.entities_mutable());
    EXPECT(all[t.head].squad.empty());
    for (const std::size_t m : t.men) {
        EXPECT_EQ(all[m].crew_leader_index1, head1);
        EXPECT_EQ(all[m].head_index1, head1);   // +0xBC is not written
        EXPECT_EQ(all[m].squad_leader1, 0u);
    }
}

GOC_TEST(w51_249_no_heir_class28_head_men_to_his_team_or_stay) {
    if (!l31_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = l31_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const L31Team t = l31_stage(w, 28);
    EXPECT(t.head != SIZE_MAX);
    if (t.head == SIZE_MAX) return;
    auto& all = w.entities_mutable().all_mutable();
    for (const std::size_t m : t.men) all[m].alive = false;
    all[t.head].alive = false;
    all[t.head].crew_leader_index1 = 0;
    w.orders().head_fell(t.head, w.entities_mutable());
    EXPECT_EQ(all[t.head].squad.size(), 3u);   // no team (+0xC0 null): the men stay on +0x114
    const std::uint32_t team1 = 777;
    all[t.head].crew_leader_index1 = team1;
    w.orders().head_fell(t.head, w.entities_mutable());
    EXPECT(all[t.head].squad.empty());
    for (const std::size_t m : t.men) EXPECT_EQ(all[m].crew_leader_index1, team1);
}
