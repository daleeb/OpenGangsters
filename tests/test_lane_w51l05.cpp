// L05 (economy). Pins for:
//   The weekly remit books a till only where retail does: a lieutenant's whole to the
//           treasury (0x48E140), a posted man's 0x4C3AA0 rule (home lane, stale cut), nothing
//           for the unposted class-28 / 29 records the +0x1BC walk re-makes (0x6CFB30);
//           no in-week bank; the installs write the occupier's home bytes
//   the wealth rating's gun words, lieutenants' guns, cars (garage, +0xFC, the
//           specialists' one pointer)
//   the soup kitchen's cost leaves the treasury only
//   the Audit panel's SHORTFALL keeps the box cut (the prolog zero is the head's)
//   the Evade Tax toggle is the accountant's own byte
//   the snitch purchase posts no ledger lane
//   the wage ladder runs whatever the bill
//   the class-28 Die hands a posted front to his command; a hosted front fences nothing
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/command_tabs.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::GangDef;
using goc::core::GangLedger;
using goc::core::World;

namespace {

bool w05_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool w05_load(World& w, const std::string& scene = "Scene1") {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

std::vector<Entity>& w05_all(World& w) { return w.entities_mutable().all_mutable(); }

int w05_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

// One 5 x 5 block of plain cells (type 0).
CityGrid w05_grid() {
    std::vector<Cell> cells;
    for (std::uint32_t sub = 0; sub < 25; ++sub) {
        Cell c;
        c.type = 0;
        c.cls = goc::core::CellClass::EmptyLot;
        c.fine_col = static_cast<std::uint16_t>(sub % 5);
        c.fine_row = static_cast<std::uint16_t>(sub / 5);
        c.levels = {1};
        c.level_lifts = {0};
        cells.push_back(c);
    }
    return CityGrid::from_generated(1, 1, std::move(cells), {}, {});
}

// A gang 0 with its treasury at 10,000 and nothing else on its books.
std::vector<GangDef> w05_gangs() {
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 10000;
    return gangs;
}

Entity w05_man(int raw_tag, int type_index, std::int32_t till) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = static_cast<std::uint8_t>(raw_tag);
    e.type_index = static_cast<std::uint8_t>(type_index);
    e.gang = 0;
    e.till = till;
    e.attitude_hostility.fill(128);
    e.attitude_fear.fill(128);
    return e;
}

// A posted runner of `cell_type` whose home is that cell (2, 2).
struct W05Rig {
    CityGrid grid = w05_grid();
    std::vector<GangDef> gangs = w05_gangs();
    EntityStore ents;
    std::vector<GangLedger> snap;

    Cell& cell() { return *grid.at_mutable(2, 2); }
    // Retail banks a posted man inside the gang weekly's +0x1BC walk (0x6CFB30 L1214 ->
    // 0x4C3AA0), ahead of the remit pass; World::posted_weekly does it in the rollover, so the rig
    // stands in for that walk (bank_posted_till, the gate and the money of) before the pass.
    void run() {
        for (std::size_t i = 0; i < ents.size(); ++i) {
            Entity& m = ents.all_mutable()[i];
            if (m.post_cleared || m.raw_tag == 31) continue;
            bool named = false;
            for (const Cell& c : grid.cells()) named = named || c.runner_entity == i + 1;
            if (named)
                (void)goc::core::bank_posted_till(m, static_cast<std::uint32_t>(i + 1), gangs[0],
                                                  &grid);
        }
        goc::core::weekly_finance_pass(gangs, ents, &grid, nullptr, nullptr, &snap);
    }
    // Money the remit put in the treasury (the week's levy and wage bill are out).
    long long gain() const {
        return gangs[0].cash - 10000 + snap[0].levy_taken + snap[0].wages_paid;
    }
    Entity& e(std::size_t i) { return ents.all_mutable()[i]; }
    std::size_t add_runner(int cell_type, std::int32_t till) {
        Entity r = w05_man(28, 28, till);
        r.has_home = true;
        r.home_col = 2;
        r.home_row = 2;
        cell().type = static_cast<std::uint8_t>(cell_type);
        ents.add(r);
        cell().runner_entity = static_cast<std::uint32_t>(ents.size());
        return ents.size() - 1;
    }
};

}  // namespace

