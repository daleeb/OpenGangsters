// Lane ORD7 (2026-12-01): the orders / protection / business-value findings of the
// 2026-12 logic review.
//  - a team man's Die 0x6F84B0 takes his gun out of his lieutenant's armory first.
//  - the racket tier is the raw block byte (level 0 stays 0).
//  - the panel quote vt+0xE0 = 0x626CA0 (6/5 when occupied) and the banked vt+0xE8.
//  - Economics row 128 (Engineers) prices on the Buy card.
//  - the Donate settle 0x4CE3A0 calms the chief / press, not the gang's men.
//  - the Bribe card's vt+0x64 price.
//  - the street Kill tests the man's own gun (0x6DA370), no GroupTime.
//  - Run Business stands posted until the rollover report (0x4C7DE0 case 2).
//  - 0x4917D0 pass 2 (the preferred person's -4 / group -1).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/map/gang_host.h"
#include "core/move/reporter_patrol.h"
#include "core/orders/group_time.h"
#include "core/police/witness.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

std::unique_ptr<World> ord7_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

CityGrid& ord7_grid(World& w) { return *const_cast<CityGrid*>(w.grid()); }

// An unowned, occupied civilian type-3 business master (no works, not vacant).
Cell* ord7_civil_business(World& w) {
    for (Cell& c : ord7_grid(w).cells_mutable()) {
        if (c.type != 3 || !c.is_business() || c.runner_gang >= 0 || c.racket_gang >= 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.closed_weeks != 0 || c.works_state != 0 || c.vacant || !c.occupied) continue;
        if (!w.economy() || !w.economy()->valid_kind(c.biz_kind)) continue;
        return &c;
    }
    return nullptr;
}

std::size_t ord7_person(const World& w, int gang, int tag, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == gang && all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

bool ord7_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = w.entities_mutable().all_mutable();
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

void ord7_run(World& w, std::size_t ent, const Order& o, int ticks) {
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    for (int t = 0; t < ticks && w.orders().queue(ent)->has_current(); ++t) w.debug_run_ticks(1);
}

}  // namespace

// 0x6F84B0: the dead man's +0xC0 lieutenant's dword for his +0xC4 code first;
// the gang's word only when the lieutenant holds none.
GOC_TEST(ord7_ai3_team_death_takes_the_lieutenants_gun_first) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = w->entities_mutable().all_mutable();
    std::size_t lt = SIZE_MAX, man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 28 &&
            all[i].type_index == 31 && all[i].gang >= 0)
            lt = i;
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    const int g = all[lt].gang;
    man = ord7_person(*w, g, 29);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    const int ls = goc::core::lt_armory_slot(9), gs = goc::core::gun_armory_slot(9);
    all[man].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    all[lt].lt_armory[static_cast<std::size_t>(ls)] = 1;
    w->debug_set_armory(static_cast<std::size_t>(g), gs, 5);
    all[man].weapon = 9;
    all[man].alive = false;
    w->debug_die_weapon(static_cast<std::uint32_t>(man) + 1);   // The gun goes inside the Die
    EXPECT_EQ(all[lt].lt_armory[static_cast<std::size_t>(ls)], 0);
    EXPECT_EQ(w->armory(static_cast<std::size_t>(g))[gs], 5);
    EXPECT_EQ(static_cast<int>(all[man].weapon), 0);
    // The lieutenant holds none now: the next one comes off the gang's word.
    const std::size_t man2 = ord7_person(*w, g, 29, man);
    if (man2 != SIZE_MAX) {
        all[man2].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
        all[man2].weapon = 9;
        all[man2].alive = false;
        w->debug_die_weapon(static_cast<std::uint32_t>(man2) + 1);
        EXPECT_EQ(all[lt].lt_armory[static_cast<std::size_t>(ls)], 0);
        EXPECT_EQ(w->armory(static_cast<std::size_t>(g))[gs], 4);
    }
}

