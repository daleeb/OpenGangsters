// L08 (economy). Pins for:
//   The base weekly 0x527640's class-30 arm: a gang-held Lot / type-10 cell pays
//           RC[block LV >> 4][7] onto the treasury and +0x4F0 (the legal lane)
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/economy.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::World;

namespace {

bool w08_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

Cell* w08_lot(World& w, int min_cost) {
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    for (Cell& c : grid.cells_mutable())
        if ((c.type == 1 || c.type == 10) && c.runner_entity == 0) c.runner_gang = -1;
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 1 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (w.economy()->held_cell_cost(c.land_value) >= min_cost) return &c;
    }
    return nullptr;
}

}  // namespace

// 0x527640: a class-30 occupier (the gang command) takes vt+0x108 = 0x529480 =
// -RC[LV >> 4][7] onto +0x514 and +0x4F0.
GOC_TEST(w51_035_held_lot_pays_rc_into_legal) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* lot = w08_lot(w, 1);
    EXPECT(lot != nullptr);
    if (!lot) return;
    const int rc = w.economy()->held_cell_cost(lot->land_value);
    lot->runner_gang = 1;
    lot->runner_entity = 0;
    w.debug_set_gang_cash(1, 50000);
    const std::int64_t legal0 = w.gangs()[1].ledger.legal_income;
    w.debug_run_held_lot_cost();
    EXPECT_EQ(w.gangs()[1].cash, 50000 - rc);
    EXPECT_EQ(w.gangs()[1].ledger.legal_income, legal0 - rc);
}

GOC_TEST(w51_035_held_type10_pays_rc) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* lot = w08_lot(w, 1);
    EXPECT(lot != nullptr);
    if (!lot) return;
    const int rc = w.economy()->held_cell_cost(lot->land_value);
    lot->type = 10;
    lot->runner_gang = 2;
    lot->runner_entity = 0;
    w.debug_set_gang_cash(2, 50000);
    w.debug_run_held_lot_cost();
    EXPECT_EQ(w.gangs()[2].cash, 50000 - rc);
}

// A Lot with a stationed runner is not a class-30 occupier: no charge.
GOC_TEST(w51_035_runner_lot_not_charged) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* lot = w08_lot(w, 1);
    EXPECT(lot != nullptr);
    if (!lot) return;
    lot->runner_gang = 1;
    lot->runner_entity = 1;
    w.debug_set_gang_cash(1, 50000);
    const std::int64_t legal0 = w.gangs()[1].ledger.legal_income;
    w.debug_run_held_lot_cost();
    EXPECT_EQ(w.gangs()[1].cash, 50000);
    EXPECT_EQ(w.gangs()[1].ledger.legal_income, legal0);
}

// A cell that is not a Lot / type-10 master (a business) is the other weeklies' business.
GOC_TEST(w51_035_business_host_is_not_charged_here) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* lot = w08_lot(w, 1);
    EXPECT(lot != nullptr);
    if (!lot) return;
    lot->type = 3;
    lot->runner_gang = 1;
    lot->runner_entity = 0;
    w.debug_set_gang_cash(1, 50000);
    w.debug_run_held_lot_cost();
    EXPECT_EQ(w.gangs()[1].cash, 50000);
}

// ---- the snitch walks retail's lists --------------------------------------------

namespace {

std::size_t w08_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

}  // namespace

// 0x632940 / 0x631830 walk the gang's lists only: neither the command, the accountant
// (+0x488), the lawyer (+0x48C) nor a posted manager (+0x1BC) is an entry.
GOC_TEST(w51_c02_snitch_counts_only_list_members) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const auto& all = w.entities().all();
    std::vector<char> posted(all.size(), 0);
    for (const Cell& c : w.grid()->cells())
        if (c.runner_entity > 0 && c.runner_entity <= all.size()) posted[c.runner_entity - 1] = 1;
    std::size_t total = 0;
    for (int g = 0; g < 4 && static_cast<std::size_t>(g) < w.gangs().size(); ++g) {
        const auto& gd = w.gangs()[static_cast<std::size_t>(g)];
        for (const std::size_t i : w.gang_list_sequence(g)) {
            ++total;
            EXPECT(all[i].gang == g);
            EXPECT(i + 1 != w.designated_boss_index1(static_cast<std::size_t>(g)));
            EXPECT(i + 1 != gd.accountant_index1);
            EXPECT(i + 1 != gd.attorney_index1);
            EXPECT(!posted[i]);
        }
    }
    EXPECT(total > 0);
}

