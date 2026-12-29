// Territory and set-ups.. B66.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>
#include "core/economy/gang_finance.h"
#include "core/economy/lot_churn.h"
#include "core/map/gang_host.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/command_log.h"
#include "game/sim_commands.h"
#include "test_framework.h"

namespace {
namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::World;

std::optional<World> b17_scene1() {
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
CityGrid& gr(World& w) { return const_cast<CityGrid&>(*w.grid()); }
goc::data::EconState& ec(World& w) { return const_cast<goc::data::EconState&>(*w.econ_state()); }
goc::core::IBusinessOps& ops(World& w) { return (goc::core::IBusinessOps&)w; }
Cell& at(World& w, std::size_t blk, int col, int row) { return gr(w).cell_at_slot(blk, 5 * row + col); }
int claim(World& w, std::size_t blk, int g) {
    const Cell& c = at(w, blk, 2, 2);
    return (*w.grid()->block_claims(c.fine_col / 5u, c.fine_row / 5u))[static_cast<std::size_t>(g)];
}
// A block nobody holds anything in, its inner nine cells made plain empty Lots.
std::size_t empty_block(World& w, int g) {
    CityGrid& grid = gr(w);
    for (std::size_t blk = 0; blk < std::size_t{grid.width()} * grid.height(); ++blk) {
        bool ok = claim(w, blk, g) == 0;
        for (int s = 0; s < 25 && ok; ++s) {
            const Cell& c = grid.cell_at_slot(blk, s);
            const int a = s % 5, b = s / 5;
            if (c.premises || c.runner_gang >= 0 || c.runner_entity || c.racket_gang >= 0) ok = false;
            if (a >= 1 && a <= 3 && b >= 1 && b <= 3 && c.type != 1 && c.type != 3) ok = false;
        }
        if (!ok) continue;
        for (int a = 1; a <= 3; ++a)
            for (int b = 1; b <= 3; ++b) {
                Cell& c = at(w, blk, a, b);
                c.type = 1; c.kind_code = 1; c.cls = goc::core::CellClass::Lot;
                c.master_col = c.master_row = 0xFFFF;
                c.biz_kind = 0x80; c.closed_weeks = 0; c.works_weeks = 0; c.works_state = 0;
                c.vacant = true; c.occupied = 0;
            }
        return blk;
    }
    return SIZE_MAX;
}
int human(World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g) if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}
}  // namespace

// B63: 0x525510 / 0x525710 count a cell once for the gang that holds it, whatever is built there.
GOC_TEST(b63_a_set_up_leaves_no_claim_behind) {
    struct Case { const char* name; int mode, kind, col, row; std::vector<std::pair<int, int>> lots; };
    const std::vector<std::pair<int, int>> ring{{1,1},{2,1},{3,1},{1,2},{2,2},{3,2},{1,3},{2,3},{3,3}};
    std::vector<std::pair<int, int>> eight = ring; eight.erase(eight.begin() + 4);
    const Case cases[] = {
        {"one Lot shop", 3, 0, 1, 1, {{1,1}}},
        {"three Lot shop (kind 4)", 3, 4, 2, 1, {{1,1},{2,1},{3,1}}},
        {"department store (31)", 3, 31, 1, 1, eight},
        {"industry (120)", 3, 120, 1, 1, ring},
        {"warehouse", 6, 0, 1, 1, ring},
        {"soup kitchen", 7, 0, 1, 1, {{1,1}}},
    };
    for (const Case& k : cases) {
        auto w = b17_scene1();
        if (!w) { std::puts("  no game"); return; }
        const int g = human(*w);
        const std::size_t blk = empty_block(*w, g);
        if (blk == SIZE_MAX) { std::puts("  no block"); return; }
        const int blocks0 = w->grid()->claimed_blocks(g);
        for (auto [a, b] : k.lots) {
            Cell& c = at(*w, blk, a, b);
            ops(*w).buy_vacant(c.fine_col, c.fine_row, g);
        }
        const int bought = claim(*w, blk, g);
        Cell& d = at(*w, blk, k.col, k.row);
        const bool ok = k.mode == 3 ? ops(*w).build_legal(d.fine_col, d.fine_row, k.kind, g, 1000)
                                    : ops(*w).build_civic(k.mode, d.fine_col, d.fine_row, k.kind, g, 1000);
        const int built = claim(*w, blk, g);
        // the shop leaves the gang and becomes empty land that is nobody's (raid, fire, bankruptcy)
        std::size_t mi = SIZE_MAX;
        for (auto [a, b] : ring) {
            const Cell& c = at(*w, blk, a, b);
            if (c.runner_gang == g && c.type != 1 && c.master_col == 0xFFFF) mi = w->grid()->cell_index_of(c);
        }
        if (mi != SIZE_MAX) goc::core::demolish_for_shutdown(gr(*w), ec(*w), mi, -1);
        if (!ok || bought != static_cast<int>(k.lots.size()) || built != bought || claim(*w, blk, g) != 0 ||
            w->grid()->claimed_blocks(g) != blocks0)
            std::printf("  %s: ok %d, bought %d, built %d, left %d\n", k.name, ok, bought, built, claim(*w, blk, g));
        EXPECT(ok);
        EXPECT_EQ(built, 2);   // one claim for holding the place, one for its protection, however large it is
        EXPECT_EQ(claim(*w, blk, g), 0);
        EXPECT_EQ(w->grid()->claimed_blocks(g), blocks0);
    }
}

