// L17 (2026-12-03): orders - Extort phase 2 / code 11 / ph4, and the other
// items' pins.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/pool_pick.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

std::optional<World> l17_scene1() {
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

std::size_t l17_first_of_tag(const World& w, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
            all[i].gang >= 0 && all[i].gang < 4)
            return i;
    return SIZE_MAX;
}

bool l17_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = w.entities_mutable().all_mutable();
    auto& mv = w.movement();
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(tc + dx, tr + dy)) {
                    all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                    all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

struct ExtortStage {
    World w;
    std::size_t thug = SIZE_MAX;
    Cell* shop = nullptr;
    std::size_t shop_index = 0;
};

// One free shop, one gang man parked beside it with a booked Extort on it (the s32 stage).
bool l17_stage_extort(std::optional<World>& w, ExtortStage*& out, std::optional<ExtortStage>& st) {
    (void)out;
    if (!w) return false;
    wire_app_crime_table(*w);
    st.emplace(ExtortStage{std::move(*w), SIZE_MAX, nullptr, 0});
    World& wr = st->w;
    auto* grid = const_cast<goc::core::CityGrid*>(wr.grid());
    st->thug = l17_first_of_tag(wr, 29);
    if (st->thug == SIZE_MAX) return false;
    for (Cell& c : grid->cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.runner_entity != 0 || c.premises ||
            c.closed_weeks != 0 || c.biz_kind == 0x80)
            continue;
        st->shop = &c;
        st->shop_index = static_cast<std::size_t>(&c - grid->cells_mutable().data());
        break;
    }
    if (!st->shop) return false;
    if (!l17_park_near(wr, st->thug, st->shop->fine_col, st->shop->fine_row)) return false;
    Order ext;
    ext.kind = OrderKind::ExtortBusiness;
    ext.dest_col = st->shop->fine_col;
    ext.dest_row = st->shop->fine_row;
    wr.orders().clear(st->thug);
    wr.orders().assign(st->thug, ext);
    return true;
}

bool l17_installed() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

}  // namespace

// (0x4D0B10): ph1's success arm makes the walk-in
// and the code-11 stimulus and goes to phase 2; the roll (0x4DD9C0, via the 0x665A90 entry)
// runs in the ph2 call that falls into ph3, never in the ph1 call.
GOC_TEST(w51_067_extort_walks_in_before_the_roll) {
    if (!l17_installed()) { std::printf("  (skipped: no install)\n"); return; }
    auto w0 = l17_scene1();
    EXPECT(w0.has_value());
    ExtortStage* none = nullptr;
    std::optional<ExtortStage> st;
    EXPECT(l17_stage_extort(w0, none, st));
    if (!st) return;
    World& w = st->w;
    const auto before = st->shop->order_flags;
    const int g = w.entities().all()[st->thug].gang;
    int t2 = -1, t3 = -1;
    bool changed_early = false;
    for (int t = 0; t < 600; ++t) {
        w.debug_run_ticks(1);
        const auto* q = w.orders().queue(st->thug);
        if (!q->has_current()) break;
        const int ph = q->current()->phase();
        const bool rolled = st->shop->racket_gang == g || st->shop->order_flags != before;
        if (ph <= 2 && rolled) changed_early = true;
        if (ph == 2 && t2 < 0) t2 = t;
        if (ph == 3 && t3 < 0) {
            t3 = t;
            break;
        }
    }
    std::printf("  ph2 @%d, ph3 @%d\n", t2, t3);
    EXPECT(t2 >= 0);
    EXPECT(t3 > t2);   // the walk-in takes updates
    EXPECT(!changed_early);
    EXPECT(st->shop->racket_gang == g || st->shop->order_flags != before);   // rolled at ph3
}

// (0x4D0B10, 0x5DD420 building arm, 0x5A40C0): vt+0x8C(dest, 11, 3, 0)
// overwrites the shop keeper's one pending slot - the extorter's code-9 approach sighting is
// replaced by (extorter, 11).
GOC_TEST(w51_067_code11_overwrites_the_keepers_pending_9) {
    if (!l17_installed()) { std::printf("  (skipped: no install)\n"); return; }
    auto w0 = l17_scene1();
    EXPECT(w0.has_value());
    ExtortStage* none = nullptr;
    std::optional<ExtortStage> st;
    EXPECT(l17_stage_extort(w0, none, st));
    if (!st) return;
    World& w = st->w;
    int seen = 0;
    for (int t = 0; t < 600 && !seen; ++t) {
        w.debug_run_ticks(1);
        const auto* q = w.orders().queue(st->thug);
        if (!q->has_current()) break;
        if (q->current()->phase() == 2) {
            const auto& k = w.witnesses().keeper(st->shop_index);
            std::printf("  keeper pending %u code %u (extorter %zu)\n", k.pending1,
                        static_cast<unsigned>(k.pending_code), st->thug + 1);
            EXPECT_EQ(k.pending_code, 11u);
            EXPECT_EQ(k.pending1, static_cast<std::uint32_t>(st->thug + 1));
            seen = 1;
        }
    }
    EXPECT(seen == 1);
}