// 0x632940 sums the first `count` unknown entries in LIST order: the pool +0x13C comes
// before the lieutenants' lists, whatever the store order.
GOC_TEST(w51_c02_snitch_quote_sums_in_list_order) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const std::size_t human = w08_human(w);
    const auto bit = static_cast<std::uint8_t>(1u << human);
    // The seller is the first city snitch (Spy::b99 quality); his attitude toward the
    // buyer is pinned to the neutral 128 / 128 channel the old stand-in defaulted to.
    EXPECT(!w.spy_patrol().spies().empty());
    if (w.spy_patrol().spies().empty()) return;
    const std::uint32_t spy = w.spy_patrol().spies()[0].entity_index;
    const int q = w.spy_patrol().spies()[0].b99;
    all[spy].attitude_hostility[human] = 128;
    all[spy].attitude_fear[human] = 128;
    std::size_t rival = SIZE_MAX;
    std::vector<std::size_t> seq;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4 && rival == SIZE_MAX; ++g) {
        if (g == human || !w.gangs()[g].active) continue;
        seq = w.gang_list_sequence(static_cast<int>(g));
        if (seq.size() >= 9) rival = g;
    }
    EXPECT(rival != SIZE_MAX);   // stock Scene1 rivals have 16 / 20 / 25 list entries
    if (rival == SIZE_MAX) return;
    for (auto& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.gang == static_cast<int>(rival))
            e.identity_known_mask |= bit;
    for (std::size_t k = 0; k < 9; ++k) {
        all[seq[k]].identity_known_mask &= static_cast<std::uint8_t>(~bit);
        all[seq[k]].intelligence = 0;
    }
    // 9 distinct entries unknown (a repeated man would count once less): the count is quality.
    all[seq[0]].intelligence = 200;
    all[seq[1]].intelligence = 40;
    all[seq[2]].intelligence = 120;
    int expect = 0;
    for (int k = 0; k < q && k < 3; ++k) expect += all[seq[static_cast<std::size_t>(k)]].intelligence;
    expect >>= 2;
    // The default snitch band 128 is above 111: twice the base.
    w.snitch_fill_counts(spy, human);
    EXPECT_EQ(w.snitch_price(spy, rival, human), 2 * expect);
}

// 0x631FC0's reveal names list entries only: a reveal-all buy leaves the command, the
// specialists and the posted managers unknown.
GOC_TEST(w51_c02_snitch_reveal_never_names_off_list_people) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const std::size_t human = w08_human(w);
    const auto bit = static_cast<std::uint8_t>(1u << human);
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4 && rival == SIZE_MAX; ++g)
        if (g != human && w.gangs()[g].active && w.designated_boss_index1(g) != 0) rival = g;
    if (rival == SIZE_MAX) {
        std::puts("  (no rival - skipped)");
        return;
    }
    const std::vector<std::size_t> seq = w.gang_list_sequence(static_cast<int>(rival));
    for (auto& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.gang == static_cast<int>(rival))
            e.identity_known_mask &= static_cast<std::uint8_t>(~bit);
    // Few enough unknown entries for count 0 (reveal all, free): keep 3 of the list unknown.
    for (std::size_t k = 3; k < seq.size(); ++k) all[seq[k]].identity_known_mask |= bit;
    const auto& gd = w.gangs()[rival];
    w.debug_set_gang_cash(human, 100000);
    EXPECT(!w.spy_patrol().spies().empty());
    if (w.spy_patrol().spies().empty()) return;
    w.snitch_fill_all();   // the week's book-build counts (3 unknown: count 0, reveal all, free)
    const std::uint32_t spy = w.spy_patrol().spies()[0].entity_index;
    const auto mask = static_cast<std::uint8_t>(1u << (gd.colour_index & 3));
    (void)w.snitch_buy(human, spy, mask, 0, {spy + 1, 0, 0});
    const std::size_t boss = w.designated_boss_index1(rival);
    if (boss != 0) EXPECT((all[boss - 1].identity_known_mask & bit) == 0);
    if (gd.accountant_index1 != 0) EXPECT((all[gd.accountant_index1 - 1].identity_known_mask & bit) == 0);
    if (gd.attorney_index1 != 0) EXPECT((all[gd.attorney_index1 - 1].identity_known_mask & bit) == 0);
}