// The install stamps the raw block byte (0x4DD9C0 / 0x6272B0), so Zero stays 0.
GOC_TEST(ord7_econ2_zero_block_racket_level_stays_zero) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    Cell* c = ord7_civil_business(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    CityGrid& grid = ord7_grid(*w);
    auto* tiers = grid.block_prot_levels_mutable(c->fine_col / 5u, c->fine_row / 5u);
    EXPECT(tiers != nullptr);
    if (!tiers) return;
    (*tiers)[1] = 0;
    goc::core::host_takes_racket(grid, *c, 1);
    EXPECT_EQ(static_cast<int>(c->racket_gang), 1);
    EXPECT_EQ(static_cast<int>(c->racket_level), 0);   // was 2 ("unset")
    (*tiers)[2] = 3;
    goc::core::host_takes_racket(grid, *c, 2);
    EXPECT_EQ(static_cast<int>(c->racket_level), 3);
}

// vt+0xE0 = 0x626CA0 (the popup / sell confirm) and vt+0xE8 = 0x626FA0 (the bank).
GOC_TEST(ord7_econ4_panel_quote_is_626ca0) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    Cell* c = ord7_civil_business(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    const int v = w->sale_value_at(c->fine_col, c->fine_row);
    EXPECT(v > 0);
    EXPECT_EQ(w->cell_quote_value(c->fine_col, c->fine_row), 6 * v / 5);   // occupied
    c->vacant = true;
    EXPECT_EQ(w->cell_quote_value(c->fine_col, c->fine_row), v);           // vacant
    c->vacant = false;
    c->works_state = 3;                                                    // ruins
    EXPECT_EQ(w->cell_quote_value(c->fine_col, c->fine_row),
              w->economy()->quote_empty_land(c->land_value));
    c->works_state = 0;
    // The banked figure is priced after the fresh keeper's install: no manager pct, no
    // market-share factor (stock: the factor for one owned is 100).
    EXPECT_EQ(w->sale_value_at(c->fine_col, c->fine_row, true), v);
    std::printf("  value %d, quote %d\n", v, 6 * v / 5);
}

// Economics row 128 (Engineers) has a Buy quote (0x5271C0 type 3, no kind-128 test).
GOC_TEST(ord7_econ5_engineers_have_a_buy_quote) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::game::WorldQueries wq(*w, nullptr, nullptr);
    int n = 0;
    for (const Cell& c : w->grid()->cells()) {
        if (c.type != 3 || c.biz_kind != 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0) continue;
        ++n;
        EXPECT(wq.buy_quote_at(c.fine_col, c.fine_row) > 0);   // was 0 -> the $500 settle
    }
    std::printf("  %d free Engineers masters\n", n);
    EXPECT(n > 0);
}

// The Donate settle 0x4CE3A0 at the rollover (0x49B700 case 8): chief 95%, press
// staff 90%, no gang member's suspicion; land value +16 at the target block.
GOC_TEST(ord7_ord1_donate_calms_chief_and_press_not_the_men) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int g = goc::game::human_gang_idx(*w);
    EXPECT(g >= 0);
    if (g < 0) return;
    // (lane people2): the done path books a Donate on the donor's +0xC0
    // (0x4C5D70 @0x4C5E74-@0x4C5E83) and on nobody without one, so the donor is a team man (the
    // retail order book plans for teams); the first raw-29 man of Scene1 is on no team.
    std::size_t donor = SIZE_MAX;
    for (std::size_t i = 0; i < w->entities().all().size() && donor == SIZE_MAX; ++i) {
        const Entity& m = w->entities().all()[i];
        if (m.kind == EntityKind::Person && m.alive && m.gang == g && m.raw_tag == 29 &&
            w->orders().own_team_link(static_cast<std::uint32_t>(i) + 1) != 0)
            donor = i;
    }
    Cell* c = ord7_civil_business(*w);
    EXPECT(donor != SIZE_MAX && c != nullptr);
    if (donor == SIZE_MAX || !c) return;
    auto& all = w->entities_mutable().all_mutable();
    for (Entity& m : all)
        if (m.gang == g) m.suspicion = 200;
    w->police_chief().a[static_cast<std::size_t>(g)] = 200;
    std::size_t rep = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].source_section == goc::core::ReporterPatrol::kReporterSource) {
            rep = i;
            all[i].attitude_hostility[static_cast<std::size_t>(g)] = 200;
            break;
        }
    const std::uint8_t lv0 = c->land_value;
    EXPECT(ord7_park_near(*w, donor, c->fine_col, c->fine_row));
    Order o;
    o.kind = OrderKind::DeliverMoney;
    o.dest_col = c->fine_col;
    o.dest_row = c->fine_row;
    o.money = 1000;
    // (lane teamsched): a booked Donate is the 0x48F860 schedule record (+0x0C 0x20, L83);
    // 0x4C5D70 books it on +0xC0 only with that bit.
    o.flags |= goc::core::kOrderReport;
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    ord7_run(*w, donor, o, 3000);
    // Nothing settles before the rollover's report.
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, 50000);
    w->debug_settle_week_buys();
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, 49000);
    EXPECT_EQ(static_cast<int>(w->police_chief().a[static_cast<std::size_t>(g)]), 190);
    // Scene1's stock orgs fail 0x660B70's cull test (their cell is no kind-0x8B master)
    // and the cull runs before the report walk (0x65FA00 L456 vs): the walker takes none.
    if (rep != SIZE_MAX)
        EXPECT_EQ(static_cast<int>(all[rep].attitude_hostility[static_cast<std::size_t>(g)]), 200);
    EXPECT_EQ(static_cast<int>(all[donor].suspicion), 200);
    EXPECT_EQ(static_cast<int>(c->land_value), std::min(255, lv0 + 16));
}

