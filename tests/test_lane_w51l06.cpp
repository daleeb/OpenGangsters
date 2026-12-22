// L06 (economy, the 1:1 recode of the recorded compromises): (the protection
// demand has no weekly re-accrual; the Adjust window; builds open at Protection; the tier drift
// reads the block byte), (row 128 votes), (the QA armory books no ledger lane),
// (the command person's wage word), (only a class-31 head has a team box),
// (the warehouse / charity sale), (a churn develop and demolition build FRESH
// cells). " ".
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/economy/economy.h"
#include "core/economy/lot_churn.h"
#include "core/entity/entity.h"
#include "core/entity/person_class.h"
#include "core/fire/appearance_gen.h"
#include "core/map/gang_host.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
using goc::data::Bytes;

namespace {

bool w6_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> w6_scene(const char* name = "Scene1") {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

EntityStore& w6_store(World& w) { return const_cast<EntityStore&>(w.entities()); }
goc::core::CityGrid& w6_grid(World& w) { return *const_cast<goc::core::CityGrid*>(w.grid()); }

int w6_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A keeper-run (class-15 occupier) type-3 master: occupied, no gang runner, no premises.
Cell* w6_keeper_master(World& w, std::size_t skip = 0) {
    for (auto& c : w6_grid(w).cells_mutable()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!c.occupied || c.runner_gang >= 0 || c.premises) continue;
        if (c.biz_kind == 0x80 || c.biz_kind >= w.econ_state()->records.size()) continue;
        if (c.fine_col % 5 < 1 || c.fine_col % 5 > 3 || c.fine_row % 5 < 1 ||
            c.fine_row % 5 > 3)
            continue;
        if (skip > 0) { --skip; continue; }
        return &c;
    }
    return nullptr;
}

int w6_protection(const World& w, const Cell& c) {
    return w.econ_state()->records[c.biz_kind].protection;
}

// A live person of gang g with the class byte 28 (raw 28, type_index 28): the stationed runner
// 0x6D8E60 sells (class 28 with +0x74 the seller).
std::size_t w6_class28_runner(World& w, int g) {
    auto& all = w6_store(w).all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != g || e.raw_tag != 29) continue;
        e.raw_tag = 28;
        e.type_index = 28;
        return i;
    }
    return SIZE_MAX;
}

bool w6_step_week(World& w) {
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.001);
    return w.week() == wk + 1;
}

}  // namespace

// ---- ------------------------------------------------------------------------------

// 0x626DC0 (the money tick) and 0x6272B0 (the cell tick) never store the +0x4E demand word.
// The recode raised it to Protection * level / 2 every week while it was below that.
GOC_TEST(w51l06_009_money_tick_does_not_raise_demand) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    const int hg = w6_human(*w);
    Cell* c = w6_keeper_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    auto* tiers = w6_grid(*w).block_prot_levels_mutable(c->fine_col / 5u, c->fine_row / 5u);
    EXPECT(tiers != nullptr);
    if (!tiers) return;
    (*tiers)[static_cast<std::size_t>(hg)] = 3;
    c->racket_gang = static_cast<std::int8_t>(hg);
    c->racket_level = 3;
    c->biz_prot_demand = 5;
    const int p = w6_protection(*w, *c);
    std::printf("  Protection %d: P * 3 / 2 = %d, staged demand 5\n", p, p * 3 / 2);
    (void)w->debug_run_master_money(*c);
    EXPECT_EQ(static_cast<int>(c->biz_prot_demand), 5);
}

