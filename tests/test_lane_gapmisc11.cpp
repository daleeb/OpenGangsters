// Lane gapmisc round 11 (" round 11"):
//  - the F.B.I. docket's illegal-premises test, 0x4F5AE0 @0x4F5E57-@0x4F5E6D
//The crime's cell answers vt+0x20 == 2 (a building cell), then vt+0xA8 non-null,
//    class 0x1C; the premises and its ill_type are not read (capture 2026-12-17, capprobe IPREM).
//  - the bomb plant arm, 0x4D2950 case 3 / case 4: the order's +8 word
//    (333 from creation) counts down by the tickScale byte, then the plant, phase 4, the done bit;
//    no leave leg, no Stop (capture 2026-12-17 run B).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace goc::core {
// The friend the justice header names: the two private weekly arms the premises pins call alone
// (through weekly_tick the racket crime's own weekly, 0x723E50, drops a crime off a type-2 cell
// with a matching premises first, so the docket's own test is not reachable there).
struct JusticeTestAccess {
    static void plan(JusticeSystem& j, EntityStore& e, std::vector<GangDef>* g, JusticeWeekly& o,
                     IRng& r) {
        j.fbi_weekly_plan(e, g, o, r);
    }
    static void roll(JusticeSystem& j, EntityStore& e, JusticeWeekly& o, IRng& r) {
        j.fbi_investigation_weekly(e, o, r);
    }
};
}  // namespace goc::core

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool g11_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> g11_scene1() {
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

std::size_t g11_human_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// ---- the premises test -------------------------------------------------------------------

// A free civilian business master with an installed illegal premises (type 12) for `gang`, a
// class-28 manager standing in it and one pending F.B.I. racket row (57) on it, in the contest
// numbers of police_law13b_racket_branch_manager_contest: 100 + zeal 150 + pressure 20 = 270
// against 60 + 29 + 180 = 269, so only the cell test can keep the docket from opening it.
struct Staged {
    Cell* host = nullptr;
    std::uint32_t serial = 0;
    int gang = 0;
};

Staged g11_stage_racket(World& w) {
    Staged st;
    st.gang = static_cast<int>(g11_human_gang(w));
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.closed_weeks != 0) continue;
        if (!w.install_premises(c.fine_col, c.fine_row, 12, st.gang, 500)) continue;
        c.premises->status = 0;
        st.host = &c;
        break;
    }
    if (!st.host) return st;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity m;
    m.id = 0xEE13B000u;
    m.kind = EntityKind::Person;
    m.raw_tag = 28;
    m.source_section = 0xFF;
    m.gang = st.gang;
    m.loyalty = 200;
    m.organisation = 60;
    m.business = 29;
    m.fine_col = static_cast<std::uint16_t>(st.host->fine_col);
    m.fine_row = static_cast<std::uint16_t>(st.host->fine_row);
    ents.add(m);
    st.host->runner_entity = static_cast<std::uint32_t>(ents.size());
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;
    c.state = CrimeState::Pending;
    c.owner = 1;
    c.gang = st.gang;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(st.host->fine_col);
    c.row = static_cast<std::uint16_t>(st.host->fine_row);
    st.serial = c.serial;
    w.justice().crimes_mutable().push_back(c);
    w.justice().set_grid(w.grid());
    w.justice().fbi().zeal = 150;
    w.justice().fbi().pressure[static_cast<std::size_t>(st.gang)] = 20;
    return st;
}

goc::core::CrimeEvent* g11_crime(World& w, std::uint32_t serial) {
    for (auto& c : w.justice().crimes_mutable())
        if (c.serial == serial) return &c;
    return nullptr;
}

// The docket pass (0x4F5AE0) alone over the staged row; the row's state after it.
CrimeState g11_plan(World& w, const Staged& st) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    goc::core::DefaultRng rng(13);
    goc::core::JusticeWeekly out;
    goc::core::JusticeTestAccess::plan(w.justice(), ents, &gangs, out, rng);
    const goc::core::CrimeEvent* c = g11_crime(w, st.serial);
    return c ? c->state : CrimeState::Dropped;
}

}  // namespace