// (0x4D0B10 ph0 @0x4D0BFD, ph4, top): a shop-less area ends in ph4,
// which only sets the done bit; the order ends on the call after - two person updates after
// ph0 finds nothing.
GOC_TEST(w51_067_last_shop_ends_two_updates_later) {
    if (!l17_installed()) { std::printf("  (skipped: no install)\n"); return; }
    auto w0 = l17_scene1();
    EXPECT(w0.has_value());
    ExtortStage* none = nullptr;
    std::optional<ExtortStage> st;
    EXPECT(l17_stage_extort(w0, none, st));
    if (!st) return;
    World& w = st->w;
    int p4 = -1, done = -1;
    for (int t = 0; t < 3000; ++t) {
        w.debug_run_ticks(1);
        const auto* q = w.orders().queue(st->thug);
        if (q->has_current() && q->current()->phase() == 4 && p4 < 0) p4 = t;
        if (!q->has_current()) {
            done = t;
            break;
        }
    }
    std::printf("  ph4 @%d, done @%d\n", p4, done);
    EXPECT(p4 >= 0);
    EXPECT(done >= p4 + 2);
}

namespace {

struct ScriptRng final : goc::core::IRng {
    std::uint32_t value = 0;
    int draws = 0;
    std::uint32_t next_u32() override {
        ++draws;
        return value;
    }
    void seed(std::uint32_t) override {}
};

Entity l17_man(int intel, int business, int org) {
    Entity e;
    e.intelligence = static_cast<std::uint8_t>(intel);
    e.business = static_cast<std::uint8_t>(business);
    e.organisation = static_cast<std::uint8_t>(org);
    return e;
}

Entity l17_team(int g, int host, int fear, int intel, int org) {
    Entity t = l17_man(intel, 0, org);
    t.gang = static_cast<std::int8_t>(g);
    t.attitude_hostility[static_cast<std::size_t>(g)] = static_cast<std::uint8_t>(host);
    t.attitude_fear[static_cast<std::size_t>(g)] = static_cast<std::uint8_t>(fear);
    return t;
}

}  // namespace

// (0x6CAB20 masks, byte_79D538 tiers).
GOC_TEST(w51_063_masks_and_tiers_are_retail) {
    using namespace goc::core;
    const int t0[] = {3, 9}, t1[] = {6}, t2[] = {0, 1, 4, 5, 6, 7, 8};
    for (int s = 0; s < 10; ++s) {
        bool in0 = false, in1 = false, in2 = false;
        for (int x : t0) in0 |= x == s;
        for (int x : t1) in1 |= x == s;
        for (int x : t2) in2 |= x == s;
        EXPECT_EQ(static_cast<int>(kPickMasks[0][static_cast<std::size_t>(s)]), in0 ? 1 : 0);
        EXPECT_EQ(static_cast<int>(kPickMasks[1][static_cast<std::size_t>(s)]), in1 ? 1 : 0);
        EXPECT_EQ(static_cast<int>(kPickMasks[2][static_cast<std::size_t>(s)]), in2 ? 1 : 0);
    }
    for (int k = 0; k < 32; ++k) {
        int want = 0;
        if (k == 7 || k == 17 || k == 18 || k == 19 || k == 22 || k == 30) want = 1;
        if (k == 14 || k == 20 || k == 21 || (k >= 23 && k <= 28) || k == 31) want = 2;
        EXPECT_EQ(static_cast<int>(kOrderPickTier[static_cast<std::size_t>(k)]), want);
    }
}

// (0x49B540): average score, first strict maximum, avg >= 0 only.
GOC_TEST(w51_063_pick_score_formula) {
    using namespace goc::core;
    ScriptRng rng;
    const Entity team = l17_team(1, 128, 128, 128, 32);   // spread 0 -> clamp 1, noise 0
    std::vector<Entity> all = {l17_man(100, 50, 50), l17_man(120, 60, 60), l17_man(120, 60, 60)};
    std::vector<std::uint32_t> pool = {1, 2, 3};
    // tier 0: (Int + Business + Org) / 3 -> 66, 80, 80: the first of the two best.
    EXPECT_EQ(pool_pick_position(team, 0, pool, all, rng), 1);
    // A hostile team: spread = 255 / 16 = 15, draw 0 -> noise -7: an empty man scores
    // (0 + 2 * -7) / 3 = -4 < 0 and is never picked.
    const Entity hostile = l17_team(1, 255, 0, 128, 32);
    std::vector<Entity> weak = {l17_man(0, 0, 0)};
    std::vector<std::uint32_t> p2 = {1};
    EXPECT_EQ(pool_pick_position(hostile, 0, p2, weak, rng), -1);
    // tier 1 is Intimidation alone: n = 2.
    std::vector<Entity> tough = {l17_man(10, 0, 0), l17_man(10, 0, 0)};
    tough[0].intimidation = 10;
    tough[1].intimidation = 90;
    std::vector<std::uint32_t> p3 = {1, 2};
    EXPECT_EQ(pool_pick_position(team, 1, p3, tough, rng), 1);
}