// 0x4C9820's window is columns 1..3 x rows 0..3 of the block (block+20, four pointers per step,
// three steps of 20 bytes; 0x664D50 is column-major). The recode walked columns 0..3 x rows 1..3.
GOC_TEST(w51l06_009_adjust_window_cols_1_3_rows_0_3) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    const int hg = w6_human(*w);
    auto& grid = w6_grid(*w);
    Cell* tmpl = w6_keeper_master(*w);
    EXPECT(tmpl != nullptr);
    if (!tmpl) return;
    const std::uint32_t bx = tmpl->fine_col / 5u, by = tmpl->fine_row / 5u;
    const Cell proto = *tmpl;
    // A keeper at column 1 / row 0 (inside the window) and one at column 0 / row 1 (outside it).
    Cell* in = grid.at_mutable(bx * 5 + 1, by * 5 + 0);
    Cell* out = grid.at_mutable(bx * 5 + 0, by * 5 + 1);
    EXPECT(in != nullptr && out != nullptr);
    if (!in || !out) return;
    for (Cell* c : {in, out}) {
        const auto fc = c->fine_col, fr = c->fine_row;
        *c = proto;
        c->fine_col = fc;
        c->fine_row = fr;
        c->master_col = 0xFFFF;
        c->master_row = 0xFFFF;
        c->racket_gang = static_cast<std::int8_t>(hg);
        c->racket_level = 2;
        c->biz_prot_demand = 999;
    }
    const std::size_t lt = [&] {
        EntityStore& ents = w6_store(*w);
        Entity e;
        e.id = 0xEE06D000u;
        e.kind = EntityKind::Person;
        e.raw_tag = 28;
        e.source_section = 0xFF;
        e.gang = hg;
        e.fine_col = in->fine_col;
        e.fine_row = in->fine_row;
        ents.add(e);
        w->orders().bind(ents, /*preserve=*/true);
        return ents.all().size() - 1;
    }();
    Order adj;
    adj.kind = OrderKind::AdjustProtection;
    adj.money = 1;
    adj.area.resize(static_cast<std::uint16_t>(grid.width()),
                    static_cast<std::uint16_t>(grid.height()));
    adj.area.set(bx, by);
    w->orders().assign(lt, adj);
    w->debug_run_ticks(2);
    const int p = w6_protection(*w, *in);
    std::printf("  column 1 / row 0: %u, column 0 / row 1: %u (Protection %d)\n",
                in->biz_prot_demand, out->biz_prot_demand, p);
    EXPECT_EQ(static_cast<int>(in->biz_prot_demand), 50 * p * 1 / 100);
    EXPECT_EQ(static_cast<int>(out->biz_prot_demand), 999);
}

// 0x6268D0 L44 sets the demand to the row's Protection, 0x58E9A0 L166 the same for the type-9
// estate (the group-7 row): a develop opens at Protection, not 0. The churn week builds one.
GOC_TEST(w51l06_009_churn_build_opens_at_protection) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = w6_grid(*w);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    EXPECT(w6_step_week(*w));
    int marked = 0;
    for (auto& c : grid.cells_mutable()) {
        if (marked >= 20) break;
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.biz_kind == 0x80 || c.closed_weeks != 0) continue;
        c.runner_gang = 1;
        c.biz_till = -1;
        ++marked;
    }
    EXPECT_EQ(marked, 20);
    EXPECT(w6_step_week(*w));   // the demolitions
    std::vector<std::uint32_t> lots;
    for (std::size_t i = 0; i < grid.cells().size(); ++i)
        if (grid.cells()[i].type == 1) lots.push_back(static_cast<std::uint32_t>(i));
    int built = 0, bad = 0;
    for (int wk = 0; wk < 5 && built == 0; ++wk) {
        EXPECT(w6_step_week(*w));
        for (const std::uint32_t i : lots) {
            const Cell& c = grid.cells()[i];
            if ((c.type != 3 && c.type != 9) || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
                continue;
            ++built;
            const int kind = c.type == 9 ? static_cast<int>(w->econ_state()->group_starts[7])
                                         : c.biz_kind;
            if (kind < 0 || static_cast<std::size_t>(kind) >= w->econ_state()->records.size())
                continue;
            // The week's money tick may have run on it: it never writes the word either.
            if (static_cast<int>(c.biz_prot_demand) !=
                w->econ_state()->records[static_cast<std::size_t>(kind)].protection)
                ++bad;
        }
    }
    std::printf("  %d masters developed on former Lots, %d not at Protection\n", built, bad);
    EXPECT(built > 0);
    EXPECT_EQ(bad, 0);
}