// r15 (0x4C8BB0 0x4CE040 ph3): the hand writes crime.txt row +0 into the
// order's +8; the Donate's countdown drops by tickScale each tick after the arrival and the done
// bit / booking come only when it is spent; the countdown rides the save (GOCS v273).
GOC_TEST(ord7_teamsched15_donate_counts_row0_down_then_books) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int g = goc::game::human_gang_idx(*w);
    EXPECT(g >= 0);
    if (g < 0) return;
    std::size_t donor = SIZE_MAX;
    for (std::size_t i = 0; i < w->entities().all().size() && donor == SIZE_MAX; ++i) {
        const Entity& m = w->entities().all()[i];
        if (m.kind == EntityKind::Person && m.alive && m.gang == g && m.raw_tag == 29 &&
            w->orders().own_team_link(static_cast<std::uint32_t>(i) + 1) != 0)
            donor = i;
    }
    Cell* c = ord7_civil_business(*w);
    EXPECT(donor != SIZE_MAX && c != nullptr);
    if (donor == SIZE_MAX || !c) return;
    EXPECT(ord7_park_near(*w, donor, c->fine_col, c->fine_row));
    Order o;
    o.kind = OrderKind::DeliverMoney;
    o.dest_col = c->fine_col;
    o.dest_row = c->fine_row;
    o.money = 1000;
    o.flags |= goc::core::kOrderReport;
    w->orders().clear(donor);
    w->orders().assign(donor, o);
    const int t0 = w->orders().queue(donor)->current()->timer;
    EXPECT(t0 > 0);
    EXPECT_EQ(t0, static_cast<int>(w->orders().hand_timer(OrderKind::DeliverMoney)));
    int prev = -1, ph3 = 0;
    for (int t = 0; t < 3000 && w->orders().queue(donor)->has_current(); ++t) {
        w->debug_run_ticks(1);
        const Order* cur = w->orders().queue(donor)->current();
        if (cur && cur->phase() == 3) {
            if (prev >= 0 && cur->timer > 0 && prev > 0)
                // the exec runs on the person-update cadence: a step is 0 or one tickScale
                EXPECT(prev - static_cast<int>(cur->timer) == 0 ||
                       prev - static_cast<int>(cur->timer) == w->orders().tick_scale());
            prev = cur->timer;
            ++ph3;
            if (ph3 == 3) {   // mid-countdown: the timer survives a save
                namespace fs2 = std::filesystem;
                const fs2::path p = goctest::temp_fixture("goc_teamsched15_donate");
                EXPECT(goc::core::save_world_state(*w, "Scene1", p.string()));
                auto w2 = ord7_scene1();
                EXPECT(w2 != nullptr);
                if (w2) {
                    EXPECT(goc::core::load_world_state(*w2, "Scene1", p.string()));
                    const Order* c2 = w2->orders().queue(donor)->current();
                    EXPECT(c2 != nullptr);
                    if (c2) EXPECT_EQ(static_cast<int>(c2->timer), static_cast<int>(cur->timer));
                }
            }
        }
    }
    EXPECT(ph3 >= t0 / std::max(1, w->orders().tick_scale()) - 1);   // not booked on arrival
}

