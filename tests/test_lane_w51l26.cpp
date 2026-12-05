// L26 (2026-12-04): the 1:1 people_ai items.. (demote / held-arm
// release 0x48D8F0, weeks of service 0x460300 f.97, the 0x6934A0 host kind, task 29's scatter /
// walk / marks, the 0x60B040 give-up, task 12's block (0, 0) tests, the attack Kill's home).
// The retail reads are (##).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/lot_security.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

CityGrid& grid_of(World& w) { return *const_cast<CityGrid*>(w.grid()); }
auto& people_of(World& w) { return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable(); }
auto& gangs_of(World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}

struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::size_t drawn = 0;
    std::uint32_t next_u32() override {
        ++drawn;
        return i < v.size() ? v[i++] : 0;
    }
    void seed(std::uint32_t) override {}
};

}  // namespace

namespace {

std::size_t human_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// A live hood of the human gang, promoted to a class-31 lieutenant, with a gun in his hands, a
// car on his list, a squad man and a sub-head with one man of his own.
struct DemoteRig {
    std::size_t g = 0, lt = 0, squad_man = 0, head = 0, head_man = 0, car = 0;
    bool ok = false;
};

DemoteRig stage_lieutenant(World& w) {
    DemoteRig r;
    auto& all = people_of(w);
    r.g = human_gang(w);
    std::vector<std::size_t> hoods;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(r.g) && all[i].raw_tag == 29 && !all[i].custody)
            hoods.push_back(i);
    if (hoods.size() < 4) return r;
    r.lt = hoods[0];
    r.squad_man = hoods[1];
    r.head = hoods[2];
    r.head_man = hoods[3];
    if (!w.promote_member(r.lt, 0)) return r;
    const auto l1 = static_cast<std::uint32_t>(r.lt + 1);
    all[r.lt].lt_armory = {0, 2, 1, 0, 0, 0};
    all[r.squad_man].crew_leader_index1 = l1;
    all[r.squad_man].head_index1 = l1;
    // A sub-head: rank 28, class 28, crew link to him, one man of his own.
    all[r.head].raw_tag = 28;
    all[r.head].type_index = 28;
    all[r.head].crew_leader_index1 = l1;
    all[r.head].team_box = 700;
    all[r.head_man].head_index1 = static_cast<std::uint32_t>(r.head + 1);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Vehicle && i != r.lt) {
            r.car = i;
            all[i].gang = static_cast<int>(r.g);
            all[i].raw_tag = 12;
            all[i].alive = true;
            all[i].car_holder1 = l1;
            break;
        }
    r.ok = r.car != 0;
    return r;
}

std::int32_t gun_total(const World& w, std::size_t g) {
    const std::int32_t* a = w.armory(g);
    std::int32_t t = 0;
    for (int i = 0; i < World::kArmorySlots; ++i) t += a[i];
    return t;
}

}  // namespace

// 0x67D3D0 f.36 runs vt+0x158 = 0x48D8F0 on the demoted lieutenant: arms to the stock,
// cars to the garage tail, his squad and his sub-heads released.
GOC_TEST(w51_191_demote_runs_the_whole_release) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const DemoteRig r = stage_lieutenant(*w);
    EXPECT(r.ok);
    if (!r.ok) return;
    auto& all = people_of(*w);
    const std::int32_t before = gun_total(*w, r.g);
    const int garage = w->gangs()[r.g].garage_vehicles;
    EXPECT(w->demote_lieutenant(r.lt) >= 0);
    EXPECT_EQ(gun_total(*w, r.g), before + 3);            // 0x48D830: his six words to the command's
    for (const std::int32_t v : all[r.lt].lt_armory) EXPECT_EQ(v, 0);
    EXPECT_EQ(all[r.car].car_holder1, 0u);                // the +0x220 loop: to the garage tail
    EXPECT_EQ(w->gangs()[r.g].garage_vehicles, garage + 1);
    EXPECT_EQ(all[r.squad_man].crew_leader_index1, 0u);   // +0x1A0 -> the pool
    EXPECT_EQ(all[r.squad_man].head_index1, 0u);
    EXPECT_EQ(static_cast<int>(all[r.head].raw_tag), 29); // +0x1C0: re-made on the pool
    EXPECT_EQ(static_cast<int>(all[r.head].type_index), 29);
    EXPECT_EQ(all[r.head].crew_leader_index1, 0u);
    EXPECT_EQ(all[r.head].team_box, 0);
    EXPECT_EQ(all[r.head_man].head_index1, 0u);           // the head's own vt+0x158 (0x4D9720)
    EXPECT_EQ(static_cast<int>(all[r.lt].raw_tag), 29);
    EXPECT_EQ(all[r.lt].team_box, 0);
}