// 0x526570's racket teardown and the vt+0xAC null arm do not write +0x4E: the demand word is
// kept through a keeper install and through vacate_cell.
GOC_TEST(w51l06_009_vacate_and_keeper_install_keep_demand) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = w6_grid(*w);
    Cell* a = w6_keeper_master(*w, 0);
    Cell* b = w6_keeper_master(*w, 1);
    EXPECT(a != nullptr && b != nullptr);
    if (!a || !b) return;
    for (Cell* c : {a, b}) {
        c->racket_gang = 0;
        c->racket_level = 2;
        c->biz_prot_demand = 77;
    }
    goc::core::keeper_install_clears_racket(grid, *a);
    goc::core::vacate_cell(grid, *b);
    EXPECT_EQ(static_cast<int>(a->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(b->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(a->biz_prot_demand), 77);
    EXPECT_EQ(static_cast<int>(b->biz_prot_demand), 77);
}

// 0x6272B0 switches on the block byte read live (block +0x79 + the racket owner), not a
// per-cell copy: racket_level 2 with block byte 4 drifts +10.
GOC_TEST(w51l06_009_tier_drift_reads_block_byte) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = w6_grid(*w);
    Cell* a = w6_keeper_master(*w, 0);
    Cell* b = nullptr;
    for (std::size_t k = 1; k < 400 && a && !b; ++k) {
        Cell* x = w6_keeper_master(*w, k);
        if (!x) break;
        if (x->fine_col / 5u != a->fine_col / 5u || x->fine_row / 5u != a->fine_row / 5u) b = x;
    }
    EXPECT(a != nullptr && b != nullptr);
    if (!a || !b) return;
    auto* ta = grid.block_prot_levels_mutable(a->fine_col / 5u, a->fine_row / 5u);
    auto* tb = grid.block_prot_levels_mutable(b->fine_col / 5u, b->fine_row / 5u);
    EXPECT(ta != nullptr && tb != nullptr);
    if (!ta || !tb) return;
    const bool same_block = false;   // the two keepers stand in different blocks
    (*ta)[0] = 4;
    (*tb)[0] = 1;
    a->racket_gang = 0;
    a->racket_level = 2;   // the stale copy: drift must follow the block byte (4), not this
    a->occ_hostility[0] = 100;
    b->racket_gang = 0;
    b->racket_level = 4;   // the stale copy says 4; the block byte says 1
    b->occ_hostility[0] = 100;
    goc::core::keeper_racket_tier_drift(grid);
    std::printf("  block byte 4 (copy 2): 100 -> %d; block byte %d (copy 4): 100 -> %d\n",
                static_cast<int>(a->occ_hostility[0]), same_block ? 4 : 1,
                static_cast<int>(b->occ_hostility[0]));
    EXPECT_EQ(static_cast<int>(a->occ_hostility[0]), 110);
    EXPECT_EQ(static_cast<int>(b->occ_hostility[0]), 92);
}

// ---- ------------------------------------------------------------------------------

// 0x726C40 builds its template as categoryBase[3] + kind with no 128 test: Engineers (row 128,
// an industrial row) are masters like any other and vote in the derived registry.
GOC_TEST(w51l06_010_vote_includes_row_128) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const char* name : {"Scene1", "Scene5"}) {
        auto w = w6_scene(name);
        EXPECT(w != nullptr);
        if (!w || !w->grid()) continue;
        int engineers = 0;
        for (const auto& c : w->grid()->cells())
            if (c.type == 3 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
                c.biz_kind == 0x80)
                ++engineers;
        const auto reg = goc::core::AppearanceRegistry::derive_from_grid(*w->grid());
        std::printf("  %s: %d row-128 masters, type_starts[3] = %d\n", name, engineers,
                    static_cast<int>(reg.type_starts.size() > 3 ? reg.type_starts[3] : -1));
        EXPECT(reg.type_starts.size() > 3);
        if (reg.type_starts.size() > 3) EXPECT_EQ(static_cast<int>(reg.type_starts[3]), 95);
    }
}

