// (2026-11-30): the bomb order spends the TEAM's dynamite, as retail.
// Playtest report: a team given dynamite and ordered to bomb walked out and said it needed
// dynamite. The booking counts the crew head's +0x198 (0x4917D0 @0x491F8A, Entity::lt_armory[5])
// but the exec refused on, and spent, the gang's +0x340 pool, which the give had emptied.
// Retail: 0x4D2950 has no stock test and spends [[this+0xC0]+0x198] when it or the gang's
// +0x340 is above 0 (@0x4D2CC8 plant, @0x4D31FE throw); the book moves a stick pool -> head
// when the team has no spare (0x5B9C00 @0x5BA03E) and a cancel hands a spare back (0x5BA630
// @0x5BA6CF); the AI planner's -6 hands its lieutenant one (0x6D4690 L858). BM1.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool bm1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> bm1_scene1() {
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

std::vector<Entity>& bm1_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A live class-28 head (no crew leader of his own) of the wanted side, standing on the map.
std::size_t bm1_head(World& w, bool human) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 28) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (w.gangs()[static_cast<std::size_t>(e.gang)].human != human) continue;
        if (e.crew_leader_index1 != 0 || e.custody || e.arrested || e.aboard) continue;
        if (!w.orders().queue(i) || !goctest::link_test_man(w, i)) continue;
        return i;
    }
    return SIZE_MAX;
}

// The nearest business master 6..25 cells from `me` not run by his gang, with a door.
bool bm1_pick_business(World& w, const Entity& me, int& dc, int& dr) {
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

goc::core::Order bm1_bomb(int dc, int dr, bool plant) {
    goc::core::Order o;
    o.kind = OrderKind::BombBusiness;
    o.flags = plant ? static_cast<std::uint32_t>(goc::core::kOrderAreaSmall) : 0u;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    return o;
}

struct BombRun {
    bool refused = false;   // a -6 feedback for the bomb
    bool flew = false;      // an armed kind-3 projectile in flight
    bool ended = false;     // the order left the queue
    int ticks = 0;
};

BombRun bm1_run_bomb(World& w, std::size_t unit, int max_ticks) {
    BombRun r;
    for (; r.ticks < max_ticks; ++r.ticks) {
        w.debug_run_ticks(1);
        for (const auto& fb : w.orders().feedback())
            if (fb.kind == OrderKind::BombBusiness &&
                fb.reason == goc::core::kRefusalNotEnoughBombs)
                r.refused = true;
        for (const auto& p : w.fire().projectiles())
            if (p.kind == 3 && p.armed && (p.vel_x != 0 || p.vel_y != 0)) r.flew = true;
        const goc::core::OrderQueue* q = w.orders().queue(unit);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        if (!cur || cur->kind != OrderKind::BombBusiness) {
            r.ended = true;
            break;
        }
    }
    return r;
}

}  // namespace

// The report's case end to end: the human gang's pool holds one stick, cmd27 gives it to a
// lieutenant (pool 0, head 1), the booking accepts the Bomb (0x4917D0 reads the head's +0x198),
// and the lieutenant walks out and throws it: no -6 at the exec, the throw flies, and the stick
// spent is the head's (+0x198 1 -> 0), the gang's pool untouched (0x4D2950 @0x4D31FE).
GOC_TEST(bm1_given_dynamite_team_bombs_and_spends_its_own_stick) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = bm1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = bm1_head(*w, true);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = bm1_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 1);
    all[lt].lt_armory[5] = 0;
    EXPECT(w->res_apply(27, static_cast<std::uint32_t>(lt) + 1, 5, 0));   // give dynamite
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 0);
    EXPECT_EQ(all[lt].lt_armory[5], 1);
    int dc = -1, dr = -1;
    EXPECT(bm1_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    goc::core::Order o = bm1_bomb(dc, dr, false);   // the throw arm
    goc::core::Order probe = o;
    EXPECT_EQ(w->booking_refusal(g, lt, probe), goc::core::kRefusalNone);
    w->orders().clear_feedback();
    w->orders().clear(lt);
    w->orders().assign(lt, o);
    const BombRun r = bm1_run_bomb(*w, lt, 8000);
    std::printf("  site (%d,%d): refused %d, flew %d, ended %d at tick %d; head +0x198 %d, pool "
                "%d\n",
                dc, dr, r.refused ? 1 : 0, r.flew ? 1 : 0, r.ended ? 1 : 0, r.ticks,
                all[lt].lt_armory[5], w->armory(g)[World::kArmoryBomb]);
    EXPECT(!r.refused);
    EXPECT(r.ended);
    EXPECT(r.flew);
    EXPECT_EQ(all[lt].lt_armory[5], 0);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 0);
}