// 0x4C3AA0 @0x4CE4: a posted runner whose home is a type-2 premises banks into +0x4F4.
GOC_TEST(w51_remit_premises_runner_books_illegal) {
    W05Rig r;
    const std::size_t i = r.add_runner(2, 1000);
    r.run();
    EXPECT_EQ(r.e(i).till, 0);
    EXPECT_EQ(static_cast<long long>(r.snap[0].illegal_income), 1000);
    EXPECT_EQ(static_cast<long long>(r.snap[0].legal_income), 0);
    EXPECT_EQ(r.gain(), 1000);
}

// ... a type-3 / 9 home books +0x4F0.
GOC_TEST(w51_remit_business_runner_books_legal) {
    W05Rig r;
    const std::size_t i = r.add_runner(3, 1000);
    r.run();
    EXPECT_EQ(r.e(i).till, 0);
    EXPECT_EQ(static_cast<long long>(r.snap[0].legal_income), 1000);
    EXPECT_EQ(static_cast<long long>(r.snap[0].illegal_income), 0);
    EXPECT_EQ(r.gain(), 1000);
}

// Other home types: the treasury only (has no lane for them).
GOC_TEST(w51_remit_posted_other_home_cash_only) {
    W05Rig r;
    r.add_runner(6, 1000);
    r.run();
    EXPECT_EQ(static_cast<long long>(r.snap[0].legal_income), 0);
    EXPECT_EQ(static_cast<long long>(r.snap[0].illegal_income), 0);
    EXPECT_EQ(r.gain(), 1000);
}

// a home of type 2 / 3 / 9 whose occupier is someone else: nothing banks, the till stays.
GOC_TEST(w51_remit_home_run_by_another_keeps_till) {
    W05Rig r;
    const std::size_t i = r.add_runner(3, 1000);
    Entity other = w05_man(28, 28, 0);
    r.ents.add(other);
    r.cell().runner_entity = static_cast<std::uint32_t>(r.ents.size());   // another man runs it
    // The first man is on no cell now; his home cell is run by the second.
    r.e(i).has_home = true;
    // Post the first man at a second cell so the "posted" bit is his.
    Cell* second = r.grid.at_mutable(3, 3);
    second->type = 6;
    second->runner_entity = static_cast<std::uint32_t>(i) + 1;
    r.run();
    EXPECT_EQ(r.e(i).till, 1000);
    EXPECT_EQ(r.gain(), 0);
}

// disgruntled (d = 127 > 64) and paid at or above his demand: the store is skipped and the
// old +0x13C is the cut; content (d <= 64): +0x13C := 0 and the till banks whole.
GOC_TEST(w51_remit_stale_cut) {
    W05Rig r;
    const std::size_t i = r.add_runner(3, 1000);
    r.e(i).attitude_hostility[0] = 255;
    r.e(i).attitude_fear[0] = 128;       // d = 127
    r.e(i).wage = 100;
    r.e(i).wage_demand = 100;            // paid: not underpaid
    r.e(i).skim_kept = 300;              // last week's cut
    r.run();
    EXPECT_EQ(r.e(i).skim_kept, 300);
    EXPECT_EQ(r.gain(), 700);
    EXPECT_EQ(static_cast<long long>(r.snap[0].legal_income), 700);
    // Next week content: the cut is zero and the till banks whole.
    r.e(i).till = 1000;
    r.e(i).attitude_hostility[0] = 128;
    r.gangs[0].ledger = GangLedger{};
    r.gangs[0].cash = 10000;
    r.run();
    EXPECT_EQ(r.e(i).skim_kept, 0);
    EXPECT_EQ(r.gain(), 1000);
}

// Has no arrest test: a held posted man banks.
GOC_TEST(w51_remit_held_posted_runner_banks) {
    W05Rig r;
    const std::size_t i = r.add_runner(3, 1000);
    r.e(i).arrested = true;
    r.run();
    EXPECT_EQ(r.e(i).till, 0);
    EXPECT_EQ(r.gain(), 1000);
}