// ---- ------------------------------------------------------------------------------

// 0x683800 (cmd 29) and 0x684660 (cmd 33) debit +0x514 and book no ledger lane; +0x500 is the
// bribe lane. The QA stocking verb's money is the same: cash only.
GOC_TEST(w51l06_011_stock_armory_books_no_lane) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    const auto hg = static_cast<std::size_t>(w6_human(*w));
    w->debug_set_gang_cash(hg, 100000);
    const auto before = w->gangs()[hg].ledger;
    const std::int64_t cash0 = w->gangs()[hg].cash;
    const int price = World::armory_price(0);
    EXPECT(price > 0);
    EXPECT(w->buy_armory(hg, 0));
    const auto& after = w->gangs()[hg].ledger;
    EXPECT_EQ(w->gangs()[hg].cash, cash0 - price);
    EXPECT_EQ(after.legal_income, before.legal_income);
    EXPECT_EQ(after.illegal_income, before.illegal_income);
    EXPECT_EQ(after.sales_income, before.sales_income);
    EXPECT_EQ(after.wages_paid, before.wages_paid);
    EXPECT_EQ(after.purchases_paid, before.purchases_paid);
    EXPECT_EQ(after.protection_paid, before.protection_paid);
    EXPECT_EQ(after.setup_paid, before.setup_paid);
}

// ---- ------------------------------------------------------------------------------

// The new command is a fresh 0x844 object (0x6CAB20 L57 -> 0x460120 L34 / L45): +0x7E and +0x9A
// are 0; 0x6D1410 assigns the heir into a temporary that is destroyed, so his wage and demand
// are not carried. The PAY1 fallback (the authored word) is gone for the command person.
GOC_TEST(w51l06_013_successor_command_pair_is_zero) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    auto& all = w6_store(*w).all_mutable();
    const std::uint32_t b1 = w->designated_boss_index1(g);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    all[b1 - 1].alive = false;
    w->debug_set_gang_cash(g, 100000);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 29 && e.raw_tag != 28) continue;
        e.wage = 150;
        e.baked_wage = 180;
        e.wage_demand = 200;
        e.intelligence = 250;
    }
    w->debug_run_succession();
    const std::uint32_t nb = w->designated_boss_index1(g);
    EXPECT(nb != 0 && nb != b1);
    if (nb == 0 || nb == b1) return;
    const Entity& boss = all[nb - 1];
    std::printf("  new command: raw_tag %d, wage %d, demand %d, baked %d, paid %d\n",
                static_cast<int>(boss.raw_tag), static_cast<int>(boss.wage),
                static_cast<int>(boss.wage_demand), static_cast<int>(boss.baked_wage),
                boss.paid_wage());
    EXPECT_EQ(static_cast<int>(boss.raw_tag), 31);
    EXPECT_EQ(static_cast<int>(boss.wage), 0);
    EXPECT_EQ(static_cast<int>(boss.wage_demand), 0);
    EXPECT_EQ(boss.paid_wage(), 0);
    EXPECT(!boss.underpaid());
}

GOC_TEST(w51l06_013_command_paid_wage_reads_live_word) {
    Entity boss;
    boss.kind = EntityKind::Person;
    boss.raw_tag = 31;
    boss.gang = 0;
    boss.wage = 0;
    boss.baked_wage = 99;
    EXPECT_EQ(boss.paid_wage(), 0);   // was 99 (the PAY1 CHOICE)
    boss.wage = 120;
    EXPECT_EQ(boss.paid_wage(), 120);
    // The mobile-list units keep the authored word (no employer).
    Entity unit;
    unit.kind = EntityKind::Person;
    unit.raw_tag = 29;
    unit.gang = 0;
    unit.no_employer = true;
    unit.wage = 0;
    unit.baked_wage = 77;
    EXPECT_EQ(unit.paid_wage(), 77);
}

