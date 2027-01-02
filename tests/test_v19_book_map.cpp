// Two players' reports for 1.9: a Set Up at the gang's own office, and the ground of an order that repeats.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/setup_cover.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/setup_picker.h"
#include "game/ui/page_space.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::Cell;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
using goc::game::SetupSites;
using goc::game::SiteMask;
using rev3::BookRig;
constexpr const char* kSkip = "  (skipped: install absent)\n";

bool is_office(const Cell& c) { return c.type == 2 && c.premises && c.premises->ill_type == 10 && c.premises->owner_gang >= 0; }

SetupSites sites_of(const World& w, int human) {
    return goc::game::build_setup_sites(*w.grid(), w.entities().all(), human, &w.movement().walk_quad_rows(), &w.newspaper_orgs());
}

// Offices in the city, and how many of them are marked empty or offered for a Set Up to the gang inside.
struct Offices {
    int all = 0, vacant = 0, offered = 0, category9 = 0;
};
Offices offices_of(const World& w) {
    Offices o;
    std::array<SetupSites, 4> s;
    for (int g = 0; g < 4; ++g) s[static_cast<std::size_t>(g)] = sites_of(w, g);
    for (const Cell& c : w.grid()->cells()) {
        if (!is_office(c)) continue;
        ++o.all;
        o.vacant += c.vacant;
        if (c.premises->owner_gang < 4) {
            o.offered += s[static_cast<std::size_t>(c.premises->owner_gang)].ill.test(c.fine_col, c.fine_row);
            o.category9 += goc::game::cell_category(c, c.premises->owner_gang) == 9;
        }
    }
    return o;
}

// A lieutenant with three hoods, the planning phase open.
struct Team {
    std::size_t row = SIZE_MAX, lead = SIZE_MAX, hg = 0;
    int men = 0;
    bool ok() const { return row != SIZE_MAX && men == 3; }
};
Team team_of(BookRig& r) {
    Team t;
    t.row = r.roster_row_with_tag(28);
    if (t.row == SIZE_MAX) return t;
    t.lead = r.st.roster[t.row];
    const int h = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && t.men < 3; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() && all[i].gang == h && all[i].raw_tag == 29 && i != t.lead) {
            r.ent(i).crew_leader_index1 = static_cast<std::uint32_t>(t.lead) + 1;
            ++t.men;
        }
    r.st.roster_sel = static_cast<int>(t.row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = true;
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    t.hg = goc::game::human_gang_slot(r.world);
    return t;
}

int lit(const SiteMask& m, int bx, int by) {
    int n = 0;
    for (int i = 0; i < 25; ++i) n += m.test(5 * bx + i % 5, 5 * by + i / 5);
    return n;
}

// The first block with a place to collect from that leaves some of its cells off the page.
bool collect_block(const SetupSites& s, const World& w, int* bx, int* by) {
    const int W = static_cast<int>(w.grid()->width()), H = static_cast<int>(w.grid()->height());
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (const int n = lit(s.collect, x, y); n > 0 && n < 25) {
                *bx = x;
                *by = y;
                return true;
            }
    return false;
}

Order collect_order(const World& w, int bx, int by, bool repeat) {
    Order o;
    o.kind = OrderKind::CollectProtection;
    o.crew = 1;
    o.area.resize(static_cast<std::uint16_t>(w.grid()->width()), static_cast<std::uint16_t>(w.grid()->height()));
    o.area.set(bx, by);
    if (repeat) o.flags |= goc::core::kOrderWeeklyRepeat;
    return o;
}

void run_to_next_planning(World& w) {
    const std::uint32_t wk = w.week();
    if (w.planning()) w.begin_working_week();
    for (int t = 0; t < 30000 && !(w.week() != wk && w.planning()); ++t) {
        w.scheduler().set_speed_level(4);
        w.advance(0.25);
    }
    EXPECT_EQ(w.week(), wk + 1);
    EXPECT(w.planning());
}
}  // namespace

// 0x6566A0 @0x657569: the gang moves into its office, which clears the vacant flag. So no gang is offered its own
// office for a Set Up, and a known one counts as an occupied place (0x61F870 case 2: 9), not as empty land.
GOC_TEST(v19_no_gang_can_set_up_shop_in_its_own_office) {
    int cities = 0;
    for (const char* pick : {"Scene1", "new:12345", "new:7", "new:2024"}) {
        BookRig r("v19o");
        if (!r.assets_ok || !r.session->start_pick(pick, 1, 1, "T. Bell").started) continue;
        ++cities;
        const Offices o = offices_of(r.world);
        std::printf("  %s: %d offices, %d marked empty, %d offered\n", pick, o.all, o.vacant, o.offered);
        EXPECT(o.all >= 2);
        EXPECT_EQ(o.vacant, 0);
        EXPECT_EQ(o.offered, 0);
        EXPECT_EQ(o.category9, o.all);
    }
    if (!cities) std::printf(kSkip);
}

