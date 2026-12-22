// Lane econ2 (1.4): (the Extort roll 0x4DD9C0), (2) (the org
// bribe: 0x4B3C50 L419, 0x4D0060's class 0x23 arm, 0x4DD6A0) and (Bribe on a
// shop keeper, class 0x0F). Retail-rule pins: each names the rule and its address.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/setup_cover.h"
#include "data/codec/dat_codec.h"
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

bool econ2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

bool econ2_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

// A free business master with a keeper (no racket, no runner, not closed).
bool econ2_free_keeper(const Cell& c) {
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
    if (!c.is_business() || c.racket_gang >= 0 || c.closed_weeks != 0) return false;
    int g = c.runner_gang;
    if (g < 0 && c.premises && c.premises->ill_type <= 14) g = c.premises->owner_gang;
    return g < 0 && c.occupied != 0;
}

std::size_t econ2_man(const World& w, int gang, int min_intim) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == gang &&
            all[i].raw_tag == 29 && all[i].intimidation >= min_intim)
            return i;
    return SIZE_MAX;
}

void econ2_park_beside(World& w, std::size_t man, const Cell& c) {
    auto& am = w.entities_mutable().all_mutable();
    for (int r = 1; r <= 3; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx)
                if (std::max(std::abs(dx), std::abs(dy)) == r &&
                    w.movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    am[man].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                    am[man].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                    return;
                }
}

void econ2_run_order(World& w, std::size_t man, const Order& o) {
    w.orders().clear(man);
    w.orders().assign(man, o);
    for (int t = 0; t < 4000 && w.orders().queue(man)->has_current(); ++t) w.debug_run_ticks(1);
}

void econ2_extort(World& w, std::size_t man, Cell& c) {
    econ2_park_beside(w, man, c);
    Order o;
    o.kind = OrderKind::ExtortBusiness;
    o.dest_col = c.fine_col;
    o.dest_row = c.fine_row;
    const auto* grid = w.grid();
    o.area.resize(static_cast<std::uint16_t>(grid->fine_width()),
                  static_cast<std::uint16_t>(grid->fine_height()));
    o.area.set(c.fine_col, c.fine_row);
    econ2_run_order(w, man, o);
}

}  // namespace

// 0x4DD9C0's free-shop gate. The man wins iff the keeper's 0x5A4400(g)
// ((h - f + 256) >> 1) is BELOW his +0xB2 + 108 (@0x4DDAC2-@0x4DDADE: `jge` to the fail arm
// @0x4DDBE7). At exactly +0xB2 + 108 he fails; one point lower he wins.
GOC_TEST(econ2_extort_free_gate_fails_at_intimidation_plus_108_4dd9c0) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 30);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    const int I = w.entities().all()[man].intimidation;
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c) && shops.size() < 2) shops.push_back(&c);
    EXPECT_EQ(static_cast<int>(shops.size()), 2);
    if (shops.size() != 2) return;
    // f = 0: resistance = (h + 256) >> 1, exact for an even h.
    shops[0]->occ_hostility[0] = static_cast<std::uint8_t>(2 * (I + 108) - 256);
    shops[0]->occ_fear[0] = 0;
    shops[1]->occ_hostility[0] = static_cast<std::uint8_t>(2 * (I + 107) - 256);
    shops[1]->occ_fear[0] = 0;
    econ2_extort(w, man, *shops[0]);
    econ2_extort(w, man, *shops[1]);
    std::printf("  I %d: shop at res %d -> racket %d; shop at res %d -> racket %d\n", I, I + 108,
                shops[0]->racket_gang, I + 107, shops[1]->racket_gang);
    EXPECT_EQ(static_cast<int>(shops[0]->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shops[1]->racket_gang), 0);
    // The win's attitude write: vt+0x6C(g, -16) and 0x5A2BB0(g, +16) (@0x4DDB02-@0x4DDB15).
    EXPECT_EQ(static_cast<int>(shops[1]->occ_hostility[0]), 2 * (I + 107) - 256 - 16);
    EXPECT_EQ(static_cast<int>(shops[1]->occ_fear[0]), 16);
}

