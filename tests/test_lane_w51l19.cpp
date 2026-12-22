// L19 (2026-12-03): orders - (the collect refusal books the person occupier),
// (the recruit walk-out bit on a free man), A (the Recruiting band names the
// class), (the throw hold's bark and the phase-1 Wait arm).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/orders/orders.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/world_queries.h"
#include "rev3_rig.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool w19_install_present() {
    std::error_code ec;
    return fs::exists(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", ec);
}

std::optional<World> w19_scene1() {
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

std::vector<Entity>& w19_people(World& w) { return w.entities_mutable().all_mutable(); }

std::size_t w19_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

void w19_run_order(World& w, std::size_t ent, const goc::core::Order& o, int max_ticks = 3000) {
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    for (int t = 0; t < max_ticks && w.orders().queue(ent)->has_current(); ++t)
        w.debug_run_ticks(1);
}

bool w19_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = w19_people(w);
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (w.movement().walkable(tc + dx, tr + dy)) {
                    all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                    all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

// A type-3 / 9 master of the inner 3x3 racketed by `g`, a till to pay from, and a rival's
// stationed manager (a live class-28 man of another gang) as its runner.
struct C12Rig {
    std::optional<World> w;
    std::size_t thug = SIZE_MAX, rival = SIZE_MAX;
    goc::core::Cell* biz = nullptr;
    goc::core::Cell* keeper = nullptr;   // the sweep's candidate (a class-15 shop of the same block)
    int g = 0;
};

bool w19_c12_rig(C12Rig& r) {
    r.w = w19_scene1();
    if (!r.w) return false;
    auto& all = w19_people(*r.w);
    for (std::size_t i = 0; i < all.size() && r.thug == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && all[i].gang <= 3)
            r.thug = i;
    if (r.thug == SIZE_MAX) return false;
    r.g = all[r.thug].gang;
    for (std::size_t i = 0; i < all.size() && r.rival == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 28 &&
            all[i].gang >= 0 && all[i].gang <= 3 && all[i].gang != r.g)
            r.rival = i;
    if (r.rival == SIZE_MAX) return false;
    // Restaged (0x4CD730): the sweep needs a kind-7 candidate (0x4D8EA0 case 7:
    // a type 3 / 9 cell racketed by us whose occupier is a class-15 keeper, flags & 11 clear) or
    // it ends at phase 4 unserved. The runner's cell (class 28 / 30) is no candidate, so a second
    // type-3 / 9 master of the same block's inner 3x3 is the keeper the order stands at; ph3's
    // first tick then serves EVERY racketed cell of that block from the stand, the runner's cell
    // among them - the refusal arm under test.
    std::map<std::pair<int, int>, std::vector<goc::core::Cell*>> blocks;
    for (auto& c : const_cast<goc::core::CityGrid*>(r.w->grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const int sc = c.fine_col % 5, sr = c.fine_row % 5;
        if (sc < 1 || sc > 3 || sr < 1 || sr > 3) continue;
        if (c.type != 3 && c.type != 9) continue;
        if (c.runner_gang >= 0 || c.premises) continue;
        blocks[{c.fine_col / 5, c.fine_row / 5}].push_back(&c);
    }
    for (auto& kv : blocks)
        if (kv.second.size() >= 2) {
            r.keeper = kv.second[0];
            r.biz = kv.second[1];
            break;
        }
    if (!r.biz || !r.keeper) return false;
    goc::core::Cell& k = *r.keeper;
    k.racket_gang = static_cast<std::int8_t>(r.g);
    k.racket_level = 2;
    k.biz_till = 5000;
    k.order_flags = 0;
    k.occupied = true;   // vt+0xA8: the class-15 keeper
    goc::core::Cell& b = *r.biz;
    b.racket_gang = static_cast<std::int8_t>(r.g);
    b.racket_level = 2;
    b.biz_till = 5000;
    b.order_flags = 0;
    b.runner_gang = static_cast<std::int8_t>(all[r.rival].gang);
    b.runner_entity = static_cast<std::uint32_t>(r.rival) + 1;
    return w19_park_near(*r.w, r.thug, k.fine_col, k.fine_row);
}

goc::core::Order w19_collect(const goc::core::Cell& b) {
    goc::core::Order col;
    col.kind = OrderKind::CollectProtection;
    col.dest_col = b.fine_col;
    col.dest_row = b.fine_row;
    return col;
}

}  // namespace

// 0x4CD730 @0x4CDBDB-@0x4CDBEE, the refusal's else arm: vt+0x6C(g, 16) with ecx = the
// occupier itself (0x401942 -> 0x5A2B10 in every class's vtable). A cell run by a rival's
// stationed manager refuses the collector and the manager's own +0x18[g] takes the +16.
GOC_TEST(w51_c12_collect_refusal_books_the_runner) {
    if (!w19_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    C12Rig r;
    EXPECT(w19_c12_rig(r));
    if (!r.w || !r.biz || r.thug == SIZE_MAX) return;
    auto& all = w19_people(*r.w);
    Entity& man = all[r.rival];
    man.attitude_hostility[static_cast<std::size_t>(r.g)] = 100;
    const std::int32_t till0 = r.biz->biz_till;
    const std::int32_t carry0 = all[r.thug].till;
    const std::int32_t keeper_till0 = r.keeper->biz_till;
    const std::uint8_t occ0 = r.biz->occ_hostility[static_cast<std::size_t>(r.g)];
    w19_run_order(*r.w, r.thug, w19_collect(*r.biz));
    EXPECT_EQ(static_cast<int>(man.attitude_hostility[static_cast<std::size_t>(r.g)]), 116);
    EXPECT(r.biz->order_flags & 8);
    EXPECT_EQ(r.biz->biz_till, till0);
    // The keeper's cell (the sweep's candidate) pays what the carry gains; the runner's pays nothing.
    EXPECT_EQ(all[r.thug].till - carry0, keeper_till0 - r.keeper->biz_till);
    EXPECT_EQ(static_cast<int>(r.biz->occ_hostility[static_cast<std::size_t>(r.g)]),
              static_cast<int>(occ0));
    // The byte saturates at 255 (0x5A2B10).
    man.attitude_hostility[static_cast<std::size_t>(r.g)] = 250;
    r.biz->order_flags = 0;
    r.keeper->order_flags = 0;   // the keeper was served: a candidate again (flags & 11 clear)
    // . Since merge 141 (0x4C56E0 -> 0x565120) the
    // first order ends with the man standing ON the keeper's built cell (0x665A90's entry). A
    // second Collect started from there: 0x4D8950's spiral starts at r = 1 (the own cell is never
    // tested; 0x4D8950), the keeper is a single-cell building (no part cell forwards to it),
    // the runner's cell is no candidate (class 28), so retail finds none, returns his own Pos
    // (0x4CD730) and ends the order unserved and unreported. Retail, not a bug: the
    // keeper was just served and carries flags & 1 anyway.
    all[r.thug].fine_col = r.keeper->fine_col;
    all[r.thug].fine_row = r.keeper->fine_row;
    const std::int32_t keeper_till1 = r.keeper->biz_till;
    const std::int32_t carry1 = all[r.thug].till;
    w19_run_order(*r.w, r.thug, w19_collect(*r.biz));
    EXPECT(!r.w->orders().queue(r.thug)->has_current());
    EXPECT_EQ(static_cast<int>(man.attitude_hostility[static_cast<std::size_t>(r.g)]), 250);
    EXPECT_EQ(r.keeper->biz_till, keeper_till1);
    EXPECT_EQ(all[r.thug].till, carry1);
    EXPECT_EQ(static_cast<int>(r.keeper->order_flags & 11), 0);
    // From the street the same order serves (the keeper is a candidate again) and the byte
    // saturates.
    EXPECT(w19_park_near(*r.w, r.thug, r.keeper->fine_col, r.keeper->fine_row));
    w19_run_order(*r.w, r.thug, w19_collect(*r.biz));
    EXPECT_EQ(static_cast<int>(man.attitude_hostility[static_cast<std::size_t>(r.g)]), 255);
}

// A runner-less cell held by a gang (the command is the occupier) still books the
// command's own book, as before.
GOC_TEST(w51_c12_collect_refusal_dead_runner_books_the_command) {
    if (!w19_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    C12Rig r;
    EXPECT(w19_c12_rig(r));
    if (!r.w || !r.biz || r.thug == SIZE_MAX) return;
    auto& all = w19_people(*r.w);
    const int rg = all[r.rival].gang;
    all[r.rival].alive = false;   // cell_occupier: no live runner -> the command (class 30)
    const int h0 = r.w->gangs()[static_cast<std::size_t>(rg)].hostility[static_cast<std::size_t>(r.g)];
    const int a0 = all[r.rival].attitude_hostility[static_cast<std::size_t>(r.g)];
    w19_run_order(*r.w, r.thug, w19_collect(*r.biz));
    const int h1 = r.w->gangs()[static_cast<std::size_t>(rg)].hostility[static_cast<std::size_t>(r.g)];
    EXPECT(r.biz->order_flags & 8);
    EXPECT(h1 > h0 || h0 >= 255 - 16);   // the command's book took the +16
    EXPECT_EQ(static_cast<int>(all[r.rival].attitude_hostility[static_cast<std::size_t>(r.g)]), a0);
}

// 0x4CF0A0 @0x4CF482-@0x4CF49D sets +0x84 |= 0x100000 on any accepted target (no gang,
// employer or class test), so a FREE man the recruiter lists carries the walk-out bit; the
// rollover's reset (0x460300 L209, through 0x6CFB30's +0x27C walk) clears it before any hire.
GOC_TEST(w51_recruit_free_target_sets_walkout_bit_and_the_rollover_clears_it) {
    if (!w19_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w19_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int h = static_cast<int>(w19_human(*w));
    auto& all = w19_people(*w);
    std::size_t rec = SIZE_MAX, tgt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.arrested || e.custody) continue;
        if (rec == SIZE_MAX && e.gang == h && e.raw_tag == 29) rec = i;
        if (tgt == SIZE_MAX && e.gang >= 0 && e.gang <= 3 && e.gang != h && e.raw_tag == 29)
            tgt = i;
    }
    EXPECT(rec != SIZE_MAX && tgt != SIZE_MAX);
    if (rec == SIZE_MAX || tgt == SIZE_MAX) return;
    // The free man: no employer, on the reserve (city+0x124), beside the recruiter.
    all[tgt].gang = -1;
    all[tgt].no_employer = true;
    EXPECT(w19_park_near(*w, rec, all[rec].fine_col, all[rec].fine_row));
    all[tgt].fine_col = all[rec].fine_col;
    all[tgt].fine_row = all[rec].fine_row;
    all[tgt].loyalty = 0;
    all[tgt].leaving = false;
    all[rec].intelligence = 200;
    if (auto* c = const_cast<goc::core::Cell*>(w->grid()->at(all[tgt].fine_col, all[tgt].fine_row)))
        c->occ_fear[static_cast<std::size_t>(h)] = 0;
    goc::core::Order o;
    o.kind = OrderKind::Recruit;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    for (int t = 0; t < 600 && w->orders().queue(rec)->has_current(); ++t) w->debug_run_ticks(1);
    const auto& list = w->recruit_list(static_cast<std::size_t>(h));
    const bool listed =
        std::find(list.begin(), list.end(), static_cast<std::uint32_t>(tgt) + 1) != list.end();
    EXPECT(listed);
    EXPECT(all[tgt].gang < 0);
    EXPECT(all[tgt].leaving);
    EXPECT(!all[tgt].settled);
    // The rollover's reset reaches him through the +0x27C walk and clears the bit.
    w->debug_run_weekly_crew_morale();
    EXPECT(!all[tgt].leaving);
}

// A: 0x68E120 the Recruiting band names the class byte of the order.
GOC_TEST(w51_band_recruiting_names_the_class) {
    rev3::BookRig r("w51l19_band");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const int hg = r.human();
    const auto& all = r.world.entities().all();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == hg &&
            all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    const struct { int cls; const char* text; } rows[] = {
        {26, "Recruiting an accountant"}, {27, "Recruiting a lawyer"},
        {29, "Recruiting a hood"},        {16, "Recruiting"}};
    for (const auto& row : rows) {
        goc::core::Order o;
        o.kind = OrderKind::Recruit;
        o.recruit_class = static_cast<std::uint8_t>(row.cls);
        r.world.orders().clear(hood);
        r.world.orders().assign(hood, o);
        const std::string band = r.wq->order_band_text(hood);
        std::printf("  class %d -> \"%s\"\n", row.cls, band.c_str());
        EXPECT(band == row.text);
    }
}

namespace {

std::size_t w19_human_lieutenant(World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != 28) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (!w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (!w.orders().queue(i) || !goctest::link_test_man(w, i)) continue;
        return i;
    }
    return SIZE_MAX;
}

bool w19_pick_business(World& w, const Entity& me, int& dc, int& dr) {
    const auto& grid = *w.grid();
    int best = 1 << 20;
    dc = dr = -1;
    for (std::uint32_t row = 0; row < grid.fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid.fine_width(); ++col) {
            const goc::core::Cell* c = grid.at(col, row);
            if (!c || !c->is_business()) continue;
            if ((c->master_col != 0xFFFF || c->master_row != 0xFFFF) &&
                (c->master_col != col || c->master_row != row))
                continue;
            if (c->runner_gang == me.gang) continue;
            const int d = std::max(std::abs(static_cast<int>(col) - me.fine_col),
                                   std::abs(static_cast<int>(row) - me.fine_row));
            if (d < 6 || d > 25 || d >= best) continue;
            if (!w.civilians().has_door(static_cast<int>(col), static_cast<int>(row), w.movement()))
                continue;
            best = d;
            dc = static_cast<int>(col);
            dr = static_cast<int>(row);
        }
    return dc >= 0;
}

}  // namespace

// 0x4D2950 at the throw arm's phase 1 an officer watching his own
// position holds him on Stop(0, 166) and, for the LOCAL gang, barks (rand() & 1) + 2 (the
// consumer rolls the rand: the core pushes one kind-3 row per hold). The man first walks to
// his stand-off once; the officer then stands on his spot and the order is given again.
GOC_TEST(w51_throw_hold_barks_2_or_3_for_the_local_gang) {
    if (!w19_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w19_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = w19_human_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = w19_people(*w);
    int dc = -1, dr = -1;
    EXPECT(w19_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    std::size_t cop = SIZE_MAX;
    for (std::size_t k = 0; k < all.size() && cop == SIZE_MAX; ++k)
        if (all[k].kind == EntityKind::Person && all[k].alive && !all[k].aboard &&
            (all[k].raw_tag == 18 || all[k].raw_tag == 20))
            cop = k;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    // A class-20 officer: the human gang's police lawyer shields a class-17 / 18 officer from
    // the watch test (0x4C6A10), not a federal one.
    all[cop].raw_tag = 20;
    const std::uint16_t far_c = all[cop].fine_col, far_r = all[cop].fine_row;
    const auto bomb = [&] {
        w->debug_set_armory(static_cast<std::size_t>(all[lt].gang), goc::core::kOrderBombSlot, 5);
        goc::core::Order o;
        o.kind = OrderKind::BombBusiness;
        o.flags = 0;
        o.dest_col = static_cast<std::uint16_t>(dc);
        o.dest_row = static_cast<std::uint16_t>(dr);
        w->orders().clear(lt);
        w->orders().assign(lt, o);
    };
    // Stage 1: no officer near; he walks to the stand-off and the throw goes ahead.
    bomb();
    int t1 = 0;
    for (; t1 < 8000; ++t1) {
        w->debug_run_ticks(1);
        const goc::core::Order* cur = w->orders().queue(lt)->current();
        if (!cur || cur->kind != OrderKind::BombBusiness || cur->phase() >= 2) break;
    }
    EXPECT(t1 < 8000);
    for (int t = 0; t < 400; ++t) w->debug_run_ticks(1);   // the throw and the order's end
    (void)w->orders().take_employ_police_barks();
    // Stage 2: an officer stands on his spot; the same order again. THROWFIX (staging, not a
    // rule): the officer is a beat cop (a Patrol order), so writing his position alone does not
    // hold - the mover walks him on along his beat. And the cell the man's walk to the site ends
    // on (the phase-1 test point, 0x403F44(this + 1)) is route luck: either street cell beside
    // the site's door, and from the other one the line test (0x609200) can be blocked by the
    // building's corner. So he is taken off his beat (no order, a fresh standing agent, the
    // mover's hold) and kept on the man's own cell until the first hold, then sent far off.
    w->orders().clear(lt);
    w->orders().clear(cop);
    w->movement().reset_agent(cop);
    w->movement().set_pinned(cop, true);
    const auto stand_on_him = [&] {
        all[cop].fine_col = all[lt].fine_col;
        all[cop].fine_row = all[lt].fine_row;
        all[cop].sub_x = all[lt].sub_x;
        all[cop].sub_y = all[lt].sub_y;
    };
    stand_on_him();
    for (int t = 0; t < 40; ++t) w->debug_run_ticks(1);   // the look index sees him
    bomb();
    int barks = 0, other = 0, ticks = 0;
    for (; ticks < 8000; ++ticks) {
        if (barks == 0) stand_on_him();
        w->debug_run_ticks(1);
        for (const auto& b : w->orders().take_employ_police_barks()) {
            if (b.kind == 3 && b.entity_index == lt) ++barks;
            else ++other;
        }
        const goc::core::Order* cur = w->orders().queue(lt)->current();
        if (!cur || cur->kind != OrderKind::BombBusiness) break;
        if (barks > 0 && cur->phase() == 0 && ticks > 0) {
            all[cop].fine_col = far_c;   // he leaves; the Stop(0, 166) still counts down
            all[cop].fine_row = far_r;
        }
        if (cur->phase() >= 2) break;
    }
    std::printf("  stage 2: %d ticks, throw-hold barks %d (other %d)\n", ticks, barks, other);
    EXPECT(barks >= 1);
    EXPECT(barks <= 2);
    EXPECT_EQ(other, 0);
}

// The order's bit 8 (the card's Wait) at the throw arm's phase 1: the bit is
// cleared and 0x4DC130 holds him (the kind-0x1E order over the bomb), BEFORE the police test
// (0x4D2950 L320 before L326): no officer is near, and the hold still comes. Releasing it
// resumes the bomb with the bit spent.
GOC_TEST(w51_bomb_wait_option_holds_at_the_site_until_continue) {
    if (!w19_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w19_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = w19_human_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = w19_people(*w);
    int dc = -1, dr = -1;
    EXPECT(w19_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    w->debug_set_armory(static_cast<std::size_t>(all[lt].gang), goc::core::kOrderBombSlot, 5);
    goc::core::Order o;
    o.kind = OrderKind::BombBusiness;
    o.flags = goc::core::kOrderNoDistract;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().clear(lt);
    w->orders().assign(lt, o);
    bool held = false;
    for (int t = 0; t < 8000 && !held; ++t) {
        w->debug_run_ticks(1);
        const goc::core::OrderQueue* q = w->orders().queue(lt);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        if (cur && cur->kind == OrderKind::GuardPosition) held = true;
        if (!cur) break;
    }
    EXPECT(held);
    if (!held) return;
    // He stays while held; the bomb waits on his queue with the bit cleared.
    for (int t = 0; t < 200; ++t) w->debug_run_ticks(1);
    {
        const goc::core::Order* cur = w->orders().queue(lt)->current();
        EXPECT(cur && cur->kind == OrderKind::GuardPosition);
    }
    EXPECT(w->orders().release_hold(lt));
    bool resumed = false;
    for (int t = 0; t < 400 && !resumed; ++t) {
        w->debug_run_ticks(1);
        const goc::core::Order* cur = w->orders().queue(lt)->current();
        if (cur && cur->kind == OrderKind::BombBusiness) {
            resumed = true;
            EXPECT((cur->flags & goc::core::kOrderNoDistract) == 0);
        }
    }
    EXPECT(resumed);
}