// 0x48E140: a class-31 lieutenant's own +0x134 reaches the treasury whole, in no lane, with no cut.
GOC_TEST(w51_remit_lieutenant_till_to_treasury) {
    W05Rig r;
    Entity lt = w05_man(28, 31, 500);
    lt.attitude_hostility[0] = 255;
    lt.attitude_fear[0] = 128;
    lt.wage = 10;
    lt.wage_demand = 100;   // underpaid, d = 127: the old remit skimmed
    r.ents.add(lt);
    r.run();
    EXPECT_EQ(r.e(0).till, 0);
    EXPECT_EQ(r.e(0).skim_kept, 0);
    EXPECT_EQ(r.gain(), 500);
    EXPECT_EQ(static_cast<long long>(r.snap[0].legal_income), 0);
    EXPECT_EQ(static_cast<long long>(r.snap[0].illegal_income), 0);
}

// 0x48E140: a held lieutenant who is not posted is re-made (his till is discarded).
GOC_TEST(w51_remit_held_lieutenant_till_discarded) {
    W05Rig r;
    Entity lt = w05_man(28, 31, 500);
    lt.arrested = true;
    r.ents.add(lt);
    r.run();
    EXPECT_EQ(r.e(0).till, 0);
    EXPECT_EQ(r.gain(), 0);
}

// 0x6CFB30: an unposted class-28 / 29 man is re-made as a 0xCC hood (no +0x134): his
// till is gone. The command, a specialist and a section-15 unit (on no gang list) carry theirs.
GOC_TEST(w51_remit_unposted_hood_till_discarded) {
    W05Rig r;
    r.ents.add(w05_man(29, 29, 500));            // hood
    r.ents.add(w05_man(28, 28, 400));            // class-28 head, unposted
    Entity s15 = w05_man(28, 28, 300);           // section-15 owner: no employer, on no list
    s15.source_section = 15;
    s15.no_employer = true;
    r.ents.add(s15);
    r.ents.add(w05_man(31, 31, 200));            // the command's person
    r.ents.add(w05_man(26, 26, 100));            // the accountant
    r.run();
    EXPECT_EQ(r.e(0).till, 0);
    EXPECT_EQ(r.e(1).till, 0);
    EXPECT_EQ(r.e(2).till, 300);
    EXPECT_EQ(r.e(3).till, 200);
    EXPECT_EQ(r.e(4).till, 100);
    EXPECT_EQ(r.gain(), 0);
}

// A dead lieutenant's record goes with his till (0x48E140).
GOC_TEST(w51_remit_dead_lieutenant_till_lost) {
    W05Rig r;
    Entity lt = w05_man(28, 31, 500);
    lt.alive = false;
    r.ents.add(lt);
    r.run();
    EXPECT_EQ(r.e(0).till, 0);
    EXPECT_EQ(r.gain(), 0);
}

// 0x4C3AA0's callers are the rollover's weeklies: a mode-1 attendee whose queue emptied banks
// nothing in the week (the till stays, the mode returns to Normal).
GOC_TEST(w51_meeting_completion_banks_nothing) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    auto& all = w05_all(w);
    const int h = w05_human(w);
    std::size_t m = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && !all[i].arrested && !all[i].custody) {
            m = i;
            break;
        }
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    w.orders().clear(m);
    all[m].till = 500;
    all[m].week_order_mode = goc::core::kModeInWeekOrder;
    const std::int64_t cash0 = w.gangs()[static_cast<std::size_t>(h)].cash;
    w.debug_run_ticks(8);
    EXPECT_EQ(all[m].till, 500);
    EXPECT_EQ(w.gangs()[static_cast<std::size_t>(h)].cash, cash0);
}