// The held arm runs the same release (0x48E140 f.1317 @0x48F3B7), leaves +0x11C and drops
// his area grid (f.1326-f.1333); his cars reach the garage and his sub-head is re-made.
GOC_TEST(w51_192_held_lieutenant_runs_the_whole_release) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const DemoteRig r = stage_lieutenant(*w);
    EXPECT(r.ok);
    if (!r.ok) return;
    auto& all = people_of(*w);
    all[r.lt].second_list = true;
    all[r.lt].arrested = true;
    const int garage = w->gangs()[r.g].garage_vehicles;
    const std::int32_t before = gun_total(*w, r.g);
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(all[r.lt].raw_tag), 29);
    EXPECT(all[r.lt].parked);
    EXPECT(!all[r.lt].second_list);
    EXPECT(w->lieutenant_area(static_cast<std::uint32_t>(r.lt + 1)) == nullptr);
    EXPECT_EQ(gun_total(*w, r.g), before + 3);
    EXPECT_EQ(all[r.car].car_holder1, 0u);
    EXPECT_EQ(w->gangs()[r.g].garage_vehicles, garage + 1);
    EXPECT_EQ(all[r.squad_man].crew_leader_index1, 0u);
    EXPECT_EQ(static_cast<int>(all[r.head].raw_tag), 29);
    EXPECT_EQ(all[r.head_man].head_index1, 0u);
}

// A hood-list man takes two service steps a rollover (0x660B70 f.173-f.185, 0x65FA00
// f.608), a reserve man one (f.636); the byte caps at 255; a civilian is not on either list.
GOC_TEST(w51_193_city_lists_age_hoods_twice_and_reserve_once) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    EXPECT(!w->hood_list().empty());
    if (w->hood_list().empty()) return;
    std::size_t hood = 0, reserve = 0;
    for (const std::uint32_t i1 : w->hood_list())
        if (all[i1 - 1].alive && all[i1 - 1].raw_tag == 29) { hood = i1 - 1; break; }
    EXPECT(hood != 0);
    all[hood].age_base = 10;
    if (!w->reserve_list().empty()) {
        for (const std::uint32_t i1 : w->reserve_list())
            if (all[i1 - 1].alive &&
                (all[i1 - 1].raw_tag == 29 || all[i1 - 1].raw_tag == 26 || all[i1 - 1].raw_tag == 27)) {
                reserve = i1 - 1;
                break;
            }
    }
    if (reserve != 0) all[reserve].age_base = 10;
    std::size_t civ = 0;
    for (std::size_t i = 0; i < all.size() && civ == 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 16) civ = i;
    if (civ != 0) all[civ].age_base = 10;
    w->debug_run_city_list_weeklies();
    EXPECT_EQ(static_cast<int>(all[hood].age_base), 12);
    if (reserve != 0) EXPECT_EQ(static_cast<int>(all[reserve].age_base), 11);
    if (civ != 0) EXPECT_EQ(static_cast<int>(all[civ].age_base), 10);
    all[hood].age_base = 254;
    w->debug_run_city_list_weeklies();
    EXPECT_EQ(static_cast<int>(all[hood].age_base), 255);
    w->debug_run_city_list_weeklies();
    EXPECT_EQ(static_cast<int>(all[hood].age_base), 255);
    // A hired L5 hood stays on city+0x64 and ages there as well as in his gang's walk.
    EXPECT(std::find(w->hood_list().begin(), w->hood_list().end(),
                     static_cast<std::uint32_t>(hood + 1)) != w->hood_list().end());
}