// A new city of an earlier version has the flag in its saves. Loading puts it right; a Lot keeps its own.
GOC_TEST(v19_an_older_save_gets_its_offices_back) {
    BookRig r("v19s");
    if (!r.assets_ok || !r.session->start_pick("new:7", 1, 1, "T. Bell").started) { std::printf(kSkip); return; }
    int lots = 0;
    auto& g = const_cast<goc::core::CityGrid&>(*r.world.grid());
    for (Cell& c : g.cells_mutable()) {
        if (is_office(c)) c.vacant = true;   // as 1.8 left it
        lots += c.type == 1 && c.vacant;
    }
    EXPECT(offices_of(r.world).offered > 0);   // the report
    const std::filesystem::path file = goctest::temp_fixture("v19_office_save");
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, file.string()));
    BookRig b("v19s2");
    EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
    const Offices o = offices_of(b.world);
    EXPECT(o.all >= 2);
    EXPECT_EQ(o.vacant, 0);
    EXPECT_EQ(o.offered, 0);
    int after = 0;
    for (const Cell& c : b.world.grid()->cells()) after += c.type == 1 && c.vacant;
    EXPECT_EQ(after, lots);
}

// 0x688440 (0x5FD8A0 @0x5FDAE7): the planning screen opens with the ground of the orders that repeat off its pages.
// 0x687E10 (0x67D3D0): a demoted lieutenant's ground comes back.
GOC_TEST(v19_a_repeated_order_s_ground_is_off_the_map_next_week) {
    BookRig r("v19r");
    if (!r.load()) { std::printf(kSkip); return; }
    const Team t = team_of(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    auto& cache = r.st.strip_cover;
    cache.refresh(r.world);
    int bx = -1, by = -1;
    EXPECT(collect_block(cache.sites, r.world, &bx, &by));
    if (bx < 0) return;
    const int before = lit(cache.sites.collect, bx, by);
    int gc = -1, gr = -1;   // the first held shop, to guard
    for (const Cell& c : r.world.grid()->cells())
        if (gc < 0 && cache.sites.guard.test(c.fine_col, c.fine_row) && c.type == 3 && c.master_col == 0xFFFF) {
            gc = c.fine_col;
            gr = c.fine_row;
        }
    EXPECT(gc >= 0);
    const auto g32 = static_cast<std::uint32_t>(t.hg);
    const auto u32 = static_cast<std::uint32_t>(t.lead);
    EXPECT(r.cmd.issue_order({g32, u32, collect_order(r.world, bx, by, true)}).ok);
    Order guard;
    guard.kind = OrderKind::GuardLocation;
    guard.crew = 1;
    guard.dest_col = static_cast<std::uint16_t>(gc);
    guard.dest_row = static_cast<std::uint16_t>(gr);
    guard.flags |= goc::core::kOrderWeeklyRepeat;
    EXPECT(r.cmd.issue_order({g32, u32, guard}).ok);
    EXPECT_EQ(r.world.week_plan(t.hg).entries.size(), std::size_t{2});

    run_to_next_planning(r.world);
    EXPECT_EQ(r.world.week_plan(t.hg).entries.size(), std::size_t{2});   // both repeat
    const SetupSites raw = sites_of(r.world, r.human());
    cache.refresh(r.world);
    std::printf("  block (%d,%d): %d cells to collect, next week %d, offered %d\n", bx, by, before, lit(raw.collect, bx, by),
                lit(cache.sites.collect, bx, by));
    EXPECT(lit(raw.collect, bx, by) > 0);   // there is still something to collect
    EXPECT(raw.guard.test(gc, gr));
    EXPECT_EQ(lit(cache.sites.collect, bx, by), 0);
    EXPECT(!cache.sites.guard.test(gc, gr));
    int other_raw = 0, other = 0;   // nothing else left the page
    for (std::size_t i = 0; i < raw.collect.bits.size(); ++i) {
        other_raw += raw.collect.bits[i];
        other += cache.sites.collect.bits[i];
    }
    EXPECT_EQ(other_raw - other, lit(raw.collect, bx, by));
    EXPECT(!cache.cover.collect_covered);   // the strip's covers are read before (0x5A9CE0 @0x5FCCF8): the button stays

    EXPECT(r.cmd.demote_lieutenant({u32}).ok);
    EXPECT(r.world.week_plan(t.hg).entries.empty());
    cache.refresh(r.world);
    EXPECT(cache.sites.collect.bits == raw.collect.bits);
    EXPECT(cache.sites.guard.bits == raw.guard.bits);
}

// 0x5B3440 / 0x5BA630: Edit gives a Collect's ground back, and only what was on the page (0x412320 with +0xCC).
GOC_TEST(v19_edit_gives_back_only_what_was_on_the_page) {
    BookRig r("v19e");
    if (!r.load()) { std::printf(kSkip); return; }
    const Team t = team_of(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    auto& cache = r.st.strip_cover;
    cache.refresh(r.world);
    const SetupSites raw = cache.sites;
    int bx = -1, by = -1;
    EXPECT(collect_block(raw, r.world, &bx, &by));
    if (bx < 0) return;
    EXPECT(r.cmd.issue_order({static_cast<std::uint32_t>(t.hg), static_cast<std::uint32_t>(t.lead), collect_order(r.world, bx, by, false)}).ok);
    cache.refresh(r.world);
    EXPECT_EQ(lit(cache.sites.collect, bx, by), 0);
    r.st.card_idx = 0;
    EXPECT(rev3::press(r.screen->gang, ui::page_space(640, 480), book::kJcEditId));
    EXPECT(r.world.week_plan(t.hg).entries.empty());
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::CollectProtection));
    std::printf("  block (%d,%d): %d of 25 cells before, %d after Edit\n", bx, by, lit(raw.collect, bx, by), lit(cache.sites.collect, bx, by));
    EXPECT(cache.sites.collect.bits == raw.collect.bits);
    cache.refresh(r.world);
    EXPECT(cache.sites.collect.bits == raw.collect.bits);
}