// The plant arm spends the same stick (@0x4D2CC8, the 0x408C1A success arm): a member of the
// lieutenant's crew plants; the stick comes off his crew head (+0xC0), not off the member.
GOC_TEST(bm1_crew_member_plant_spends_the_heads_stick) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = bm1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = bm1_head(*w, true);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = bm1_people(*w);
    // A man of the human gang standing on the map whose crew head (+0xC0) is someone else: he
    // plants, his head pays. Fall back to drafting one onto `lt` (the 0x48DE90 link).
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (i == lt || e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.aboard ||
            e.gang != all[lt].gang || e.raw_tag != 29 || e.custody || e.arrested ||
            !w->orders().queue(i))
            continue;
        man = i;
    }
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    all[man].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    EXPECT_EQ(goc::core::crew_head_of(all, static_cast<std::uint32_t>(man) + 1),
              static_cast<std::uint32_t>(lt) + 1);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 0);
    all[lt].lt_armory[5] = 2;
    all[man].lt_armory[5] = 0;
    int dc = -1, dr = -1;
    EXPECT(bm1_pick_business(*w, all[man], dc, dr));
    if (dc < 0) return;
    w->orders().clear_feedback();
    w->orders().clear(man);
    w->orders().assign(man, bm1_bomb(dc, dr, true));
    bool planted = false;
    int t = 0;
    for (; t < 8000; ++t) {
        w->debug_run_ticks(1);
        for (const auto& p : w->fire().projectiles())
            if (p.kind == 3 && p.col == dc && p.row == dr) planted = true;
        const goc::core::OrderQueue* q = w->orders().queue(man);
        if (!q || !q->has_current() || planted) break;
    }
    std::printf("  site (%d,%d): planted %d at tick %d; head +0x198 %d, man %d, pool %d\n", dc,
                dr, planted ? 1 : 0, t, all[lt].lt_armory[5], all[man].lt_armory[5],
                w->armory(g)[World::kArmoryBomb]);
    EXPECT(planted);
    EXPECT_EQ(all[lt].lt_armory[5], 1);
    EXPECT_EQ(all[man].lt_armory[5], 0);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 0);
}

// A team with no dynamite and an empty pool is refused at the booking (0x4917D0 -6), and the
// book moves nothing. The exec itself never refuses (0x4D2950 has no stock test): an order put
// straight on the queue with none anywhere still goes out and throws, spending nothing (the
// fallback's `v > 0 || pool > 0` is false).
GOC_TEST(bm1_no_dynamite_is_refused_at_booking_not_at_the_exec) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = bm1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = bm1_head(*w, true);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    EXPECT(!w->entities().all()[lt].no_employer);
    auto& all = bm1_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 0);
    all[lt].lt_armory[5] = 0;
    int dc = -1, dr = -1;
    EXPECT(bm1_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    const goc::core::Order o = bm1_bomb(dc, dr, false);
    w->book_team_bomb(g, lt, o);   // nothing to move
    EXPECT_EQ(all[lt].lt_armory[5], 0);
    goc::core::Order probe = o;
    EXPECT_EQ(w->booking_refusal(g, lt, probe), goc::core::kRefusalNotEnoughBombs);
    w->orders().clear_feedback();
    w->orders().clear(lt);
    w->orders().assign(lt, o);
    const BombRun r = bm1_run_bomb(*w, lt, 8000);
    std::printf("  exec with none: refused %d, flew %d, ended %d; head %d pool %d\n",
                r.refused ? 1 : 0, r.flew ? 1 : 0, r.ended ? 1 : 0, all[lt].lt_armory[5],
                w->armory(g)[World::kArmoryBomb]);
    EXPECT(!r.refused);
    EXPECT(r.flew);
    EXPECT_EQ(all[lt].lt_armory[5], 0);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 0);
}