// B66: the works belong to the master alone (0x6B7940 asks him), so the lots a large business leaves have none.
GOC_TEST(b66_the_parts_of_a_set_up_end_with_it) {
    auto w = b17_scene1();
    if (!w) return;
    const int g = human(*w);
    const std::size_t blk = empty_block(*w, g);
    for (int a = 1; a <= 3; ++a) { Cell& c = at(*w, blk, a, 1); ops(*w).buy_vacant(c.fine_col, c.fine_row, g); }
    Cell& d = at(*w, blk, 2, 1);
    ops(*w).build_legal(d.fine_col, d.fine_row, 4, g, 1000);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    for (int i = 0; i < 60; ++i) goc::core::weekly_works_pass(gr(*w), gangs, nullptr, &w->entities());
    for (int a = 1; a <= 3; ++a)
        if (at(*w, blk, a, 1).master_col == 0xFFFF && at(*w, blk, a, 1).type == 3) {
            goc::core::demolish_for_shutdown(gr(*w), ec(*w), w->grid()->cell_index_of(at(*w, blk, a, 1)), g);
            break;
        }
    for (int a = 1; a <= 3; ++a) {
        EXPECT_EQ(at(*w, blk, a, 1).type, 1);
        EXPECT_EQ(at(*w, blk, a, 1).works_state, 0);
        EXPECT_EQ(at(*w, blk, a, 1).works_weeks, 0);
    }
}

// B65: a shop the city builds on a bought lot is nobody's, and pays nobody.
GOC_TEST(b65_the_citys_new_shop_pays_no_protection) {
    auto w = b17_scene1();
    if (!w) return;
    const int g = human(*w);
    const std::size_t blk = empty_block(*w, g);
    Cell& mid = at(*w, blk, 2, 1);
    ops(*w).buy_vacant(mid.fine_col, mid.fine_row, g);
    for (int a = 1; a <= 3; ++a) at(*w, blk, a, 1).closed_weeks = 0;
    goc::core::DefaultRng rng(7);
    const bool ok = goc::core::churn_line_build(gr(*w), ec(*w), blk, 1, 1, 4, rng, nullptr);
    EXPECT(ok);
    for (int a = 1; a <= 3; ++a) EXPECT_EQ(static_cast<int>(at(*w, blk, a, 1).racket_gang), -1);
    EXPECT_EQ(static_cast<int>(mid.racket_level), 0);
}