// ---- ------------------------------------------------------------------------------

// The +0xC0 a report credits is the class-31 lieutenant the man is listed under (0x6DF710 L112 /
// L155 / L211), himself when he is one; the 0x160 class-28 head, the 0xCC hood and the command
// (whose +0x180 is a list-header word, 0x6CAB20) have no box.
GOC_TEST(w51l06_016_box_head_is_the_class_31_lieutenant) {
    std::vector<Entity> all(5);
    for (Entity& e : all) {
        e.kind = EntityKind::Person;
        e.alive = true;
        e.gang = 0;
    }
    // 0 hood (29) -> 1 class-28 head -> 2 lieutenant (28 / 31); 3 hood -> 4 class-28 head, none above.
    all[0].raw_tag = 29;
    all[0].type_index = 29;
    all[0].crew_leader_index1 = 2;
    all[1].raw_tag = 28;
    all[1].type_index = 28;
    all[1].crew_leader_index1 = 3;
    all[2].raw_tag = 28;
    all[2].type_index = 31;
    all[3].raw_tag = 29;
    all[3].type_index = 29;
    all[3].crew_leader_index1 = 5;
    all[4].raw_tag = 28;
    all[4].type_index = 28;
    EXPECT_EQ(static_cast<int>(goc::core::box_head_of(all, 1)), 3);   // the lieutenant, past the 28
    EXPECT_EQ(static_cast<int>(goc::core::box_head_of(all, 3)), 3);   // himself
    EXPECT_EQ(static_cast<int>(goc::core::box_head_of(all, 4)), 0);   // a class-28 chain only
    EXPECT_EQ(static_cast<int>(goc::core::box_head_of(all, 5)), 0);
    // A death does not clear +0xC0: a dead head is still the head (his box is lost with him).
    all[2].alive = false;
    EXPECT_EQ(static_cast<int>(goc::core::box_head_of(all, 1)), 3);
    // The command has none.
    all[2].alive = true;
    Entity cmd;
    cmd.kind = EntityKind::Person;
    cmd.raw_tag = 31;
    cmd.gang = 0;
    all.push_back(cmd);
    EXPECT_EQ(static_cast<int>(goc::core::box_head_of(all, 6)), 0);
}

// 0x48E140 (the 0x284 weekly) is the only reader of a +0x180 box into a ledger lane: a class-31
// man's box is banked at his weekly (the illegal lane); a box on any other man is not.
GOC_TEST(w51l06_016_box_banks_only_for_class_31) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    auto& all = w6_store(*w).all_mutable();
    std::size_t lt = SIZE_MAX, hd = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 3 || e.raw_tag != 29 ||
            !e.on_map() || e.wage <= 0)
            continue;
        if (lt == SIZE_MAX) lt = i;
        else if (hd == SIZE_MAX) { hd = i; break; }
    }
    EXPECT(lt != SIZE_MAX && hd != SIZE_MAX);
    if (lt == SIZE_MAX || hd == SIZE_MAX) return;
    for (const std::size_t i : {lt, hd}) {
        Entity& e = all[i];
        e.raw_tag = 28;
        e.wage_demand = e.wage;   // paid: no cut
        e.attitude_hostility[3] = 128;
        e.attitude_fear[3] = 128;
        e.team_box = 500;
        e.loyalty = 200;
    }
    all[lt].type_index = 31;
    all[hd].type_index = 28;
    const std::int64_t cash0 = w->gangs()[3].cash;
    const std::int64_t ill0 = w->gangs()[3].ledger.illegal_income;
    w->debug_run_weekly_crew_morale();
    std::printf("  lieutenant box %d, class-28 head box %d, illegal lane +%lld, cash +%lld\n",
                static_cast<int>(all[lt].team_box), static_cast<int>(all[hd].team_box),
                static_cast<long long>(w->gangs()[3].ledger.illegal_income - ill0),
                static_cast<long long>(w->gangs()[3].cash - cash0));
    EXPECT_EQ(static_cast<int>(all[lt].team_box), 0);
    // D.5 (0x48E140): the class-28 head is re-made a 0xCC hood at the rollover,
    // a record with no +0x180 (0x6F8B60), so his unbanked box goes with the old record: 500 -> 0.
    EXPECT_EQ(static_cast<int>(all[hd].team_box), 0);
    EXPECT_EQ(w->gangs()[3].ledger.illegal_income - ill0, 500);
}