// 0x4DD9C0's rival-held contest (@0x4DDCD7-@0x4DDD4E): the man loses when
// res(me) + popcount(owner +0x54C) + 20 >= res(owner) + popcount(his own +0x54C) (the first
// 0x404DD1 = 0x4125C0 runs on the man's gang +0x54C, the second on the owner's, `jge`).
GOC_TEST(econ2_extort_rival_contest_ties_lose_4dd9c0) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 30);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c) && shops.size() < 2) shops.push_back(&c);
    EXPECT_EQ(static_cast<int>(shops.size()), 2);
    if (shops.size() != 2) return;
    const int mine = grid->claimed_blocks(0), theirs = grid->claimed_blocks(1);
    const int d = theirs + 20 - mine;   // res(owner) - res(me) at the tie
    std::printf("  claims g0 %d, g1 %d: tie gap %d\n", mine, theirs, d);
    EXPECT(d >= 0 && d < 120);
    if (d < 0 || d >= 120) return;
    const int me = 130;   // under +0xB2 + 108 for a man with +0xB2 >= 30: the gate passes
    for (int k = 0; k < 2; ++k) {
        Cell& c = *shops[static_cast<std::size_t>(k)];
        c.racket_gang = 1;
        c.occ_hostility[0] = static_cast<std::uint8_t>(2 * (me - 128));
        c.occ_fear[0] = 0;
        c.occ_hostility[1] = static_cast<std::uint8_t>(2 * (me + d + k - 128));
        c.occ_fear[1] = 0;
    }
    econ2_extort(w, man, *shops[0]);
    econ2_extort(w, man, *shops[1]);
    std::printf("  tie -> racket %d; one over -> racket %d\n", shops[0]->racket_gang,
                shops[1]->racket_gang);
    EXPECT_EQ(static_cast<int>(shops[0]->racket_gang), 1);
    EXPECT_EQ(static_cast<int>(shops[1]->racket_gang), 0);
}

// (2): 0x4B3C50's bribe block plants an org that wins the pick. The order (kind 0x11,
// 0x6751F0) takes the org (+0x20), its office spot (+0x18) and the class-35 vt+0x64 = 0x702F30
// price: Constants[116] + Constants[117] * (u8)0x5A4400(g) / 255 (+0x24), paid from +0x518.
GOC_TEST(econ2_ai_bribe_block_plants_the_org_at_the_reporter_price_702f30) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t g = 1;
    auto& orgs = w.newspaper_orgs_mutable();
    EXPECT(!orgs.empty());
    if (orgs.empty()) return;
    auto& all = w.entities_mutable().all_mutable();
    for (Entity& e : all)
        if (e.kind == EntityKind::Building && e.raw_tag == 24) e.attitude_hostility[g] = 0;
    for (auto& o : orgs) o.hostility[g] = 0;
    orgs[0].hostility[g] = 250;
    orgs[0].fear[g] = 0;
    w.debug_set_gang_budget(g, 1000000);
    const std::int64_t budget0 = w.gangs()[g].ledger.ai_budget;
    Order o;
    std::int64_t price = 0;
    const int r = w.debug_ai_assets_bribe(g, &o, &price);
    const auto* k = w.constants();
    const int quote = goc::data::constant_or(k, 116, 2000) +
                      goc::data::constant_or(k, 117, 2000) * ((250 + 256) >> 1) / 255;
    std::printf("  r %d place %u org %u money %d (quote %d) dest (%u,%u)\n", r,
                static_cast<unsigned>(o.target_place), static_cast<unsigned>(o.target_org),
                o.money, quote, o.dest_col, o.dest_row);
    EXPECT_EQ(r, 1);
    EXPECT(o.kind == OrderKind::BribePerson);
    EXPECT_EQ(static_cast<int>(o.target_place), static_cast<int>(Order::kTargetOrg));
    EXPECT_EQ(static_cast<int>(o.target_org), 0);
    EXPECT_EQ(o.target_index1, 0u);
    EXPECT_EQ(o.money, quote);
    EXPECT_EQ(static_cast<int>(o.dest_col), static_cast<int>(orgs[0].office_col));
    EXPECT_EQ(static_cast<int>(o.dest_row), static_cast<int>(orgs[0].office_row));
    EXPECT_EQ(w.gangs()[g].ledger.ai_budget, budget0 - quote);
}