// 0x6934A0 has no land-value test, sorts with draws, takes the first kind the budget
// affords (SetupCost * (band + 15) / 15), else the last, and answers 150 with no host kind.
GOC_TEST(w51_194_host_kind_pick) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->econ_state() != nullptr);
    if (!w->econ_state()) return;
    std::size_t g = 0;
    for (std::size_t i = 0; i < w->gangs().size() && i < 4; ++i)
        if (!w->gangs()[i].human) { g = i; break; }
    auto& gangs = gangs_of(*w);
    const int ill = 9;   // Numbers
    // Rich: the first of the sorted list. Broke: the last. The same script draws for both.
    gangs[g].ledger.ai_budget = 1'000'000'000;
    ScriptRng a;
    const int first = w->debug_setup_host_kind(g, ill, 12, 12, a);
    EXPECT(first >= 0 && first < 150);
    EXPECT(a.drawn > 0);   // the sort drew (rand(0x272) at least)
    gangs[g].ledger.ai_budget = 0;
    ScriptRng b;
    const int last = w->debug_setup_host_kind(g, ill, 12, 12, b);
    EXPECT(last >= 0 && last < 150);
    EXPECT_EQ(a.drawn, b.drawn);
    EXPECT(first != last);
    // The kind is affordable exactly when SetupCost * (band + 15) / 15 <= budget: a budget one
    // under the first kind's price moves the pick on.
    const Cell* host = w->grid()->at(12, 12);
    EXPECT(host != nullptr);
    if (!host) return;
    const int band = goc::core::Economy::band_of(host->land_value);
    const int price = w->econ_state()->records[static_cast<std::size_t>(first)].setup_cost * (band + 15) / 15;
    gangs[g].ledger.ai_budget = price;
    ScriptRng c;
    EXPECT_EQ(w->debug_setup_host_kind(g, ill, 12, 12, c), first);
    if (price > 0) {
        gangs[g].ledger.ai_budget = price - 1;
        ScriptRng d;
        EXPECT(w->debug_setup_host_kind(g, ill, 12, 12, d) != first);
    }
    // A table whose column is all zero has no host: 150, and the sort draws nothing.
    std::string text = "15\n";
    for (int r = 0; r < 171; ++r) {
        for (int k = 0; k < 15; ++k) text += k ? "\t0" : "0";
        text += "\n";
    }
    static const auto zero = goc::data::IntTable::parse(text, 15);
    EXPECT(zero.has_value());
    if (!zero) return;
    w->set_suspicion_table(&*zero);
    ScriptRng e;
    EXPECT_EQ(w->debug_setup_host_kind(g, ill, 12, 12, e), 150);
    EXPECT_EQ(e.drawn, 0u);
}

// The scout marks are the command's planner+0x57C: two batches of one turn mark disjoint
// blocks, a clear lets them be marked again; a batch with a mark returns 2 though no unit is free
// to carry an order (0x6761B0 @0x67663E).
GOC_TEST(w51_195_scout_marks_are_shared_in_a_turn) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t g = 0;
    for (std::size_t i = 0; i < w->gangs().size() && i < 4; ++i)
        if (!w->gangs()[i].human && w->gangs()[i].active) { g = i; break; }
    w->debug_clear_scout_marks();
    const int rival = static_cast<int>((g + 1) % 4);
    const auto first = w->debug_plan_scouts(g, rival, 40);
    const auto second = w->debug_plan_scouts(g, rival, 40);
    EXPECT(!first.empty());
    for (const Order& a : first)
        for (const Order& b : second)
            for (int by = 0; by < a.area.h; ++by)
                for (int bx = 0; bx < a.area.w; ++bx)
                    EXPECT(!(a.area.test(bx, by) && b.area.test(bx, by)));
    w->debug_clear_scout_marks();
    const auto third = w->debug_plan_scouts(g, rival, 40);
    EXPECT(!third.empty());
    // Nibbles 4..14 return before any draw.
    EXPECT(w->debug_plan_scouts(g, 7, 40).empty());
}

// 0x60B040 never gives up. A start radius past the old 400 guard still finds a cell.
GOC_TEST(w51_196_scatter_point_never_gives_up) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    int col = 100, row = 80;
    EXPECT(w->debug_ai_scatter_point(col, row, 401));
    EXPECT(col >= 0 && col <= 199 && row >= 0 && row <= 159);
}

// lot_security (0x524720) counts a faction-15 class-28..31 man on an unowned lot.
GOC_TEST(w51_197_lot_security_counts_faction15_on_unowned_lot) {
    Cell m;
    m.fine_col = 7;
    m.fine_row = 9;
    m.racket_gang = -1;
    m.runner_gang = -1;
    std::vector<Entity> men(5);
    for (std::size_t i = 0; i < men.size(); ++i) {
        men[i].kind = EntityKind::Person;
        men[i].fine_col = 7;
        men[i].fine_row = 9;
        men[i].raw_tag = 29;
        men[i].gang = -1;
    }
    std::array<std::vector<std::uint32_t>, 4> lists{};
    EXPECT_EQ(goc::core::lot_security(m, &men, &lists), 5);
    lists[2].push_back(1);   // man 1 is on gang 2's recruit list: faction 2, not 15
    EXPECT_EQ(goc::core::lot_security(m, &men, &lists), 4);
    men[1].gang = 2;
    EXPECT_EQ(goc::core::lot_security(m, &men, &lists), 3);
    men[2].custody = true;
    EXPECT_EQ(goc::core::lot_security(m, &men, &lists), 2);
    m.runner_gang = 2;   // owned by gang 2: only gang-2 men count
    EXPECT_EQ(goc::core::lot_security(m, &men, &lists), 2);   // man 0 (recruit list) and man 1
}