// ---- the Extort report's list feeds 0x6DE6D0's nibble step -------------------

namespace {

goc::core::Order w08_area_order(const World& w, const std::vector<const Cell*>& cells) {
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExtortBusiness;
    o.flags |= goc::core::kOrderReport;
    o.area.resize(static_cast<std::uint16_t>(w.grid()->fine_width()),
                  static_cast<std::uint16_t>(w.grid()->fine_height()));
    for (const Cell* c : cells) o.area.set(c->fine_col, c->fine_row);
    return o;
}

std::vector<Cell*> w08_keeper_shops(World& w, std::size_t want) {
    std::vector<Cell*> out;
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    for (Cell& c : grid.cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
            continue;
        if (c.occupied == 0 || c.runner_gang >= 0 || c.runner_entity != 0) continue;
        out.push_back(&c);
        if (out.size() == want) break;
    }
    return out;
}

}  // namespace

// 0x4D0F90 0x6DE6D0: a keeper whose shop is not under the reporter's
// racket is listed and his shop's nibble steps 0 -> 1; a shop under the reporter's racket
// ("our racket -> nothing") is not stepped.
GOC_TEST(w51_040_extort_report_steps_refusing_keepers_nibble) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t human = w08_human(w);
    const int g = static_cast<int>(human);
    auto shops = w08_keeper_shops(w, 2);
    EXPECT_EQ(shops.size(), 2u);
    if (shops.size() < 2) return;
    std::size_t reporter = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].gang == g) {
            reporter = i;
            break;
        }
    EXPECT(reporter != SIZE_MAX);
    if (reporter == SIZE_MAX) return;
    shops[0]->racket_gang = static_cast<std::int8_t>(g);
    shops[1]->racket_gang = -1;
    goc::core::clear_gang_nibbles(*shops[0]);
    goc::core::clear_gang_nibbles(*shops[1]);
    const goc::core::Order o = w08_area_order(w, {shops[0], shops[1]});
    shops[1]->order_flags = 2;
    w.orders().report_extort_area_nibbles(reporter, o);
    EXPECT_EQ(goc::core::gang_nibble(*shops[0], g), 0);
    EXPECT_EQ(goc::core::gang_nibble(*shops[1], g), 1);
    const auto& refused = w.orders().result_log().back();
    EXPECT_EQ(refused.code, goc::core::kResultRefused);
    EXPECT_EQ(refused.list_cells.size(), std::size_t{1});
    if (!refused.list_cells.empty()) EXPECT_EQ(refused.list_cells[0].first, shops[1]->fine_col);
    shops[1]->order_flags = 0;
    w.orders().report_extort_area_nibbles(reporter, o);
    EXPECT_EQ(w.orders().result_log().back().code, goc::core::kResultOutOfTime);
    // More reports in one rollover cap at 4 (vt+0xA4 = 0x527980).
    for (int k = 0; k < 6; ++k) w.orders().report_extort_area_nibbles(reporter, o);
    EXPECT_EQ(goc::core::gang_nibble(*shops[1], g), 4);
}

// An auto-issued order is not reported (0x6D9CA0's report bit, the stand-in).
GOC_TEST(w51_040_extort_report_skips_unreported_orders) {
    World w;
    if (!w08_load(w)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const int g = static_cast<int>(w08_human(w));
    auto shops = w08_keeper_shops(w, 1);
    EXPECT_EQ(shops.size(), 1u);
    if (shops.empty()) return;
    shops[0]->racket_gang = -1;
    goc::core::clear_gang_nibbles(*shops[0]);
    goc::core::Order o = w08_area_order(w, {shops[0]});
    o.flags = 0;   // ordinary live order, no 0x20 (0x6D9CA0 L15)
    std::size_t reporter = 0;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].gang == g) {
            reporter = i;
            break;
        }
    w.orders().report_extort_area_nibbles(reporter, o);
    EXPECT_EQ(goc::core::gang_nibble(*shops[0], g), 0);
}