// 0x525710 @ 0x4CC8F0: installing the occupier makes the cell his home.
GOC_TEST(w51_installs_write_home) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    // The generated-front install and the settle's Run arm are exercised end to end by the
    // scene tests; here the loaded Scene1's section-12 owners already carry their authored home
    // (= their business), and a premises builder installed at runtime does too.
    auto& all = w05_all(w);
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    int checked = 0;
    for (const Cell& c : grid.cells()) {
        if (c.runner_entity == 0 || c.runner_entity > all.size()) continue;
        const Entity& r = all[c.runner_entity - 1];
        if (r.kind != EntityKind::Person || !r.has_home) continue;
        const Cell* home = grid.at(r.home_col, r.home_row);
        const Cell* m = home;
        if (home && (home->master_col != 0xFFFF || home->master_row != 0xFFFF))
            m = grid.at(home->master_col, home->master_row);
        EXPECT(m == &c);
        ++checked;
    }
    std::printf("  %d stock runners checked\n", checked);
}

GOC_TEST(w51_soup_kitchen_cost_leaves_the_legal_lane) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    Cell* ch = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 7 || c.master_col != 0xFFFF) continue;
        if (w.economy()->charity_weekly_cost(grid.charity_subkind(c.fine_col, c.fine_row),
                                             c.land_value) > 0) {
            ch = &c;
            break;
        }
    }
    EXPECT(ch != nullptr);
    if (!ch) return;
    const std::size_t g = 1;
    ch->runner_gang = static_cast<std::int8_t>(g);
    ch->works_weeks = 0;
    const int cost = w.economy()->charity_weekly_cost(
        grid.charity_subkind(ch->fine_col, ch->fine_row), ch->land_value);
    w.debug_set_gang_cash(g, 50000);
    const std::int64_t legal0 = w.gangs()[g].ledger.legal_income;
    w.debug_run_charity_weekly(*ch);
    EXPECT_EQ(w.gangs()[g].cash, 50000 - cost);
    EXPECT_EQ(w.gangs()[g].ledger.legal_income, legal0);
}

// 0x48E140 prolog @0x48E276 zeroes +0x13C, then L291 / L1405 add the box cut: all week the
// Audit panel's SHORTFALL reads this rollover's box cut (the finance pass no longer zeroes it).
GOC_TEST(w51_audit_shortfall_keeps_the_box_cut) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    const int h = w05_human(w);
    auto& all = w05_all(w);
    const auto tabs = goc::core::command_tabs(w, h, SIZE_MAX);
    std::size_t lt = SIZE_MAX;
    const auto posted = [&](std::size_t i) {
        for (const Cell& c : w.grid()->cells())
            if (c.runner_entity == i + 1) return true;
        return false;
    };
    for (const std::size_t t : tabs)
        if (all[t].alive && all[t].raw_tag == 28 && all[t].type_index == 31 &&
            !all[t].no_employer && !all[t].arrested && !all[t].custody && !posted(t)) {
            lt = t;
            break;
        }
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    Entity& e = all[lt];
    const auto g = static_cast<std::size_t>(h);
    e.skim_kept = 999;             // last week's figure
    e.team_box = 1000;
    e.till = 0;
    e.attitude_hostility[g] = 255;
    e.attitude_fear[g] = 128;      // Block = 127
    e.wage = 10;
    e.wage_demand = 60;            // underpaid
    const std::int64_t ill0 = w.gangs()[g].ledger.illegal_income;
    w.debug_run_weekly_crew_morale();
    EXPECT_EQ(e.skim_kept, 746);   // 1000 * 191 >> 8
    EXPECT_EQ(e.team_box, 0);
    EXPECT_EQ(w.gangs()[g].ledger.illegal_income - ill0, 254);
    EXPECT(e.audit_takings == 1000);
    e.till = 80;
    // The finance pass's remit no longer zeroes it.
    std::vector<GangLedger> snap;
    goc::core::weekly_finance_pass(const_cast<std::vector<GangDef>&>(w.gangs()), w.entities_mutable(),
                                   const_cast<CityGrid*>(w.grid()), nullptr, nullptr, &snap);
    EXPECT_EQ(all[lt].skim_kept, 746);
    EXPECT(all[lt].audit_takings == 1080);
    // The next rollover with no box: the prolog zero reads 0.
    w.debug_run_weekly_crew_morale();
    EXPECT_EQ(all[lt].skim_kept, 0);
    EXPECT(all[lt].audit_takings == 0);
}