namespace {

// A type-3 master of block (0, 0) that nobody runs and that has a door onto pavement.
Cell* stage_block0_master(World& w) {
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            if (col == 2 && row == 2) continue;
            Cell* x = grid_of(w).at_mutable(col, row);
            if (!x) continue;
            const Cell keep = *x;
            x->type = 3;
            x->master_col = x->master_row = 0xFFFF;
            x->runner_gang = -1;
            x->order_flags = 0;
            x->works_state = 0;
            if (w.debug_site_has_door(static_cast<int>(col), static_cast<int>(row))) return x;
            *x = keep;
        }
    return nullptr;
}

void set_chief(World& w, const std::array<int, 4>& res) {
    auto& ch = w.police_chief();
    for (std::size_t k = 0; k < 4; ++k) {
        // res = (a - b + 256) >> 1  ->  a - b = 2 * res - 256 (res 0..255)
        const int d = 2 * res[k] - 256;
        ch.a[k] = static_cast<std::uint8_t>(d > 0 ? d : 0);
        ch.b[k] = static_cast<std::uint8_t>(d < 0 ? -d : 0);
    }
}

}  // namespace

// Task 12's resistance gate (0x6911E0 f.77-f.106 / f.155-f.173) and the lot security
// level test (f.210); a refused lot takes no buy_site_gate draw.
GOC_TEST(w51_197_task12_resistance_gate_and_security) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    Cell* c = stage_block0_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    const std::size_t g = 2;
    auto& gangs = gangs_of(*w);
    for (auto& s : gangs[g].stance) s = goc::core::kStanceWar;
    auto* claims = grid_of(*w).block_claims_mutable(0, 0);
    EXPECT(claims != nullptr);
    if (!claims) return;
    claims->fill(0);
    // Unclaimed, resistances {200, 150, 100, 90}: top 200, second 150, neither 0x7F: accepted.
    set_chief(*w, {200, 150, 100, 90});
    EXPECT_EQ(w->debug_rob_candidates(g).size(), 1u);
    // One resistance above 127 only: second == 0x7F: refused. All at or under 127: top == 0x7F.
    set_chief(*w, {200, 100, 100, 90});
    EXPECT(w->debug_rob_candidates(g).empty());
    set_chief(*w, {120, 100, 100, 90});
    EXPECT(w->debug_rob_candidates(g).empty());
    // Claimed by gang 1 (res 150 = the second highest): refused. By gang 0 (the top): accepted.
    set_chief(*w, {200, 150, 100, 90});
    (*claims)[1] = 5;
    EXPECT(w->debug_rob_candidates(g).empty());
    (*claims)[1] = 0;
    (*claims)[0] = 5;
    EXPECT_EQ(w->debug_rob_candidates(g).size(), 1u);
    // Security level 4 refuses: four free class-29 men on the lot.
    (*claims)[0] = 0;
    EXPECT_EQ(w->debug_rob_candidates(g).size(), 1u);
    auto& all = people_of(*w);
    std::size_t put = 0;
    for (std::size_t i = 0; i < all.size() && put < 4; ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang < 0 && all[i].raw_tag != 29 &&
            all[i].raw_tag != 16) {
            all[i].raw_tag = 29;
            all[i].fine_col = c->fine_col;
            all[i].fine_row = c->fine_row;
            all[i].aboard = false;
            all[i].custody = false;
            ++put;
        }
    for (std::size_t i = 0; i < all.size() && put < 4; ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang < 0 && all[i].raw_tag == 29 &&
            !(all[i].fine_col == c->fine_col && all[i].fine_row == c->fine_row)) {
            all[i].fine_col = c->fine_col;
            all[i].fine_row = c->fine_row;
            ++put;
        }
    EXPECT_EQ(put, 4u);
    EXPECT(goc::core::lot_security(*c, &w->entities().all(), nullptr) >= 4);
    EXPECT(w->debug_rob_candidates(g).empty());
}

// Style 1's Kill carries the occupier's home +0x3E / +0x3F (0x73C3B0 f.582-f.583 /
// 0x73DEE0 f.445-f.446), not 0xFFFF / 0xFFFF.
GOC_TEST(w51_198_attack_income_kill_carries_target_home) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = gangs_of(*w);
    Cell* front = grid_of(*w).at_mutable(112, 91);   // Scene1's front
    EXPECT(front != nullptr);
    if (!front) return;
    front->known_mask |= static_cast<std::uint8_t>(1u << 2);
    gangs[2].stance[0] = goc::core::kStanceCeaseFire;
    int kills = 0;
    for (int run = 0; run < 80; ++run)
        for (const auto& n : w->debug_plan_attack(2, 0, 57))
            if (n.kind == OrderKind::KillPerson) {
                ++kills;
                const Entity& t = w->entities().all()[n.target_index1 - 1];
                EXPECT_EQ(static_cast<int>(n.col), static_cast<int>(t.home_col));
                EXPECT_EQ(static_cast<int>(n.row), static_cast<int>(t.home_row));
            }
    EXPECT(kills > 0);
}