// Retail's fallback arithmetic (@0x4D31FE-@0x4D321F): a head with none while the gang's pool
// holds sticks still spends, into -1; the pool is only read.
GOC_TEST(bm1_exec_fallback_spends_the_head_into_minus_one) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = bm1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = bm1_head(*w, false);   // an AI lieutenant (the AI path)
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = bm1_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 3);
    all[lt].lt_armory[5] = 0;
    int dc = -1, dr = -1;
    EXPECT(bm1_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    w->orders().clear_feedback();
    w->orders().clear(lt);
    w->orders().assign(lt, bm1_bomb(dc, dr, false));
    const BombRun r = bm1_run_bomb(*w, lt, 8000);
    std::printf("  AI head with none, pool 3: flew %d; head %d pool %d\n", r.flew ? 1 : 0,
                all[lt].lt_armory[5], w->armory(g)[World::kArmoryBomb]);
    EXPECT(r.flew);
    EXPECT_EQ(all[lt].lt_armory[5], -1);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 3);
}

// The book's move (0x5B9C00 @0x5BA03E-@0x5BA083) and the cancel's hand-back (0x5BA630
// @0x5BA6CF-@0x5BA709), in planning: with the pool at 2 and the head at 0, booking a Bomb moves
// one stick (head 1, pool 1); a second Bomb finds no spare (1 - 1 booked) and moves another
// (head 2, pool 0); removing one leaves a spare (2 - 1) and hands it back (head 1, pool 1).
GOC_TEST(bm1_book_moves_a_stick_and_cancel_hands_it_back) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = bm1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    w->set_planning_enabled(true);
    w->enter_planning();
    EXPECT(w->planning());
    const std::size_t lt = bm1_head(*w, true);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = bm1_people(*w);
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 2);
    all[lt].lt_armory[5] = 0;
    int dc = -1, dr = -1;
    EXPECT(bm1_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    const std::size_t before = w->week_plan(g).entries.size();
    EXPECT_EQ(w->plan_assign(g, lt, bm1_bomb(dc, dr, false)), goc::core::kRefusalNone);
    const int head1 = all[lt].lt_armory[5], pool1 = w->armory(g)[World::kArmoryBomb];
    EXPECT_EQ(w->plan_assign(g, lt, bm1_bomb(dc, dr, true)), goc::core::kRefusalNone);
    const int head2 = all[lt].lt_armory[5], pool2 = w->armory(g)[World::kArmoryBomb];
    EXPECT_EQ(w->week_plan(g).entries.size(), before + 2);
    EXPECT(w->plan_remove(g, before + 1));
    const int head3 = all[lt].lt_armory[5], pool3 = w->armory(g)[World::kArmoryBomb];
    std::printf("  book 1: head %d pool %d; book 2: head %d pool %d; cancel: head %d pool %d\n",
                head1, pool1, head2, pool2, head3, pool3);
    EXPECT_EQ(head1, 1);
    EXPECT_EQ(pool1, 1);
    EXPECT_EQ(head2, 2);
    EXPECT_EQ(pool2, 0);
    EXPECT_EQ(head3, 1);
    EXPECT_EQ(pool3, 1);
}

// The AI planner (0x6D4690, L858 `++v40[102]`): a Bomb its lieutenant's team cannot
// cover (-6) hands that lieutenant (the group's men[0], *v128) a stick and is re-offered. With
// every stick of gang 1 zeroed, two Bombs planned for one man: both are kept, the gang's +0x340
// gets its one +5, and the two sticks sit on ONE man of the gang, the team's head.
GOC_TEST(bm1_ai_planner_hands_its_lieutenant_the_sticks) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = bm1_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const int g = 1;
    EXPECT(!w->gangs()[static_cast<std::size_t>(g)].human);
    auto& all = bm1_people(*w);
    std::size_t u = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && u == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang == g && (all[i].raw_tag == 29 || all[i].raw_tag == 28) &&
            !all[i].custody && !all[i].arrested)
            u = i;
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    for (Entity& e : all)
        if (e.gang == g) e.lt_armory[5] = 0;
    w->debug_set_armory(static_cast<std::size_t>(g), World::kArmoryBomb, 0);
    goc::core::CapturedOrder c;
    c.unit_index1 = static_cast<std::uint32_t>(u) + 1;
    c.order.kind = OrderKind::BombBusiness;
    c.order.dest_col = static_cast<std::uint16_t>(all[u].fine_col + 3);
    c.order.dest_row = all[u].fine_row;
    c.order.crew = 1;
    const auto kept = w->debug_ai_schedule_week(static_cast<std::size_t>(g), {c, c});
    int bombs = 0;
    for (const auto& k : kept)
        if (k.order.kind == OrderKind::BombBusiness) ++bombs;
    int sticks = 0, holders = 0, top = 0;
    for (const Entity& e : all)
        if (e.gang == g && e.lt_armory[5] != 0) {
            sticks += e.lt_armory[5];
            ++holders;
            top = std::max(top, e.lt_armory[5]);
        }
    std::printf("  kept %d Bombs; gang +0x340 %d; sticks on the gang's men %d on %d man (max %d)\n",
                bombs, w->armory(static_cast<std::size_t>(g))[World::kArmoryBomb], sticks, holders,
                top);
    EXPECT_EQ(bombs, 2);
    EXPECT_EQ(w->armory(static_cast<std::size_t>(g))[World::kArmoryBomb], 5);
    EXPECT_EQ(sticks, 2);
    EXPECT_EQ(holders, 1);
}