// 0x67D3D0 builds the demoted man a new 0xCC record, which has no +0x180: the box is dropped.
GOC_TEST(w51l06_016_demotion_drops_the_box) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    const auto human = static_cast<std::size_t>(w6_human(*w));
    auto& all = w6_store(*w).all_mutable();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(human) && all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    all[hood].team_box = 300;   // carried by a hood from an older rule
    EXPECT(w->promote_member(hood, 0));
    EXPECT_EQ(static_cast<int>(all[hood].team_box), 0);   // a fresh 0x284 starts at 0
    all[hood].team_box = 400;
    EXPECT(w->demote_lieutenant(hood) >= 0);
    EXPECT_EQ(static_cast<int>(all[hood].team_box), 0);
}

// ---- ------------------------------------------------------------------------------

namespace {

Cell* w6_warehouse(World& w) {
    for (auto& c : w6_grid(w).cells_mutable())
        if (c.type == 6 && c.master_col == 0xFFFF && c.master_row == 0xFFFF) return &c;
    return nullptr;
}

int w6_band(int lv) { return std::min(15, std::max(0, lv >> 4)); }

}  // namespace

// vt+0xE0 on the warehouse / charity classes (0x52C8D0 / 0x55EBF0) price off the cell's OWN
// vacant bit and the block land-value band, no sub-kind: the panel / confirm quote is the live
// flag; the banked sale (0x527890: vt+0xAC(0), then vt+0xE0) is the vacant arm.
GOC_TEST(w51l06_018_panel_quote_reads_the_live_vacant_flag) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    Cell* c = w6_warehouse(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    const int b = w6_band(c->land_value);
    const std::uint32_t fc = c->fine_col, fr = c->fine_row;
    c->vacant = false;
    EXPECT_EQ(w->cell_quote_value(fc, fr), 400 * (5 * b + 75) / 15 + 2000);
    EXPECT_EQ(w->sale_value_at(fc, fr, true), (3 * (400 * (5 * b + 75) / 15) + 6000) >> 2);
    c->vacant = true;
    EXPECT_EQ(w->cell_quote_value(fc, fr), (3 * (400 * (5 * b + 75) / 15) + 6000) >> 2);
    // The charity class: same shape with 125 / (4 * band + 60) / 1500 / 500, whatever the sub-kind.
    const std::uint8_t t0 = c->type;
    c->type = 7;
    c->vacant = false;
    EXPECT_EQ(w->cell_quote_value(fc, fr), 125 * (4 * b + 60) / 15 + 500);
    EXPECT_EQ(w->sale_value_at(fc, fr, true), (3 * (125 * (4 * b + 60) / 15) + 1500) >> 2);
    c->vacant = true;
    EXPECT_EQ(w->cell_quote_value(fc, fr), (3 * (125 * (4 * b + 60) / 15) + 1500) >> 2);
    c->type = t0;
}