// (@0x49B5CC before @0x49B609): every call draws once, an empty pool included.
GOC_TEST(w51_063_pick_draws_once_even_on_empty_pool) {
    using namespace goc::core;
    ScriptRng rng;
    const Entity team = l17_team(0, 128, 128, 128, 32);
    std::vector<Entity> all;
    std::vector<std::uint32_t> none;
    EXPECT_EQ(pool_pick_position(team, 2, none, all, rng), -1);
    EXPECT_EQ(rng.draws, 1);
    std::vector<Entity> one = {l17_man(100, 0, 0)};
    std::vector<std::uint32_t> p = {1};
    pool_pick_position(team, 2, p, one, rng);
    EXPECT_EQ(rng.draws, 2);
}

// (0x4C8940 L21 @0x4C8954, push-front 0x568F20): a booked current order is
// suspended to the queue front; the pending queue is kept; the order resumes when the live
// order ends (0x4C5D70 pops it).
GOC_TEST(w51_057_suspend_puts_booked_current_at_queue_front) {
    using namespace goc::core;
    OrderQueue q;
    Order booked;
    booked.kind = OrderKind::ExtortBusiness;
    booked.set_phase(3);
    Order later;
    later.kind = OrderKind::CollectProtection;
    q.assign(booked_order(booked));
    q.assign(booked_order(later));
    Order live;
    live.kind = OrderKind::GoTo;
    q.replace_current(live);
    EXPECT(q.current()->kind == OrderKind::GoTo);
    EXPECT_EQ(q.pending_count(), 2u);
    EXPECT(q.pending().front().kind == OrderKind::ExtortBusiness);
    EXPECT_EQ(static_cast<int>(q.pending().front().phase()), 0);   // the kind table clears it
    q.complete_current();
    EXPECT(q.current()->kind == OrderKind::ExtortBusiness);
    EXPECT_EQ(q.pending_count(), 1u);
}

// (@0x4C8954 acts only on bit 0x20; 0x4C8A70 L41 overwrites the pointer): an
// unbooked current order is dropped, never resumed.
GOC_TEST(w51_057_suspend_drops_unbooked_current) {
    using namespace goc::core;
    OrderQueue q;
    Order a;
    a.kind = OrderKind::ExtortBusiness;
    q.assign(a);
    Order b;
    b.kind = OrderKind::GoTo;
    q.replace_current(b);
    EXPECT(q.current()->kind == OrderKind::GoTo);
    EXPECT_EQ(q.pending_count(), 0u);
}

// (byte_4C8A4C arms, @0x4C8962-@0x4C8A00): kind 1 sets done; kinds 10 / 11 / 22
// keep the phase; Kidnap (20) clears below phase 6; Bomb (25) clears below 2, or below 4
// with +0x0C bit 4.
GOC_TEST(w51_057_suspend_kind_table) {
    using namespace goc::core;
    const auto suspended = [](OrderKind k, int phase, std::uint16_t extra) {
        OrderQueue q;
        Order o;
        o.kind = k;
        o.flags = static_cast<std::uint16_t>(o.flags | extra);
        o.set_phase(static_cast<std::uint8_t>(phase));
        q.assign(booked_order(o));
        q.suspend_current();
        return q.pending().front();
    };
    EXPECT((suspended(OrderKind::GuardLocation, 2, 0).flags & kOrderDone) != 0);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::GuardLocation, 2, 0).phase()), 0);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::Meeting, 2, 0).phase()), 2);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::ReturnToBase, 1, 0).phase()), 0);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::Kidnap, 5, 0).phase()), 0);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::Kidnap, 6, 0).phase()), 6);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::BombBusiness, 1, 0).phase()), 0);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::BombBusiness, 2, 0).phase()), 2);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::BombBusiness, 3, kOrderAreaSmall).phase()), 0);
    EXPECT_EQ(static_cast<int>(suspended(OrderKind::BombBusiness, 4, kOrderAreaSmall).phase()), 4);
}