// (2): the planted org order runs 0x4D0060's class-0x23 arm to the org's own cell and
// 0x4DD6A0 on the org: v14 = +0x80 + +0xB2 over its 0x5A4400(g) -> the price leaves the cash
// for +0x500, vt+0x34 sets the bribed bit, hostility := low byte of h * 80 / 100 (vt+0x68 =
// 0x5A2C50) and fear := f * 110 / 100 (0x5A42E0). A briber at or under the resistance is refused
// and nothing is written.
GOC_TEST(econ2_bribe_org_order_rolls_4dd6a0_on_the_org) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t man = econ2_man(w, 0, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& orgs = w.newspaper_orgs_mutable();
    EXPECT(!orgs.empty());
    if (orgs.empty()) return;
    auto& me = w.entities_mutable().all_mutable()[man];
    me.intelligence = 60;
    me.intimidation = 60;   // v14 = 120
    orgs[0].hostility[0] = 100;
    orgs[0].fear[0] = 90;   // res = (100 - 90 + 256) >> 1 = 133 > 120: refused
    Order o;
    o.kind = OrderKind::BribePerson;
    o.target_place = Order::kTargetOrg;
    o.target_org = 0;
    o.money = 1234;
    econ2_park_beside(w, man, *w.grid()->at(orgs[0].office_col, orgs[0].office_row));
    const std::int64_t cash0 = w.gangs()[0].cash;
    econ2_run_order(w, man, o);
    std::printf("  refused: h %u f %u bribed %u cash %lld -> %lld\n", orgs[0].hostility[0],
                orgs[0].fear[0], orgs[0].bribed, static_cast<long long>(cash0),
                static_cast<long long>(w.gangs()[0].cash));
    EXPECT_EQ(static_cast<int>(orgs[0].hostility[0]), 100);
    EXPECT_EQ(static_cast<int>(orgs[0].fear[0]), 90);
    EXPECT_EQ(static_cast<int>(orgs[0].bribed), 0);
    orgs[0].fear[0] = 120;   // res = (100 - 120 + 256) >> 1 = 118 < 120: accepted
    const std::int64_t cash1 = w.gangs()[0].cash;
    const std::int64_t paid1 = w.gangs()[0].ledger.purchases_paid;
    econ2_park_beside(w, man, *w.grid()->at(orgs[0].office_col, orgs[0].office_row));
    econ2_run_order(w, man, o);
    std::printf("  accepted: h %u f %u bribed %u paid %lld\n", orgs[0].hostility[0],
                orgs[0].fear[0], orgs[0].bribed,
                static_cast<long long>(w.gangs()[0].ledger.purchases_paid - paid1));
    EXPECT_EQ(static_cast<int>(orgs[0].hostility[0]), 80);
    EXPECT_EQ(static_cast<int>(orgs[0].fear[0]), 132);
    EXPECT_EQ(static_cast<int>(orgs[0].bribed), 1);
    EXPECT_EQ(w.gangs()[0].ledger.purchases_paid - paid1, 1234);
    EXPECT(w.gangs()[0].cash <= cash1 - 1234);
}

// A Bribe whose target is a shop's tag-15 keeper (class 0x0F) runs the same
// arm (the dest := the keeper's +0x3E / +0x3F, his shop) and 0x4DD6A0 on the keeper's bytes.
GOC_TEST(econ2_bribe_keeper_order_rolls_4dd6a0_on_the_keeper) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c)) { shop = &c; break; }
    EXPECT(shop != nullptr);
    if (!shop) return;
    auto& me = w.entities_mutable().all_mutable()[man];
    me.intelligence = 50;
    me.intimidation = 50;   // v14 = 100
    shop->occ_hostility[0] = 60;
    shop->occ_fear[0] = 200;   // res = (60 - 200 + 256) >> 1 = 58
    Order o;
    o.kind = OrderKind::BribePerson;
    o.target_place = Order::kTargetKeeper;
    o.dest_col = shop->fine_col;
    o.dest_row = shop->fine_row;
    o.money = 300;
    econ2_park_beside(w, man, *shop);
    const std::int64_t paid0 = w.gangs()[0].ledger.purchases_paid;
    econ2_run_order(w, man, o);
    std::printf("  keeper (%u,%u): h %u f %u bribed %u paid %lld\n", shop->fine_col,
                shop->fine_row, shop->occ_hostility[0], shop->occ_fear[0], shop->occ_bribed,
                static_cast<long long>(w.gangs()[0].ledger.purchases_paid - paid0));
    EXPECT_EQ(static_cast<int>(shop->occ_hostility[0]), 48);
    EXPECT_EQ(static_cast<int>(shop->occ_fear[0]), 220);
    EXPECT_EQ(static_cast<int>(shop->occ_bribed), 1);
    EXPECT_EQ(w.gangs()[0].ledger.purchases_paid - paid0, 300);
    // A shop that lost its keeper is a null target: the order ends, nothing paid.
    shop->occupied = 0;
    const std::int64_t paid1 = w.gangs()[0].ledger.purchases_paid;
    econ2_run_order(w, man, o);
    EXPECT_EQ(w.gangs()[0].ledger.purchases_paid, paid1);
}

