// NEW pins (the OpenGOC-found items, read in our corpus).
//  - GS1  0x6D1410: the second successor's garage walk moves ONE car.
//  - K7   0x55F540: the charity running cost's market-share factor and its two records.
//  - GA26 0x73C3B0 / 0x73DEE0 strategy 2 -> 0x6753B0 kind 12: one batch over the sites' blocks.
//  - GA27 0x6D6070 @0x6D614D: the +0x4CD convicted command skips the think.
//  - GU22 0x414BA0: the left 7 / 8 guard reads the literal request.
//  - GU12 0x4AD920 @0x4ADA4C-@0x4ADA5D: an accountant card shows his first order.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/gang_page.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
namespace book = goc::game::ui::book;
using goc::game::ui::BookLeft;
using goc::game::ui::BookRight;

bool wn_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> wn_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& wn_people(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::vector<goc::core::GangDef>& wn_gangs(goc::core::World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}

// As test_lane_s38's s38_stage_survive: g's leader dead, its cash set, every man's book toward
// g neutral, loyalty 100, intelligence / organisation 0. Returns the rank-29 hoods.
std::vector<std::uint32_t> wn_stage_survive(goc::core::World& w, std::size_t g,
                                            std::int64_t cash) {
    auto& all = wn_people(w);
    const std::uint32_t b1 = w.designated_boss_index1(g);
    if (b1 != 0) all[b1 - 1].alive = false;
    w.debug_set_gang_cash(g, cash);
    std::vector<std::uint32_t> hoods;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        const bool head = e.raw_tag == 28 && e.type_index != 31 && e.source_section != 15;
        const bool lt = e.raw_tag == 28 && e.type_index == 31 && e.source_section != 15;
        if (e.raw_tag != 29 && !head && !lt) continue;
        e.attitude_hostility[g] = 128;
        e.attitude_fear[g] = 128;
        e.loyalty = 100;
        e.intelligence = 0;
        e.organisation = 0;
        if (e.raw_tag == 29) hoods.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    return hoods;
}

}  // namespace