GOC_TEST(w51_006_snitch_buy_posts_no_ledger) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    const std::size_t h = static_cast<std::size_t>(w05_human(w));
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (g != h && w.gangs()[g].active) { rival = g; break; }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    w.debug_set_gang_cash(h, 100000);
    // The offer on the first city snitch (the rival's colour toggled), priced 0x631F40.
    EXPECT(!w.spy_patrol().spies().empty());
    if (w.spy_patrol().spies().empty()) return;
    w.snitch_fill_all();
    const std::uint32_t spy = w.spy_patrol().spies()[0].entity_index;
    const int price = w.snitch_price(spy, rival, h);
    const auto mask = static_cast<std::uint8_t>(1u << (w.gangs()[rival].colour_index & 3));
    const GangLedger before = w.gangs()[h].ledger;
    const std::int64_t cash0 = w.gangs()[h].cash;
    const int named = w.snitch_buy(h, spy, mask, price, {spy + 1, 0, 0});
    EXPECT(named >= 0);
    const GangLedger& after = w.gangs()[h].ledger;
    EXPECT_EQ(w.gangs()[h].cash, cash0 - price);
    EXPECT_EQ(after.purchases_paid, before.purchases_paid);
    EXPECT_EQ(after.legal_income, before.legal_income);
    EXPECT_EQ(after.illegal_income, before.illegal_income);
    EXPECT_EQ(after.wages_paid, before.wages_paid);
    EXPECT_EQ(after.setup_paid, before.setup_paid);
    EXPECT_EQ(after.protection_paid, before.protection_paid);
}

// 0x6D3D20 has no `bill > 0` test: a $0 bill with the treasury below 0 fails both tries and takes
// the none arm (loyalty -48, own-gang hostility +32, level 0, no money).
GOC_TEST(w51_007_zero_bill_in_the_red_runs_the_no_pay_arm) {
    W05Rig r;
    r.gangs[0].cash = -100;
    for (int k = 0; k < 2; ++k) {
        Entity m = w05_man(29, 29, 0);
        m.wage = 0;
        m.loyalty = 100;
        m.attitude_hostility[0] = 240;
        r.ents.add(m);
    }
    r.run();
    EXPECT_EQ(static_cast<int>(r.snap[0].pay_level), 0);
    for (int k = 0; k < 2; ++k) {
        EXPECT_EQ(static_cast<int>(r.e(static_cast<std::size_t>(k)).loyalty), 52);
        EXPECT_EQ(static_cast<int>(r.e(static_cast<std::size_t>(k)).attitude_hostility[0]), 255);
    }
    EXPECT_EQ(static_cast<long long>(r.snap[0].wages_paid), 0);
}

GOC_TEST(w51_007_zero_bill_at_zero_cash_is_full_pay) {
    W05Rig r;
    r.gangs[0].cash = 0;
    Entity m = w05_man(29, 29, 0);
    m.wage = 0;
    m.loyalty = 100;
    r.ents.add(m);
    r.run();
    EXPECT_EQ(static_cast<int>(r.snap[0].pay_level), 2);
    EXPECT_EQ(static_cast<int>(r.e(0).loyalty), 100);
}

GOC_TEST(w51_007_empty_lists_in_the_red_level_0) {
    W05Rig r;
    r.gangs[0].cash = -1;
    r.run();
    EXPECT_EQ(static_cast<int>(r.snap[0].pay_level), 0);
}

// 0x6CFB30: the levy's skim reads the retained accountant's own +0xF8.
GOC_TEST(w51_005_evade_toggle_lives_on_the_accountant) {
    W05Rig r;
    r.gangs[0].human = true;
    Entity a = w05_man(26, 26, 0);
    a.stealth = 128;   // (unused) skill is Intelligence
    a.intelligence = 128;
    r.ents.add(a);                       // accountant A (index 0)
    Entity b = w05_man(26, 26, 0);
    b.intelligence = 128;
    r.ents.add(b);                       // accountant B (index 1), fresh
    r.gangs[0].accountant_index1 = 1;
    r.e(0).evade_tax = true;
    const auto week = [&] {
        r.gangs[0].ledger = GangLedger{};
        r.gangs[0].ledger.legal_income = 1000;   // levy base 200
        r.gangs[0].cash = 10000;
        r.run();
        return static_cast<long long>(r.snap[0].levy_taken);
    };
    EXPECT_EQ(week(), 100);              // A evades: half the levy
    r.gangs[0].accountant_index1 = 2;    // A is let go, B retained
    EXPECT_EQ(week(), 200);              // B's own byte is off
    r.gangs[0].accountant_index1 = 1;    // A hired again: his byte is still on
    EXPECT_EQ(week(), 100);
}