// r17 (0x4CE040 phases 1 / 2): the arrival is phase 1 (0x4C56E0 walk-in, phase 2;),
// the next update is phase 2 (phase 3 + the entry 0x665A90) and only then the
// countdown runs. With the order's bit 8 (the card's Wait) set, phase 1 clears it and holds him
// (0x4DC130) instead of walking in.
GOC_TEST(ord7_teamsched17_donate_walks_in_through_phase_2_before_the_countdown) {
    for (int variant = 0; variant < 2; ++variant) {
        auto w = ord7_scene1();
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        const int g = goc::game::human_gang_idx(*w);
        EXPECT(g >= 0);
        if (g < 0) return;
        std::size_t donor = SIZE_MAX;
        for (std::size_t i = 0; i < w->entities().all().size() && donor == SIZE_MAX; ++i) {
            const Entity& m = w->entities().all()[i];
            if (m.kind == EntityKind::Person && m.alive && m.gang == g && m.raw_tag == 29 &&
                w->orders().own_team_link(static_cast<std::uint32_t>(i) + 1) != 0)
                donor = i;
        }
        Cell* c = ord7_civil_business(*w);
        EXPECT(donor != SIZE_MAX && c != nullptr);
        if (donor == SIZE_MAX || !c) return;
        EXPECT(ord7_park_near(*w, donor, c->fine_col, c->fine_row));
        Order o;
        o.kind = OrderKind::DeliverMoney;
        o.dest_col = c->fine_col;
        o.dest_row = c->fine_row;
        o.money = 1000;
        o.flags |= goc::core::kOrderReport;
        if (variant == 1) o.flags |= goc::core::kOrderNoDistract;
        w->orders().clear(donor);
        w->orders().assign(donor, o);
        bool saw2 = false, saw3 = false, three_before_two = false, wait_cleared = false, held = false;
        for (int t = 0; t < 3000 && w->orders().queue(donor)->has_current(); ++t) {
            w->debug_run_ticks(1);
            for (const Order* cur : {w->orders().queue(donor)->current()}) {
                // 0x4DC130: the hold (kind 0x1E) is his current order and the donation waits behind it,
                // its bit 8 cleared (B08: until Continue, not until the next hand-out).
                if (cur && cur->kind == OrderKind::GuardPosition && !w->orders().queue(donor)->pending().empty()) {
                    const Order& behind = w->orders().queue(donor)->pending().front();
                    held = behind.kind == OrderKind::DeliverMoney;
                    wait_cleared = wait_cleared || (behind.flags & goc::core::kOrderNoDistract) == 0;
                }
                if (!cur || cur->kind != OrderKind::DeliverMoney) continue;
                if (cur->phase() == 2) saw2 = true;
                if (cur->phase() == 3) {
                    if (!saw2) three_before_two = true;
                    saw3 = true;
                }
                if (variant == 1 && (cur->flags & goc::core::kOrderNoDistract) == 0)
                    wait_cleared = true;
            }
            if (saw3) break;
        }
        EXPECT(!three_before_two);
        if (variant == 0) {
            EXPECT(saw2);
            EXPECT(saw3);
        } else {
            EXPECT(wait_cleared);
            EXPECT(held);
            EXPECT(!saw3);
        }
    }
}

// The Bribe card's "With $X" = the target's vt+0x64 quote toward the human gang.
GOC_TEST(ord7_ord2_bribe_card_price_is_the_vt64_quote) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int g = goc::game::human_gang_idx(*w);
    EXPECT(g >= 0);
    if (g < 0) return;
    const goc::game::WorldQueries wq(*w, nullptr, nullptr);
    const auto& all = w->entities().all();
    int n = 0;
    for (std::size_t i = 0; i < all.size() && n < 8; ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive || all[i].gang == g) continue;
        const int q = goc::core::value_score_person(all[i], static_cast<std::uint32_t>(i) + 1, g,
                                                    &w->justice(), w->constants());
        EXPECT_EQ(wq.bribe_quote_for(i), q > 0 ? q : 0);
        ++n;
    }
    EXPECT(n > 0);
}