// A booked sale of a warehouse settles at the vacant-arm figure, books the +0x4F8 lane, and
// leaves the cell EMPTY: no new keeper, vacant, closed 4 weeks, known bits 0, racket cleared.
GOC_TEST(w51l06_018_sold_warehouse_banks_the_vacant_arm_and_falls_vacant) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    const int hg = w6_human(*w);
    Cell* c = w6_warehouse(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    const std::size_t runner = w6_class28_runner(*w, hg);
    EXPECT(runner != SIZE_MAX);
    if (runner == SIZE_MAX) return;
    const std::uint16_t fc = c->fine_col, fr = c->fine_row;
    c->runner_gang = static_cast<std::int8_t>(hg);
    c->runner_entity = static_cast<std::uint32_t>(runner) + 1;
    c->occupied = 1;
    c->vacant = false;
    c->known_mask = 0xF;
    EXPECT(w->book_sale(fc, fr, hg) == World::DisposalRefusal::Ok);
    const int b = w6_band(c->land_value);
    const int expect = (3 * (400 * (5 * b + 75) / 15) + 6000) >> 2;
    w->set_ticks_per_week(400);
    EXPECT(w6_step_week(*w));
    const Cell* after = w->grid()->at(fc, fr);
    EXPECT(after != nullptr);
    if (!after) return;
    const long long banked = w->last_week().gang_ledgers[static_cast<std::size_t>(hg)].sales_income;
    std::printf("  banked %lld, expected %d; vacant %d, closed %d, occupied %d, known 0x%x\n",
                banked, expect, static_cast<int>(after->vacant),
                static_cast<int>(after->closed_weeks), static_cast<int>(after->occupied),
                static_cast<unsigned>(after->known_mask));
    EXPECT_EQ(banked, static_cast<long long>(expect));
    EXPECT_EQ(static_cast<int>(after->runner_gang), -1);
    EXPECT_EQ(after->runner_entity, 0u);
    EXPECT_EQ(static_cast<int>(after->occupied), 0);
    EXPECT(after->vacant);
    EXPECT(after->closed_weeks >= 3 && after->closed_weeks <= 4);
    EXPECT_EQ(static_cast<int>(after->known_mask), 0);
    EXPECT_EQ(static_cast<int>(after->racket_gang), -1);
}

// 0x6D8E60 L80 / L92 / L295 / L307: only a class-28 occupier sells. The command (class 30) and a
// lieutenant record (class 31) do not; the booking stays and the rollover mask drops it.
GOC_TEST(w51l06_018_command_and_lieutenant_run_cells_do_not_sell) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const int which[2] = {0, 1};
    for (const int mode : which) {
        auto w = w6_scene();
        EXPECT(w != nullptr);
        if (!w || !w->grid()) return;
        const int hg = w6_human(*w);
        Cell* c = w6_warehouse(*w);
        EXPECT(c != nullptr);
        if (!c) return;
        auto& all = w6_store(*w).all_mutable();
        std::size_t runner = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.gang != hg) continue;
            if (mode == 0 && e.raw_tag == 31) { runner = i; break; }                 // the boss
            if (mode == 1 && e.raw_tag == 29) {                                     // a lieutenant
                e.raw_tag = 28;
                e.type_index = 31;
                runner = i;
                break;
            }
        }
        EXPECT(runner != SIZE_MAX);
        if (runner == SIZE_MAX) return;
        const std::uint16_t fc = c->fine_col, fr = c->fine_row;
        c->runner_gang = static_cast<std::int8_t>(hg);
        c->runner_entity = static_cast<std::uint32_t>(runner) + 1;
        c->occupied = 1;
        EXPECT(w->book_sale(fc, fr, hg) == World::DisposalRefusal::Ok);
        w->set_ticks_per_week(400);
        EXPECT(w6_step_week(*w));
        const Cell* after = w->grid()->at(fc, fr);
        EXPECT(after != nullptr);
        if (!after) return;
        EXPECT_EQ(w->telemetry().sales, 0ll);
        EXPECT_EQ(after->runner_entity, static_cast<std::uint32_t>(runner) + 1);
        EXPECT_EQ(static_cast<int>(after->type), 6);
    }
}