// A game saved in the middle of planning: the orders already in the book have their ground off the pages again.
GOC_TEST(v19_a_loaded_plan_keeps_its_ground_off_the_map) {
    BookRig r("v19l");
    if (!r.load()) { std::printf(kSkip); return; }
    const Team t = team_of(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    r.st.strip_cover.refresh(r.world);
    int bx = -1, by = -1;
    EXPECT(collect_block(r.st.strip_cover.sites, r.world, &bx, &by));
    if (bx < 0) return;
    const int before = lit(r.st.strip_cover.sites.collect, bx, by);
    EXPECT(r.cmd.issue_order({static_cast<std::uint32_t>(t.hg), static_cast<std::uint32_t>(t.lead), collect_order(r.world, bx, by, false)}).ok);
    const std::filesystem::path file = goctest::temp_fixture("v19_plan_save");
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, file.string()));
    BookRig b("v19l2");
    EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
    EXPECT(b.world.planning());
    EXPECT_EQ(b.world.week_plan(t.hg).entries.size(), std::size_t{1});
    b.st.strip_cover.refresh(b.world);
    EXPECT_EQ(lit(sites_of(b.world, b.human()).collect, bx, by), before);
    EXPECT_EQ(lit(b.st.strip_cover.sites.collect, bx, by), 0);
    EXPECT(b.cmd.plan_remove({static_cast<std::uint32_t>(t.hg), 0}).ok);
    b.st.strip_cover.refresh(b.world);
    EXPECT_EQ(lit(b.st.strip_cover.sites.collect, bx, by), before);
}

// The original's list (0x688AD0): a Patrol has no page to leave, a Set Up leaves with its footprint.
GOC_TEST(v19_which_orders_take_their_ground_off_the_map) {
    BookRig r("v19k");
    if (!r.load()) { std::printf(kSkip); return; }
    const auto cells = [&](const Order& o) {
        int n = 0;
        for (const std::uint8_t b : goc::game::booked_ground(r.world, o)) n += b;
        return n;
    };
    Order o = collect_order(r.world, 4, 4, true);
    EXPECT(cells(o) >= 9);
    o.kind = OrderKind::Patrol;
    EXPECT_EQ(cells(o), 0);
    o.kind = OrderKind::RunBusiness;
    EXPECT_EQ(cells(o), 0);
    Order s;
    s.kind = OrderKind::SetUpBusiness;
    s.dest_col = 22;
    s.dest_row = 22;
    s.setup_mode = 2;
    s.bkind = 3;
    EXPECT_EQ(cells(s), 1);   // an illegal one: the block's centre
    EXPECT(r.world.econ_state() != nullptr);
    if (!r.world.econ_state()) return;
    s.setup_mode = 6;
    s.bkind = 0;
    EXPECT_EQ(book::setup_size(*r.world.econ_state(), 6, 0), 9);   // a warehouse fills the inner 3x3
    EXPECT_EQ(cells(s), 9);
}