// GS1 (0x6D1410): with a second successor and a share, the old garage's walk moves
// its head car to the new command and stops (it tests the previous walk's spent iterator). The
// first successor keeps its Block% random picks; the rest leaves the world with the old command
// (0x6E01B0). Red before: the second successor took every car left on the garage.
GOC_TEST(w51new_gs1_second_successor_takes_one_car) {
    if (!wn_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = wn_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    for (goc::core::Cell& c : const_cast<CityGrid&>(*w->grid()).cells_mutable())
        if (c.premises && c.premises->owner_gang == 1 && c.type == 2 && c.premises->status == 0) {
            c.premises->owner_gang = 3;   // a second HQ for the second successor
            break;
        }
    w->debug_set_gang_active(1, false);
    w->debug_set_gang_active(2, false);
    auto hoods = wn_stage_survive(*w, g, 100000);
    EXPECT(hoods.size() >= 5);
    if (hoods.size() < 5) return;
    auto& all = wn_people(*w);
    all[hoods[0] - 1].intelligence = 250;   // the first heir
    // Every other hood splits off (hostility - fear 100 over 64): a small first share leaves
    // most of the garage for the walk.
    for (std::size_t k = 1; k < hoods.size(); ++k) {
        all[hoods[k] - 1].attitude_hostility[g] = 200;
        all[hoods[k] - 1].attitude_fear[g] = 100;
    }
    all[hoods[1] - 1].organisation = 200;   // the second heir
    // Scene1's g3 garage is empty: hand it the closed slot 2's cars (so slot 2 starts with none).
    for (Entity& e : all)
        if (e.kind == EntityKind::Vehicle && e.gang == 2) {
            e.gang = static_cast<int>(g);
            e.car_holder1 = 0;
        }
    EXPECT_EQ(w->garage_car_count(2), 0);
    const int cars0 = w->garage_car_count(g);
    std::printf("  g3 garage before: %d cars\n", cars0);

    w->debug_run_succession();

    const int cars3 = w->garage_car_count(3), cars2 = w->garage_car_count(2);
    std::printf("  after: g3 %d cars, g2 %d cars (g2 active %d)\n", cars3, cars2,
                w->gangs()[2].active ? 1 : 0);
    EXPECT(w->gangs()[2].active);
    if (cars0 - cars3 >= 2) {
        EXPECT_EQ(cars2, 1);   // the head car only
        EXPECT_EQ(w->gangs()[2].garage_vehicles, 1);
    }
    EXPECT(cars3 + cars2 <= cars0);
}

// K7 (0x55F540): cost = MarketShare[owned - 1] * (RC[band][bref of record city[628] + sub] +
// IC of record sub) / 100, the factor only for a class-28 / 30 occupier, IC dropped while the
// works / damage state vt+0xC8 is set. Red before: no factor, IC of the grp5 row.
GOC_TEST(w51new_k7_charity_cost_reads_two_records_and_the_share) {
    if (!wn_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = wn_scene1();
    EXPECT(w.has_value());
    if (!w || !w->economy() || !w->econ_state()) return;
    const goc::core::Economy& eco = *w->economy();
    auto& st = const_cast<goc::data::EconState&>(*w->econ_state());
    const int sub = 0, lv = 100;
    const int k = static_cast<int>(st.group_starts[5]) + sub;
    EXPECT(k >= 0 && static_cast<std::size_t>(k) < st.records.size());
    if (k < 0 || static_cast<std::size_t>(k) >= st.records.size()) return;
    const int band = goc::core::Economy::band_of(lv);
    const int bref = st.records[static_cast<std::size_t>(k)].bref;
    const int rc = band >= 0 && static_cast<std::size_t>(band) < st.running_costs.size() &&
                           bref >= 0 &&
                           static_cast<std::size_t>(bref) < st.running_costs[static_cast<std::size_t>(band)].size()
                       ? st.running_costs[static_cast<std::size_t>(band)][static_cast<std::size_t>(bref)]
                       : 0;
    const int ic = st.records[static_cast<std::size_t>(sub)].inherent_costs;   // record sub, no +628
    EXPECT_EQ(eco.charity_weekly_cost(sub, lv), rc + ic);
    EXPECT_EQ(eco.charity_weekly_cost(sub, lv, -1, true), rc);
    EXPECT(!st.market_share.empty());
    if (st.market_share.empty()) return;
    // Owned 3 for gang 2 -> MarketShare[2]; owned 0 -> row 0; past the table -> its last row.
    auto& own = st.records[static_cast<std::size_t>(sub)].owned_per_gang;
    const auto ms = [&](std::size_t i) {
        return st.market_share[std::min(i, st.market_share.size() - 1)];
    };
    own[2] = 3;
    EXPECT_EQ(eco.charity_weekly_cost(sub, lv, 2, false),
              static_cast<int>(static_cast<long long>(ms(2)) * (rc + ic) / 100));
    own[2] = 0;
    EXPECT_EQ(eco.charity_weekly_cost(sub, lv, 2, false),
              static_cast<int>(static_cast<long long>(ms(0)) * (rc + ic) / 100));
    own[2] = 999;
    EXPECT_EQ(eco.charity_weekly_cost(sub, lv, 2, true),
              static_cast<int>(static_cast<long long>(ms(998)) * rc / 100));
    std::printf("  rc %d ic %d share[0] %d share[2] %d\n", rc, ic, ms(0), ms(2));
}

// GA26 (0x73DEE0 strategy 2 -> 0x6753B0 kind 12): every known site's block goes into ONE bitmap
// and the batch cuts it into tours from the HQ, each a crew-1 Explore of up to the week's time
// (0x6756F0). Red before: one single-block Explore per site block.
GOC_TEST(w51new_ga26_explore_style_is_one_batch_over_the_site_blocks) {
    if (!wn_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = wn_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& grid = const_cast<CityGrid&>(*w->grid());
    std::set<std::uint32_t> blocks;
    for (Cell& c : grid.cells_mutable()) {
        if (c.runner_gang != 0 || c.type != 3) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        c.known_mask |= static_cast<std::uint8_t>(1u << 2);
        blocks.insert((static_cast<std::uint32_t>(c.fine_row) / 5u) * 1000u + c.fine_col / 5u);
    }
    // A second human front in another block (Scene1's human runs one block): the free type-3
    // master nearest the first front's block, in another block.
    if (blocks.size() == 1) {
        const int b0x = static_cast<int>(*blocks.begin() % 1000u);
        const int b0y = static_cast<int>(*blocks.begin() / 1000u);
        Cell* best = nullptr;
        int best_d = 1 << 30;
        for (Cell& c : grid.cells_mutable()) {
            if (c.type != 3 || c.runner_gang >= 0) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            const int dx = static_cast<int>(c.fine_col / 5u) - b0x;
            const int dy = static_cast<int>(c.fine_row / 5u) - b0y;
            const int d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
            if (d == 0 || d >= best_d) continue;
            best = &c;
            best_d = d;
        }
        if (best) {
            best->runner_gang = 0;
            best->known_mask |= static_cast<std::uint8_t>(1u << 2);
            blocks.insert((static_cast<std::uint32_t>(best->fine_row) / 5u) * 1000u +
                          best->fine_col / 5u);
        }
    }
    std::printf("  human fronts known to g2 in %zu block(s)\n", blocks.size());
    EXPECT(blocks.size() >= 2);
    wn_gangs(*w)[2].stance[0] = goc::core::kStanceCeaseFire;
    int explore_runs = 0;
    for (int run = 0; run < 80 && explore_runs < 3; ++run) {
        const auto notes = w->debug_plan_attack(2, 0, 57);
        if (notes.empty() || notes[0].kind != OrderKind::Explore) continue;
        ++explore_runs;
        int total = 0;
        for (const auto& n : notes) {
            EXPECT(n.kind == OrderKind::Explore);
            EXPECT_EQ(static_cast<int>(n.crew), 1);   // 0x6753B0 +0x15 := 1
            EXPECT(n.area_blocks >= 1);
            total += n.area_blocks;
        }
        std::printf("  explore run: %zu order(s), %d block(s)\n", notes.size(), total);
        EXPECT(notes.size() <= 10u);
        EXPECT(total <= static_cast<int>(blocks.size()));
        if (blocks.size() >= 2) EXPECT(notes.size() < blocks.size());   // batched, not one each
    }
    EXPECT(explore_runs > 0);
}

// GU22 (0x414BA0 then): the guard reads the literal left page. setMode(8, x)
// without a lawyer forces right 8, setMode(7, x) without an accountant right 7; a restore
// (1, 2) that returns to left 8 keeps right 2. Red before: the restore was forced to right 8 and
// left 7 had no guard.
GOC_TEST(w51new_gu22_guard_reads_the_literal_request) {
    book::BookState st;
    book::BookConfirm cf;
    st.left_mode = BookLeft::Gang;
    st.right_mode = BookRight::Map;
    book::set_pages(st, cf, BookLeft::Lawyer, BookRight::Map, /*retained=*/false);
    EXPECT(st.left_mode == BookLeft::Lawyer);
    EXPECT(st.right_mode == BookRight::Court);
    book::set_pages(st, cf, BookLeft::Lawyer, BookRight::Map, /*retained=*/true);
    EXPECT(st.right_mode == BookRight::Map);
    book::set_pages(st, cf, BookLeft::Accountant, BookRight::Map, /*retained=*/false);
    EXPECT(st.left_mode == BookLeft::Accountant);
    EXPECT(st.right_mode == BookRight::Ledger);
    book::set_pages(st, cf, BookLeft::Accountant, BookRight::Map, /*retained=*/true);
    EXPECT(st.right_mode == BookRight::Map);
    // Back on the lawyer page, then away to the news and a (1, 2) return: left 8, right 2.
    book::set_pages(st, cf, BookLeft::Lawyer, BookRight::Map, /*retained=*/true);
    book::set_pages(st, cf, BookLeft::Gang, BookRight::Map, /*retained=*/true);
    EXPECT(st.prev_left == BookLeft::Lawyer);
    book::set_pages(st, cf, BookLeft::Restore, BookRight::Map);
    EXPECT(st.left_mode == BookLeft::Lawyer);
    EXPECT(st.right_mode == BookRight::Map);
}

// GU12 (0x4AD920 group 8 -> orderlist_Begin 0x5691E0): an accountant entry's card shows his
// first entry whatever the cursor; a lieutenant's entry shows itself.
GOC_TEST(w51new_gu12_accountant_cards_show_his_first_order) {
    if (!wn_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = wn_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t h = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) h = g;
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = wn_people(*w);
    std::vector<std::size_t> mine;
    for (std::size_t i = 0; i < all.size() && mine.size() < 2; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == static_cast<int>(h))
            mine.push_back(i);
    EXPECT_EQ(mine.size(), 2u);
    if (mine.size() < 2) return;
    const std::size_t acc = mine[0], lt = mine[1];
    wn_gangs(*w)[h].accountant_index1 = static_cast<std::uint32_t>(acc) + 1;
    goc::core::Order a1, a2, l1;
    a1.kind = OrderKind::GoTo;
    a1.dest_col = 10;
    a2.kind = OrderKind::GoTo;
    a2.dest_col = 20;
    l1.kind = OrderKind::GoTo;
    l1.dest_col = 30;
    w->plan_append(h, lt, l1);    // 0
    w->plan_append(h, acc, a1);   // 1: his first
    w->plan_append(h, acc, a2);   // 2
    EXPECT_EQ(book::this_week_card_entry(*w, h, 0), 0u);
    EXPECT_EQ(book::this_week_card_entry(*w, h, 1), 1u);
    EXPECT_EQ(book::this_week_card_entry(*w, h, 2), 1u);
}

// GA27 (0x6D6070 f.71-f.75, @0x6D614D): a command whose +0x4CD convicted byte is set skips
// everything past the takings zero, the f.117-f.126 ledger zero included; a live unconvicted
// command's think zeroes its ledger. Red before: only dying / dead commands were gated.
GOC_TEST(w51new_ga27_convicted_command_skips_the_think) {
    if (!wn_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = wn_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    std::vector<std::size_t> ai;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (!w->gangs()[g].human && w->gangs()[g].active && w->designated_boss_index1(g) != 0)
            ai.push_back(g);
    EXPECT(ai.size() >= 2);
    if (ai.size() < 2) return;
    const std::size_t gc = ai[0], gl = ai[1];
    auto& all = wn_people(*w);
    all[w->designated_boss_index1(gc) - 1].convicted = true;
    wn_gangs(*w)[gc].ledger.legal_income = 1234;
    wn_gangs(*w)[gl].ledger.legal_income = 1234;
    w->debug_run_week_planners();
    EXPECT_EQ(w->gangs()[gc].ledger.legal_income, 1234);   // gated: no f.117 zero
    EXPECT_EQ(w->gangs()[gl].ledger.legal_income, 0);      // ran: zeroed
}