// A street Kill from an unarmed man is not issued (0x6DA370): he keeps his
// order and says bark 9; an armed man is assigned with no GroupTime (-12) gate.
GOC_TEST(ord7_ord3_street_kill_tests_the_mans_own_gun) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int g = goc::game::human_gang_idx(*w);
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::size_t u = ord7_person(*w, g, 29);
    std::size_t victim = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].gang != g) {
            victim = i;
            break;
        }
    EXPECT(u != SIZE_MAX && victim != SIZE_MAX);
    if (u == SIZE_MAX || victim == SIZE_MAX) return;
    auto& m = w->entities_mutable().all_mutable()[u];
    m.weapon = 0;
    m.head_index1 = 0;
    w->orders().clear(u);
    (void)w->take_raid_barks();
    goc::game::SimCommands sc(*w);
    Order k;
    k.kind = OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    k.target_id = all[victim].id;
    k.dest_col = all[victim].fine_col;
    k.dest_row = all[victim].fine_row;
    const auto gang = static_cast<std::uint32_t>(g), unit = static_cast<std::uint32_t>(u);
    EXPECT(!sc.issue_armed_order({gang, unit, k}).ok);
    EXPECT(!w->orders().queue(u) || !w->orders().queue(u)->has_current());
    const auto barks = w->take_raid_barks();
    bool nine = false;
    for (const auto& b : barks)
        if (b.entity_index == u && b.bark == 9) nine = true;
    EXPECT(nine);
    // Armed, with the lieutenant's armory empty: assigned all the same.
    m.weapon = 9;
    EXPECT(sc.issue_armed_order({gang, unit, k}).ok);
    const auto* q = w->orders().queue(u);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::KillPerson);
}

// Run Business stands posted at phase 2 until the rollover report settles it.
GOC_TEST(ord7_ord4_run_business_settles_at_the_rollover) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int g = goc::game::human_gang_idx(*w);
    EXPECT(g >= 0);
    if (g < 0) return;
    Cell* c = ord7_civil_business(*w);
    const std::size_t man = ord7_person(*w, g, 29);
    EXPECT(c != nullptr && man != SIZE_MAX);
    if (!c || man == SIZE_MAX) return;
    goc::core::set_gang_host(ord7_grid(*w), *c, g);
    EXPECT(ord7_park_near(*w, man, c->fine_col, c->fine_row));
    Order run;
    run.kind = OrderKind::RunBusiness;
    run.dest_col = c->fine_col;
    run.dest_row = c->fine_row;
    ord7_run(*w, man, run, 3000);
    const auto* q = w->orders().queue(man);
    const bool posted = q && q->has_current() && q->current()->kind == OrderKind::RunBusiness &&
                        q->current()->phase() == 2;
    std::printf("  posted at phase 2: %d, runner %u\n", posted ? 1 : 0, c->runner_entity);
    EXPECT(posted);
    EXPECT(c->runner_entity != static_cast<std::uint32_t>(man) + 1);   // not yet
    w->debug_settle_week_buys();
    EXPECT_EQ(c->runner_entity, static_cast<std::uint32_t>(man) + 1);
    q = w->orders().queue(man);
    EXPECT(!q || !q->has_current() || q->current()->kind != OrderKind::RunBusiness);
}

// 0x4917D0 pass 2 - a preferred person off the team is -4; one man's group over the
// week is -1, where the same orders unassigned are whole-week orders that fit.
GOC_TEST(ord7_ord6_group_time_pass2_assignees) {
    Order a;
    a.kind = OrderKind::GoTo;   // no destination: the whole budget (0x5679E0 case 0)
    a.crew = 1;
    Order b = a;
    goc::core::OrderTimeEnv env;
    goc::core::GroupTimeTeam t;
    t.people = 3;
    t.cash = 100000;
    t.orders = {&a};
    t.assignees = {7};
    EXPECT_EQ(goc::core::group_time_check(t, env), goc::core::kRefusalNotOnTeam);
    t.members = {5, 7, 9};
    EXPECT(goc::core::group_time_check(t, env) >= 0);
    t.orders = {&a, &b};
    t.assignees = {7, 7};
    EXPECT_EQ(goc::core::group_time_check(t, env), goc::core::kRefusalNotEnoughTime);
    t.assignees.clear();
    EXPECT(goc::core::group_time_check(t, env) >= 0);
    t.assignees = {7, 9};   // two groups of one: each fits the week
    EXPECT(goc::core::group_time_check(t, env) >= 0);
}