// GOCS v226: the Bribe order's place target, the keepers' bribed bits and the orgs' +0x20 /
// +0x24 bytes round-trip.
GOC_TEST(econ2_save_keeps_the_bribe_place_and_org_bytes_v226) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& orgs = w.newspaper_orgs_mutable();
    EXPECT(orgs.size() >= 2u);
    if (orgs.size() < 2) return;
    orgs[1].crime = {11, 22, 33, 44};
    orgs[1].bribed = 5;
    orgs[1].tip_marks = 9;
    Cell& c7 = grid->cells_mutable()[777];
    c7.occ_bribed = 6;
    Order o;
    o.kind = OrderKind::BribePerson;
    o.target_place = Order::kTargetOrg;
    o.target_org = 1;
    w.orders().clear(man);
    w.orders().assign(man, o);
    const std::string tmp = (fs::temp_directory_path() / "econ2_v226.sav").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    orgs[1].crime = {0, 0, 0, 0};
    orgs[1].bribed = 0;
    orgs[1].tip_marks = 0;
    c7.occ_bribed = 0;
    w.orders().clear(man);
    EXPECT(goc::core::load_world_state(w, "Scene1", tmp));
    const auto& o1 = w.newspaper_orgs()[1];
    EXPECT_EQ(static_cast<int>(o1.crime[2]), 33);
    EXPECT_EQ(static_cast<int>(o1.bribed), 5);
    EXPECT_EQ(static_cast<int>(o1.tip_marks), 9);
    EXPECT_EQ(static_cast<int>(w.grid()->cells()[777].occ_bribed), 6);
    const auto* q = w.orders().queue(man);
    EXPECT(q != nullptr && q->has_current());
    if (q && q->has_current()) {
        EXPECT_EQ(static_cast<int>(q->current()->target_place),
                  static_cast<int>(Order::kTargetOrg));
        EXPECT_EQ(static_cast<int>(q->current()->target_org), 1);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// Squealers (lane econ2): a lit shop's tag-15 keeper is a row of the Intimidate / Assault / Kill /
// Bribe pages (0x5AB500 adds the occupier with 0x407A13(vt+0xA8) for each cell its terms light; a
// tip-marked keeper lights the cell, 0x5A4720). Clicking his shop stages him.
GOC_TEST(econ2_tip_marked_keeper_is_a_row_on_the_person_pages_5ab500) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c)) { shop = &c; break; }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->racket_gang = 0;   // he already pays the human (a squealer on a paying shop)
    shop->occ_tip_marks = 1;
    const auto sites = goc::game::build_setup_sites(*grid, w.entities().all(), 0, nullptr,
                                                    &w.newspaper_orgs());
    for (const int kind : {0x11, 0x13, 0x18, 0x1A}) {
        const goc::game::PageRow r = goc::game::page_row_entry(
            sites, kind, *grid, w.entities().all(), shop->fine_col, shop->fine_row);
        std::printf("  kind 0x%02X: ent %zu place %u at (%d,%d)\n", kind, r.ent,
                    static_cast<unsigned>(r.place.place), r.place.col, r.place.row);
        EXPECT_EQ(static_cast<int>(r.place.place), static_cast<int>(Order::kTargetKeeper));
        EXPECT_EQ(r.place.col, static_cast<int>(shop->fine_col));
    }
}

// Squealers: Intimidate on a keeper whose shop already pays the man's gang. 0x4DE030's keeper arm
// accepts a shop with no racket or the man's own (@0x4DE1B2): hostility -32, fear +32 (so his
// +0x20 squeal baseline 0x5A4520 = C[63] + h - f (+20 off turf) falls 64), flags |= 0x10.
GOC_TEST(econ2_intimidate_keeper_on_a_paying_shop_4de030) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 40);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c)) { shop = &c; break; }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->racket_gang = 0;
    shop->occ_hostility[0] = 100;
    shop->occ_fear[0] = 100;   // resistance 128, under any crew's +0xB2 sum + 120
    Order o;
    o.kind = OrderKind::IntimidatePerson;
    o.target_place = Order::kTargetKeeper;
    o.dest_col = shop->fine_col;
    o.dest_row = shop->fine_row;
    econ2_park_beside(w, man, *shop);
    econ2_run_order(w, man, o);
    std::printf("  keeper h %u f %u flags 0x%X racket %d\n", shop->occ_hostility[0],
                shop->occ_fear[0], shop->order_flags, shop->racket_gang);
    EXPECT_EQ(static_cast<int>(shop->occ_hostility[0]), 68);
    EXPECT_EQ(static_cast<int>(shop->occ_fear[0]), 132);
    EXPECT((shop->order_flags & 0x10) != 0);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), 0);
}