// B64: a match takes a Set Up of a warehouse (6) and a soup kitchen (7) like any other.
GOC_TEST(b64_a_match_takes_every_set_up) {
    auto w = b17_scene1();
    if (!w) return;
    const int g = human(*w);
    const std::size_t blk = empty_block(*w, g);
    std::uint32_t man = UINT32_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && man == UINT32_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == g && all[i].raw_tag == 28)
            man = static_cast<std::uint32_t>(i);
    const Cell& d = at(*w, blk, 1, 1);
    const int kinds[][2] = {{2, 0}, {3, 0}, {3, 4}, {6, 0}, {7, 0}, {9, 0}};
    for (auto [mode, kind] : kinds) {
        goc::game::IssueOrderCmd c;
        c.gang = static_cast<std::uint32_t>(g);
        c.unit = man;
        c.order.kind = goc::core::OrderKind::SetUpBusiness;
        c.order.dest_col = d.fine_col;
        c.order.dest_row = d.fine_row;
        c.order.setup_mode = static_cast<std::uint8_t>(mode);
        c.order.bkind = static_cast<std::uint8_t>(kind);
        c.order.money = 1000000;
        goc::game::CommandRecord r;
        r.id = goc::game::CmdId::IssueOrder;
        r.payload = c;
        EXPECT(goc::game::seat_may_issue(*w, g, r));
    }
}

// B130: a damaged illegal place counts its weeks down only while the repair is paid for (0x6ED000), and the place and
// its cell are ready in the same week.
GOC_TEST(b130_a_burnt_illegal_place_waits_for_repair) {
    auto w = b17_scene1();
    if (!w) return;
    const int g = human(*w);
    const auto& all = w->entities().all();
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == g && all[i].raw_tag == 29) man = i;
    EXPECT(man != SIZE_MAX);
    const auto& recs = w->econ_state()->illegal_records;
    Cell* lot = nullptr;
    int kind = -1;
    for (Cell& c : gr(*w).cells_mutable()) {
        if (lot || c.type != 1 || c.fine_col % 5 != 2 || c.fine_row % 5 != 2 || c.premises) continue;
        for (int k = 0; k < 10 && static_cast<std::size_t>(k) < recs.size() && !lot; ++k)
            if (recs[static_cast<std::size_t>(k)].setup_weeks > 1 && c.land_value >= recs[static_cast<std::size_t>(k)].lv_min &&
                c.land_value <= recs[static_cast<std::size_t>(k)].lv_max) {
                lot = &c;
                kind = k;
            }
    }
    EXPECT(lot != nullptr);
    if (!lot || man == SIZE_MAX) return;
    lot->runner_gang = static_cast<std::int8_t>(g);
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    EXPECT(ops(*w).install_illegal(lot->fine_col, lot->fine_row, kind, g, 5000, static_cast<std::uint16_t>(lot->fine_col - 1), lot->fine_row,
                                   static_cast<std::uint32_t>(man)));
    if (!lot->premises) return;
    const auto week = [&] {   // the rollover's order: 0x5511A0 pays the place, then 0x557A40 does the city's works
        if (lot->premises) w->debug_run_premises_cell(*lot);
        w->debug_run_fire_week();
    };
    for (int i = 0; i < 30 && lot->premises && lot->premises->count; ++i) week();   // setting up goes on by itself
    EXPECT(lot->premises && lot->premises->count == 0 && lot->works_weeks == 0);
    if (!lot->premises) return;
    lot->premises->status = 2;   // damaged: five weeks of work, nobody has asked for it
    lot->premises->count = 5;
    lot->works_state = 2;
    lot->works_weeks = 5;
    lot->works_funded = false;
    const auto cash = w->gangs()[static_cast<std::size_t>(g)].cash;
    for (int i = 0; i < 8; ++i) week();
    EXPECT(lot->premises && lot->premises->count == 5 && lot->works_weeks == 5);
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, cash);
    EXPECT(w->set_repair(lot->fine_col, lot->fine_row, true));
    int weeks = 0;
    for (; weeks < 12 && lot->premises && lot->premises->count; ++weeks) {
        week();
        EXPECT(lot->premises && lot->premises->count == lot->works_weeks);
    }
    std::printf("  ready after %d weeks\n", weeks);
    EXPECT(weeks > 0 && weeks <= 6);
    EXPECT(lot->premises && lot->premises->status == 0 && lot->works_state == 0);
}