// ---- ------------------------------------------------------------------------------

// 0x550A70 builds each new Lot with 0x523FD0 (known bits 0, nibbles 0, works 0) and copies only
// 0x527A20 (the stack, +4 / +5 / +6, the +8 byte): a demolished block's Lots start unknown. Its
// vt+0x104 on the old cells is the full occupier teardown: the claims step down.
GOC_TEST(w51l06_019_demolished_lots_start_unknown_and_claims_step_down) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = w6_grid(*w);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    EXPECT(w6_step_week(*w));
    struct Mark { std::uint16_t c, r; int claim0; };
    std::vector<Mark> marks;
    for (auto& c : grid.cells_mutable()) {
        if (marks.size() >= 20) break;
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.biz_kind == 0x80 || c.closed_weeks != 0 || c.premises) continue;
        goc::core::set_gang_host(grid, c, 1);   // claim +1 and the racket follow-up
        c.known_mask = 0xF;
        c.gang_nibbles = 0x1234;
        c.biz_till = -1;
        const auto* cl = grid.block_claims(c.fine_col / 5u, c.fine_row / 5u);
        marks.push_back({c.fine_col, c.fine_row, cl ? (*cl)[1] : 0});
    }
    EXPECT_EQ(static_cast<int>(marks.size()), 20);
    EXPECT(w6_step_week(*w));
    int lots = 0, unknown = 0, claims_down = 0;
    for (const Mark& m : marks) {
        const Cell* c = grid.at(m.c, m.r);
        if (!c || c->type != 1) continue;
        ++lots;
        if (c->known_mask == 0 && c->gang_nibbles == 0 && c->works_state == 0) ++unknown;
        const auto* cl = grid.block_claims(m.c / 5u, m.r / 5u);
        if (cl && static_cast<int>((*cl)[1]) < m.claim0) ++claims_down;
    }
    std::printf("  %d of 20 demolished; %d with known 0 / nibbles 0 / works 0; %d claim bytes down\n",
                lots, unknown, claims_down);
    EXPECT(lots > 10);
    EXPECT_EQ(unknown, lots);
    EXPECT(claims_down > 0);
}

// 0x54FA60 destroys the Lot and constructs the new master / parts over 0x523FD0 and never calls
// the copy 0x527A40: a developed cell is unknown to every gang.
GOC_TEST(w51l06_019_develop_starts_unknown) {
    if (!w6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w6_scene();
    EXPECT(w != nullptr);
    if (!w || !w->grid() || !w->econ_state()) return;
    auto& grid = w6_grid(*w);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    EXPECT(w6_step_week(*w));
    int marked = 0;
    for (auto& c : grid.cells_mutable()) {
        if (marked >= 20) break;
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.biz_kind == 0x80 || c.closed_weeks != 0 || c.premises) continue;
        c.runner_gang = 1;
        c.biz_till = -1;
        ++marked;
    }
    EXPECT_EQ(marked, 20);
    EXPECT(w6_step_week(*w));   // the demolitions
    std::vector<std::uint32_t> lots;
    for (std::size_t i = 0; i < grid.cells().size(); ++i) {
        Cell& c = grid.cells_mutable()[i];
        if (c.type != 1) continue;
        c.known_mask = 0xF;
        c.gang_nibbles = 0x1234;
        lots.push_back(static_cast<std::uint32_t>(i));
    }
    int developed = 0, stale = 0;
    for (int wk = 0; wk < 6 && developed == 0; ++wk) {
        EXPECT(w6_step_week(*w));
        for (const std::uint32_t i : lots) {
            const Cell& c = grid.cells()[i];
            if (c.type == 1) continue;
            ++developed;
            if (c.known_mask != 0 || c.gang_nibbles != 0) ++stale;
        }
    }
    std::printf("  %d Lots developed, %d kept known bits or nibbles\n", developed, stale);
    EXPECT(developed > 0);
    EXPECT_EQ(stale, 0);
}