// World-level: the command writes the current accountant's byte and nothing else.
GOC_TEST(w51_005_set_evade_writes_the_current_accountant) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    const std::size_t h = static_cast<std::size_t>(w05_human(w));
    const std::uint32_t a1 = w.gangs()[h].accountant_index1;
    if (a1 == 0) { std::printf("  (human gang has no accountant)\n"); return; }
    auto& all = w05_all(w);
    EXPECT(!all[a1 - 1].evade_tax);   // every stock accountant authors 0
    EXPECT(!w.gang_evading(h));
    w.politics_set_evade_tax(h, true);
    EXPECT(all[a1 - 1].evade_tax);
    EXPECT(w.gang_evading(h));
    // The EvadeTax order (kind 0x25) writes nothing.
    w.politics_set_evade_tax(h, false);
    EXPECT(!w.gang_evading(h));
    // A save keeps it with the man.
    w.politics_set_evade_tax(h, true);
    const std::string path =
        goctest::temp_fixture("w51l05_evade");
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    World w2;
    if (w05_load(w2)) {
        EXPECT(goc::core::load_world_state(w2, "Scene1", path));
        EXPECT(w2.gang_evading(h));
    }
    std::error_code ec;
    fs::remove(path, ec);
}

namespace {
void w05_zero_armories(World& w, std::size_t g) {
    for (int s = 0; s < World::kArmorySlots; ++s) w.debug_set_armory(g, s, 0);
}
}  // namespace

GOC_TEST(w51_wealth_gun_words) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    const std::size_t g = static_cast<std::size_t>(w05_human(w));
    w05_zero_armories(w, g);
    const std::int64_t base = w.gang_wealth_rating(g);
    w.debug_set_armory(g, World::kArmoryPistol, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 50);          // 100 / 2
    w05_zero_armories(w, g);
    w.debug_set_armory(g, World::kArmoryShotgun, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 375);         // 750 / 2
    w05_zero_armories(w, g);
    w.debug_set_armory(g, World::kArmoryTommy, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 1000);        // 2000 / 2
    w05_zero_armories(w, g);
    w.debug_set_armory(g, World::kArmoryBomb, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 250);         // 500 / 2
    w05_zero_armories(w, g);
    w.debug_set_armory(g, World::kArmoryRifle, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 375);
    w05_zero_armories(w, g);
    w.debug_set_armory(g, World::kArmoryTwinPistols, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 1500);        // 3000 / 2
    // No retail word for the armour slot or the retired vehicle slots.
    for (int s : {static_cast<int>(World::kArmoryArmour), static_cast<int>(World::kArmorySedan),
                  static_cast<int>(World::kArmoryTruck), static_cast<int>(World::kArmorySpeedster)}) {
        w05_zero_armories(w, g);
        w.debug_set_armory(g, s, 1);
        EXPECT_EQ(w.gang_wealth_rating(g) - base, 0);
    }
    w05_zero_armories(w, g);
    for (int s : {0, 1, 2, 5, 6, 7}) w.debug_set_armory(g, s, 1);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 3550);        // (100+750+2000+500+750+3000) / 2
}

GOC_TEST(w51_wealth_lieutenant_guns) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    const std::size_t g = static_cast<std::size_t>(w05_human(w));
    const auto tabs = goc::core::command_tabs(w, static_cast<int>(g), SIZE_MAX);
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    auto& all = w05_all(w);
    Entity& lt = all[tabs.front()];
    lt.lt_armory.fill(0);
    const std::int64_t base = w.gang_wealth_rating(g);
    lt.lt_armory.fill(1);
    // (3000 + 100 + 750 + 750 + 2000 + 500) / 2, each product halved.
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 3550);
    // An AI quota head is on +0x11C, which 0x6DD2A0 does not read.
    lt.second_list = true;
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 0);
    lt.second_list = false;
    lt.lt_armory.fill(0);
}