// Triage of int/50: a REAL rollover reaches the report's settle. A Set Up on a vacant
// Lot whose block the gang holds stands posted at phase 2 (0x4CCEF0) and is built by the
// rollover's report (0x4C7DE0 case 9 -> 0x4CD2E0), not mid-week.
GOC_TEST(ord7_ord4_rollover_builds_the_posted_setup) {
    auto w = ord7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t thug = SIZE_MAX;
    {
        const auto& all = w->entities().all();
        for (int tag : {29, 28})
            for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
                if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
                    all[i].gang >= 0)
                    thug = i;
    }
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = w->entities().all()[thug].gang;
    // A block whose inner 3x3 becomes nine vacant Lots held by g (the rig; a Lot is
    // always vacant, 0x5274F0).
    CityGrid& grid = ord7_grid(*w);
    std::size_t blk = SIZE_MAX;
    for (std::uint32_t by = 1; by + 1 < grid.height() && blk == SIZE_MAX; ++by)
        for (std::uint32_t bx = 1; bx + 1 < grid.width() && blk == SIZE_MAX; ++bx) {
            bool ok = true;
            for (int sub = 0; sub < 25 && ok; ++sub) {
                const Cell& c = grid.cell_at_slot(by * grid.width() + bx, sub);
                const int a = sub % 5, b = sub / 5;
                const bool inner = a >= 1 && a <= 3 && b >= 1 && b <= 3;
                if (c.premises || c.runner_gang >= 0 || c.runner_entity != 0 || c.racket_gang >= 0)
                    ok = false;
                if (inner && (c.type < 1 || c.type > 9 || c.type == 2 || c.type == 4 ||
                              c.type == 5 || c.type == 6 || c.type == 7 || c.type == 8))
                    ok = false;
            }
            if (ok) blk = by * grid.width() + bx;
        }
    EXPECT(blk != SIZE_MAX);
    if (blk == SIZE_MAX) return;
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            Cell& c = grid.cell_at_slot(blk, 5 * b + a);
            c.type = 1;
            c.kind_code = 1;
            c.cls = goc::core::CellClass::Lot;
            c.master_col = 0xFFFF;
            c.master_row = 0xFFFF;
            c.biz_kind = 0x80;
            c.closed_weeks = 0;
            c.works_weeks = 0;
            c.works_state = 0;
            c.vacant = true;
            c.runner_gang = static_cast<std::int8_t>(g);
        }
    Cell& c = grid.cell_at_slot(blk, 5 * 2 + 2);   // the centre
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    EXPECT(ord7_park_near(*w, thug, c.fine_col, c.fine_row));
    Order o;
    o.kind = OrderKind::SetUpBusiness;
    o.dest_col = c.fine_col;
    o.dest_row = c.fine_row;
    o.setup_mode = 3;
    o.bkind = 16;   // Cafe (size 1)
    o.money = 900;
    w->orders().clear(thug);
    w->orders().assign(thug, o);
    w->set_ticks_per_week(4000);
    const std::uint32_t wk0 = w->week();
    bool posted = false, built_midweek = false;
    for (int t = 0; t < 20000 && w->week() == wk0; ++t) {
        w->advance(0.05);
        if (w->week() != wk0) break;
        const auto* q = w->orders().queue(thug);
        if (q && q->has_current() && q->current()->kind == OrderKind::SetUpBusiness &&
            q->current()->phase() == 2 && (q->current()->flags & goc::core::kOrderDone))
            posted = true;
        if (c.type == 3) built_midweek = true;
    }
    EXPECT(posted);
    EXPECT(!built_midweek);
    EXPECT(w->week() > wk0);
    EXPECT_EQ(static_cast<int>(c.type), 3);
    EXPECT_EQ(static_cast<int>(c.biz_kind), 16);
}