// A Bomb that the week has no room for. The original leaves the stick it moved for it with the team, and
// goes on counting it; the other teams cannot use it. Fresh orders, and the Yes to "You've already got...".
GOC_TEST(fixes_a_refused_bomb_order_gives_its_dynamite_back) {
    if (!bm1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool fix : {false, true})
        for (const bool ask : {false, true})
            for (const int own : {0, 3}) {   // 3 = the team has sticks of its own
                auto w = bm1_scene1();
                EXPECT(w.has_value());
                if (!w) return;
                wire_app_combat_tables(*w);
                w->reanchor_systems();
                w->set_fix_original_bugs(fix);
                w->set_planning_enabled(true);
                w->enter_planning();
                const std::size_t lt = bm1_head(*w, true);
                EXPECT(lt != SIZE_MAX);
                if (lt == SIZE_MAX) return;
                auto& all = bm1_people(*w);
                const std::size_t g = static_cast<std::size_t>(all[lt].gang);
                w->debug_set_armory(g, World::kArmoryBomb, 9);
                all[lt].lt_armory[5] = own;
                all[lt].lt_bombs_counted = 0;
                int dc = -1, dr = -1;
                EXPECT(bm1_pick_business(*w, all[lt], dc, dr));
                if (dc < 0) return;
                const goc::core::Order o = bm1_bomb(dc, dr, false);
                const std::size_t before = w->week_plan(g).entries.size();
                const auto book = [&] {
                    if (!ask) return w->plan_assign(g, lt, o);
                    const std::size_t at = w->plan_book_raw(g, lt, o);
                    w->plan_group_time(g, lt);
                    return w->plan_gate_booked(g, at, nullptr);
                };
                int taken = 0, r = 0;
                while (taken < 9 && (r = book()) == goc::core::kRefusalNone) ++taken;
                const int held = all[lt].lt_armory[5], pool = w->armory(g)[World::kArmoryBomb];
                std::printf("  fix %d, asked %d, own %d: %d booked, then %d; team %d, gang %d, counted %d\n", fix, ask,
                            own, taken, r, held, pool, all[lt].lt_bombs_counted);
                EXPECT(taken > 0 && taken < 9 && r < 0);
                EXPECT_EQ(w->week_plan(g).entries.size(), before + static_cast<std::size_t>(taken));
                EXPECT_EQ(held + pool, own + 9);
                // (With the question the order is counted before the stick is moved: 0x5B9C00 L139, then @0x5BA03E.)
                const int needed = std::max(own, taken), moved_too_many = ask || own <= taken ? 1 : 0;
                EXPECT_EQ(held, needed + (fix ? 0 : moved_too_many));
                EXPECT_EQ(all[lt].lt_bombs_counted, taken + (fix ? 0 : 1));
                // Again: the original takes no further stick (it counts its own refused one), nor does the fix.
                EXPECT(book() < 0);
                EXPECT_EQ(all[lt].lt_armory[5], held + (fix ? 0 : held <= taken + 1 ? 1 : 0));
                // An accepted order that is cancelled gives its stick back in both.
                const int team = all[lt].lt_armory[5];
                EXPECT(w->plan_remove(g, w->week_plan(g).entries.size() - 1));
                EXPECT_EQ(all[lt].lt_armory[5], team - 1);
            }
}