GOC_TEST(w51_wealth_lieutenant_car_and_specialist_pointer) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    std::size_t g = SIZE_MAX;
    std::vector<std::size_t> cars;
    auto& all = w05_all(w);
    for (std::size_t gi = 0; gi < w.gangs().size() && gi < 4 && g == SIZE_MAX; ++gi) {
        cars.clear();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (World::is_gang_vehicle(all[i]) && all[i].gang == static_cast<int>(gi) &&
                all[i].car_holder1 == 0 && World::vehicle_row(all[i]) >= 0)
                cars.push_back(i);
        const auto tabs = goc::core::command_tabs(w, static_cast<int>(gi), SIZE_MAX);
        if (cars.size() >= 2 && !tabs.empty() && w.gangs()[gi].accountant_index1 != 0) g = gi;
    }
    if (g == SIZE_MAX) { std::printf("  (no gang with two garage cars, a lieutenant and an accountant)\n"); return; }
    const auto tabs = goc::core::command_tabs(w, static_cast<int>(g), SIZE_MAX);
    const std::uint32_t lt1 = static_cast<std::uint32_t>(tabs.front()) + 1;
    const std::uint32_t acct1 = w.gangs()[g].accountant_index1;
    const std::uint32_t boss1 = w.designated_boss_index1(g);
    const std::int64_t base = w.gang_wealth_rating(g);   // both cars in the garage
    const auto price = [&](std::size_t c) {
        return static_cast<std::int64_t>(World::res_vehicle_price(World::vehicle_row(all[c])) >> 1);
    };
    const std::size_t c1 = cars[0], c2 = cars[1];
    // A lieutenant's car: still counted.
    all[c1].car_holder1 = lt1;
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 0);
    // The boss is on no list: his car is not counted.
    if (boss1 != 0) {
        all[c1].car_holder1 = boss1;
        EXPECT_EQ(w.gang_wealth_rating(g) - base, -price(c1));
    }
    // The accountant keeps ONE pointer: the car he was last given.
    all[c1].car_holder1 = acct1;
    all[c2].car_holder1 = acct1;
    all[c1].car_seq = 1000;
    all[c2].car_seq = 2000;
    EXPECT_EQ(w.gang_wealth_rating(g) - base, -price(c1));
    all[c1].car_seq = 3000;
    EXPECT_EQ(w.gang_wealth_rating(g) - base, -price(c2));
}

GOC_TEST(w51_wealth_list_kept_until_rebuild) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    if (!w.economy()) return;
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    const std::size_t g = static_cast<std::size_t>(w05_human(w));
    Cell* biz = nullptr;
    for (Cell& c : grid.cells_mutable())
        if (c.type == 3 && c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.runner_gang < 0 &&
            !c.premises && c.works_state == 0 && c.closed_weeks == 0 && c.pending_disposal() == 0 &&
            w.economy()->valid_kind(c.biz_kind)) {
            biz = &c;
            break;
        }
    EXPECT(biz != nullptr);
    if (!biz) return;
    const std::int64_t base = w.gang_wealth_rating(g);
    const int val = w.sale_value_at(biz->fine_col, biz->fine_row);
    // An install between rebuilds counts at once (0x525710 appends to the list).
    biz->runner_gang = static_cast<std::int8_t>(g);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 6LL * val / 5);
    w.debug_rebuild_gang_lists();
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 6LL * val / 5);
    // A booked Shut Down, works state 3 or a closure timer mid-week do not unlist it.
    biz->order_flags = static_cast<std::uint16_t>((biz->order_flags & ~0x100u) | 0xC0u);
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 6LL * val / 5);
    biz->order_flags = static_cast<std::uint16_t>(biz->order_flags & ~0xC0u);
    biz->closed_weeks = 2;
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 6LL * val / 5);
    biz->closed_weeks = 0;
    // Works state 3 reads the empty-land quote (0x626CA0: vt+0xC8 == 3), still listed.
    biz->works_state = 3;
    EXPECT_EQ(w.gang_wealth_rating(g) - base,
              static_cast<long long>(w.economy()->quote_empty_land(biz->land_value)));
    biz->works_state = 0;
    // The next rebuild applies the gates: a closure timer unlists it.
    biz->closed_weeks = 2;
    w.debug_rebuild_gang_lists();
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 0);
    biz->closed_weeks = 0;
    w.debug_rebuild_gang_lists();
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 6LL * val / 5);
    // A teardown (the host leaves) unlists it at once.
    biz->runner_gang = -1;
    EXPECT_EQ(w.gang_wealth_rating(g) - base, 0);
}