// 0x4F5AE0 @0x4F5E57-@0x4F5E6D: the cell test is "vt+0x20 == 2", nothing about a premises. A
// type-2 building cell with an occupier and no premises record opens the investigation. (The
// recode's old test needed a premises with an ill_type, so it left the row pending.)
GOC_TEST(gapmisc11_the_docket_tests_the_cells_type_not_its_premises_4F5AE0_L150) {
    if (!g11_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = g11_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Staged st = g11_stage_racket(*w);
    EXPECT(st.host != nullptr);
    if (!st.host) return;
    st.host->type = 2;
    st.host->premises.reset();
    EXPECT(g11_plan(*w, st) == CrimeState::Investigating);
}

// ... and a cell that answers 3 / 9 (a front: vt+0x20 is its front type, not 2) fails the test
// whatever premises sits in it: the row stays pending. (The capture saw no such cell at a crime;
// the test is the gate that keeps the laundering / fencing rows filed on legal fronts out.)
GOC_TEST(gapmisc11_a_front_cell_fails_the_docket_test_4F5AE0_L150) {
    if (!g11_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = g11_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Staged st = g11_stage_racket(*w);
    EXPECT(st.host != nullptr);
    if (!st.host) return;
    EXPECT(st.host->premises.has_value());
    st.host->type = 3;
    EXPECT(g11_plan(*w, st) == CrimeState::Pending);
    st.host->type = 9;
    EXPECT(g11_plan(*w, st) == CrimeState::Pending);
    // The control: the same premises on a type-2 cell opens it.
    st.host->type = 2;
    EXPECT(g11_plan(*w, st) == CrimeState::Investigating);
}

// The detail's roll (0x580360 @0x580E08, the same cell test): a solved verdict needs the type-2
// cell; the premises record is not read.
GOC_TEST(gapmisc11_the_details_roll_tests_the_cells_type_too_580360) {
    if (!g11_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = g11_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Staged st = g11_stage_racket(*w);
    EXPECT(st.host != nullptr);
    if (!st.host) return;
    st.host->type = 2;
    EXPECT(g11_plan(*w, st) == CrimeState::Investigating);
    goc::core::CrimeEvent* c = g11_crime(*w, st.serial);
    EXPECT(c != nullptr);
    if (!c) return;
    c->suspicion = 255;   // 255 + skill + 20 is above 60 + 29 + 180 whatever the agent
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    {   // a front cell: no verdict
        st.host->type = 3;
        goc::core::DefaultRng rng(13);
        goc::core::JusticeWeekly out;
        goc::core::JusticeTestAccess::roll(w->justice(), ents, out, rng);
        EXPECT_EQ(out.fbi_solved, 0);
        EXPECT(g11_crime(*w, st.serial) == nullptr ||
               g11_crime(*w, st.serial)->state != CrimeState::Solved);
    }
}

// ---- the plant arm -----------------------------------------------------------------------

namespace {

std::size_t g11_head(World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 28) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (!w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (e.crew_leader_index1 != 0 || e.custody || e.arrested || e.aboard) continue;
        if (!w.orders().queue(i) || !goctest::link_test_man(w, i)) continue;
        return i;
    }
    return SIZE_MAX;
}

bool g11_pick_business(World& w, const Entity& me, int& dc, int& dr) {
    const auto& grid = *w.grid();
    int best = 1 << 20;
    dc = dr = -1;
    for (std::uint32_t row = 0; row < grid.fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid.fine_width(); ++col) {
            const Cell* c = grid.at(col, row);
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

struct PlantRun {
    int first_timer = -999;    // the word on the first tick the order is current
    int timer_before_plant = 0;
    int timer_at_plant = 0;
    int decrements = 0;        // ticks on which the word fell
    int step = 0;              // the fall per such tick (constant)
    bool step_constant = true;
    int plant_tick = -1;
    int end_tick = -1;
    bool planted = false;
};

PlantRun g11_run_plant(World& w, std::size_t unit, int dc, int dr, int max_ticks) {
    PlantRun r;
    int prev = -999;
    for (int t = 0; t < max_ticks; ++t) {
        w.debug_run_ticks(1);
        const goc::core::OrderQueue* q = w.orders().queue(unit);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        if (!r.planted) {
            for (const auto& p : w.fire().projectiles())
                if (p.kind == 3 && p.col == dc && p.row == dr) {
                    r.planted = true;
                    r.plant_tick = t;
                    r.timer_at_plant = cur ? cur->timer : -999;
                    r.timer_before_plant = prev;
                }
        }
        if (!cur || cur->kind != OrderKind::BombBusiness) {
            r.end_tick = t;
            break;
        }
        const int now = cur->timer;
        if (r.first_timer == -999) r.first_timer = now;
        if (prev != -999 && now < prev) {
            ++r.decrements;
            if (r.step == 0) r.step = prev - now;
            else if (prev - now != r.step) r.step_constant = false;
        }
        prev = now;
    }
    return r;
}

}  // namespace

// 0x4D2950 case 3: the order's +8 word (333 from creation, 0x4C8BB0 case 0x19) falls by the
// tickScale byte each call while it is above 0, then the plant; case 4 sets the done bit. The
// capture (run B): 333 -> -7 in 34 calls at a step of 10, then the plant, phase 4, the done bit,
// and the order is freed on the next call: no Stop(32), no leave leg, no Stop(166).
GOC_TEST(gapmisc11_the_plant_counts_the_orders_word_down_then_is_done_4D2950_case3) {
    if (!g11_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = g11_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    // The shipped Crime.xtx bound, as the app does: row 0x19's column 0 is the order's +8 word.
    const auto crime = goc::data::CrimeTable::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(crime.has_value());
    if (!crime) return;
    w->set_crime_table(&*crime);
    w->reanchor_systems();
    const std::size_t lt = g11_head(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 2);
    all[lt].lt_armory[5] = 2;
    int dc = -1, dr = -1;
    EXPECT(g11_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    goc::core::Order o;
    o.kind = OrderKind::BombBusiness;
    o.flags = goc::core::kOrderAreaSmall;   // bit2 set: the plant arm
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().clear_feedback();
    w->orders().clear(lt);
    w->orders().assign(lt, o);
    const PlantRun r = g11_run_plant(*w, lt, dc, dr, 8000);
    std::printf("  first %d, before plant %d, at plant %d, %d falls of %d (constant %d), plant tick "
                "%d, end tick %d\n",
                r.first_timer, r.timer_before_plant, r.timer_at_plant, r.decrements, r.step,
                r.step_constant ? 1 : 0, r.plant_tick, r.end_tick);
    EXPECT(r.planted);
    EXPECT_EQ(r.first_timer, 333);                 // from creation
    EXPECT(r.decrements >= 30);                    // it counted down, a call at a time
    EXPECT(r.step >= 1 && r.step_constant);        // by the tickScale byte
    EXPECT(r.timer_at_plant <= 0);                 // planted only once the word ran out
    // Done at once after the plant: a few ticks (case 4, then the free), not the recode's
    // Stop(32) + leave leg + Stop(166) (200+ ticks).
    EXPECT(r.end_tick >= 0);
    EXPECT(r.end_tick - r.plant_tick <= 8);
}

// Round 11b: the person tick 0x4C3DD0 with no current order (+0x54 null): after 0x4C5D70 pops
// nothing, a class-28 / 31 man with a gang whose cell is not 0x6E1350's spot gets a NEW order of
// kind 0x10 to it (then vt+0xC8 / vt+0x80). So the planter whose done bit frees his order walks to
// his base at once (the capture's "next order 6 frames after the free"), off the struck cell
// before the fuse is out, and the blast (0x524820: persons on the struck cell, defence against
// skill + power) does not take him.
GOC_TEST(gapmisc11_a_planter_with_nothing_queued_walks_home_and_leaves_the_cell_4C3DD0) {
    if (!g11_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = g11_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    const auto crime = goc::data::CrimeTable::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(crime.has_value());
    if (!crime) return;
    w->set_crime_table(&*crime);
    w->reanchor_systems();
    const std::size_t lt = g11_head(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t g = static_cast<std::size_t>(all[lt].gang);
    w->debug_set_armory(g, World::kArmoryBomb, 2);
    all[lt].lt_armory[5] = 2;
    int dc = -1, dr = -1;
    EXPECT(g11_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    goc::core::Order o;
    o.kind = OrderKind::BombBusiness;
    o.flags = goc::core::kOrderAreaSmall;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().clear_feedback();
    w->orders().clear(lt);
    w->orders().assign(lt, o);
    const PlantRun r = g11_run_plant(*w, lt, dc, dr, 8000);
    EXPECT(r.planted);
    EXPECT(r.end_tick >= 0);
    if (!r.planted || r.end_tick < 0) return;
    // The order is over; his next update (round 12: the general idle arm, not a seam pick) gives him his
    // auto order home, not nothing.
    const goc::core::OrderQueue* q = w->orders().queue(lt);
    const goc::core::Order* cur = q ? q->current() : nullptr;
    for (int t = 0; t < 6 && !cur; ++t) {
        w->debug_run_ticks(1);
        cur = q ? q->current() : nullptr;
    }
    EXPECT(cur != nullptr);
    if (cur) {
        EXPECT(cur->kind == OrderKind::ReturnToBase);
        EXPECT((cur->flags & goc::core::kOrderAutoIssued) != 0);
    }
    // He is off the struck cell before the 166-tick fuse is out (2 + at most 120 ticks) and alive after it.
    bool left = false;
    for (int t = 0; t < 120 && !left; ++t) {
        w->debug_run_ticks(1);
        left = all[lt].fine_col != dc || all[lt].fine_row != dr;
    }
    std::printf("  dest (%d,%d), man (%u,%u) after <= 120 ticks, left %d\n", dc, dr, all[lt].fine_col,
                all[lt].fine_row, left ? 1 : 0);
    for (int t = 0; t < 400; ++t) w->debug_run_ticks(1);
    std::printf("  after the fuse: man (%u,%u) alive %d\n", all[lt].fine_col, all[lt].fine_row,
                all[lt].alive ? 1 : 0);
    EXPECT(left);
    EXPECT(all[lt].alive);
}