// Squealers: Assault on a keeper (0x4D6060's class-15 arm -> 0x4DFCB0): a man whose Fists beat
// the keeper's 16 (v40 = (8 * Fists + crew) >> 3) lowers hostility 32 and raises fear 32 on a
// paying shop; the crime is filed (vt+0x144).
GOC_TEST(econ2_assault_keeper_4dfcb0) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c) && shops.size() < 2) shops.push_back(&c);
    EXPECT_EQ(static_cast<int>(shops.size()), 2);
    if (shops.size() != 2) return;
    auto& all = w.entities_mutable().all_mutable();
    for (Entity& x : all)   // no crew: v40 = Fists
        if (x.head_index1 == man + 1) x.head_index1 = 0;
    const auto run = [&](Cell& c, int fists) {
        all[man].skills_aux[1] = static_cast<std::uint8_t>(fists);
        c.racket_gang = 0;
        c.occ_hostility[0] = 100;
        c.occ_fear[0] = 100;
        Order o;
        o.kind = OrderKind::AssaultPerson;
        o.target_place = Order::kTargetKeeper;
        o.dest_col = c.fine_col;
        o.dest_row = c.fine_row;
        econ2_park_beside(w, man, c);
        econ2_run_order(w, man, o);
    };
    const std::size_t crimes0 = w.justice().crimes().size();
    run(*shops[0], 16);   // v40 = 16 <= 16: refused
    run(*shops[1], 17);   // 17 > 16: the keeper arm
    std::printf("  fists 16: h %u f %u; fists 17: h %u f %u; crimes +%zu\n",
                shops[0]->occ_hostility[0], shops[0]->occ_fear[0], shops[1]->occ_hostility[0],
                shops[1]->occ_fear[0], w.justice().crimes().size() - crimes0);
    // The roll's mark is the hostility; the fear also takes the 0x4DE430(100) cascade on the
    // keeper (and the debrief's 50), refused or not, so it is not the roll's signal.
    EXPECT_EQ(static_cast<int>(shops[0]->occ_hostility[0]), 100);
    EXPECT_EQ(static_cast<int>(shops[1]->occ_hostility[0]), 68);
    EXPECT(shops[1]->occ_fear[0] >= 132);
    EXPECT(w.justice().crimes().size() > crimes0);
    // Equal keys prepend (0x4DFCB0). The next walk sees the
    // relinked list even if the keeper refused.
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 2; ++i)
        if (i != man && all[i].alive && all[i].raw_tag == 29 && all[i].gang == 0)
            men.push_back(i);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    const auto a = men[0], b = men[1];
    for (const auto i : {a, b}) {
        all[i].head_index1 = static_cast<std::uint32_t>(man + 1);
        all[i].skills_aux[1] = 0;
    }
    all[a].head_seq = 1;
    all[b].head_seq = 2;
    run(*shops[0], 16);
    EXPECT_EQ(all[b].head_seq, 1u);
    EXPECT_EQ(all[a].head_seq, 2u);
}

// Squealers: Kill on a keeper (0x4D6E40's class-15 arm -> 0x4E0220): he dies (0x5A3A70 -> vt+8
// 0x5A3830 -> 0x525710's null arm): the shop falls vacant, its racket cleared, closure 4.
GOC_TEST(econ2_kill_keeper_vacates_the_shop_4e0220) {
    if (!econ2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(econ2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = econ2_man(w, 0, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (econ2_free_keeper(c)) { shop = &c; break; }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->racket_gang = 0;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.target_place = Order::kTargetKeeper;
    o.dest_col = shop->fine_col;
    o.dest_row = shop->fine_row;
    econ2_park_beside(w, man, *shop);
    econ2_run_order(w, man, o);
    std::printf("  occupied %u racket %d closed %u\n", shop->occupied, shop->racket_gang,
                shop->closed_weeks);
    EXPECT_EQ(static_cast<int>(shop->occupied), 0);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shop->closed_weeks), 4);
}