// 0x4C7700: a class-28 man killed through his Die hands the cell to his command, hosted;
// a command-hosted front sells nothing (0x627A20's tag-30 early-out: no fencing).
GOC_TEST(w51_008_die_hands_a_posted_front_to_the_command) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    auto& all = w05_all(w);
    Cell* front = nullptr;
    std::size_t runner = SIZE_MAX;
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.runner_gang < 0 ||
            c.runner_entity == 0 || c.runner_entity > all.size() || (c.type != 3 && c.type != 9))
            continue;
        const Entity& r = all[c.runner_entity - 1];
        if (r.alive && r.raw_tag == 28 && r.type_index != 31 && r.gang == c.runner_gang) {
            front = &c;
            runner = c.runner_entity - 1;
            break;
        }
    }
    if (!front) { std::printf("  (no posted front)\n"); return; }
    const int gang = front->runner_gang;
    const std::int8_t racket = front->racket_gang;
    all[runner].alive = false;
    w.orders().head_fell(runner, w.entities_mutable());
    EXPECT_EQ(front->runner_entity, 0u);
    EXPECT_EQ(static_cast<int>(front->runner_gang), gang);
    EXPECT_EQ(static_cast<int>(front->racket_gang), gang);
    (void)racket;
    EXPECT(!front->vacant);
    // A second call finds no cell naming him.
    w.orders().head_fell(runner, w.entities_mutable());
    EXPECT_EQ(front->runner_entity, 0u);
}

GOC_TEST(w51_008_hosted_front_keeps_its_stock) {
    if (!w05_install()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    if (!w05_load(w)) return;
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    Cell* front = nullptr;
    for (Cell& c : grid.cells_mutable())
        if ((c.type == 3 || c.type == 9) && c.master_col == 0xFFFF && c.is_business() &&
            w.economy()->valid_kind(c.biz_kind) && c.runner_gang < 0 && !c.premises &&
            c.works_state == 0 && c.closed_weeks == 0) {
            front = &c;
            break;
        }
    EXPECT(front != nullptr);
    if (!front) return;
    front->runner_gang = 1;       // hosted by gang 1's command: no runner
    front->runner_entity = 0;
    front->occupied = 1;
    front->biz_stock_stolen = 40;
    front->biz_stock_cfeit = 30;
    (void)w.debug_run_master_money(*front);
    EXPECT_EQ(static_cast<int>(front->biz_stock_stolen), 40);
    EXPECT_EQ(static_cast<int>(front->biz_stock_cfeit), 30);
}

GOC_TEST(audit_posted_runner_reports_the_current_till_before_the_cut) {
    Entity e{};
    GangDef gang{};
    e.gang = 0;
    e.till = 1000;
    e.wage = 10;
    e.wage_demand = 60;
    e.attitude_hostility[0] = 255;
    e.attitude_fear[0] = 128;
    const auto paid = goc::core::bank_posted_take(e, gang, 3);
    EXPECT(e.audit_takings == 1000);
    EXPECT_EQ(e.skim_kept, 746);
    EXPECT_EQ(paid, 254);
    EXPECT_EQ(e.till, 0);
    e.till = 89;
    e.attitude_hostility[0] = 128;
    EXPECT_EQ(goc::core::bank_posted_take(e, gang, 3), 89);
    EXPECT(e.audit_takings == 89);
    EXPECT_EQ(e.skim_kept, 0);
}
