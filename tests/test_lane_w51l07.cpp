// L07 (economy, the 1:1 recode of the recorded compromises): (the racket setter
// 0x526570's vt+0x9C clear), (the Buy settle 0x4CC8F0's dispatch and the generated Lots'
// vacant flag), (0x525710's install knownness and tail). " ".
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/economy/lot_churn.h"
#include "core/entity/entity.h"
#include "core/map/city_gen.h"
#include "core/map/gang_host.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/setup_cover.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::BuyTarget;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
using goc::data::Bytes;

namespace {

bool l7_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> l7_scene(const char* name = "Scene1") {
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

CityGrid& l7_grid(World& w) { return *const_cast<CityGrid*>(w.grid()); }

int l7_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A keeper-run type-3 master off the block centre, no racket, no premises.
Cell* l7_shop(World& w) {
    for (auto& c : l7_grid(w).cells_mutable()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!c.occupied || c.runner_gang >= 0 || c.premises || c.vacant) continue;
        if (c.biz_kind == 0x80) continue;
        if (c.fine_col % 5 == 2 && c.fine_row % 5 == 2) continue;
        return &c;
    }
    return nullptr;
}

int l7_claim(const CityGrid& g, const Cell& c, int gang) {
    const auto* cl = g.block_claims(c.fine_col / 5u, c.fine_row / 5u);
    return cl ? static_cast<int>((*cl)[static_cast<std::size_t>(gang)]) : -1;
}

const Cell* l7_centre(const CityGrid& g, const Cell& c) {
    return g.at(c.fine_col - c.fine_col % 5u + 2u, c.fine_row - c.fine_row % 5u + 2u);
}

}  // namespace

// ---- ------------------------------------------------------------------------------

// 0x526570 runs vt+0x9C (0x527910, `and [ecx+28h], 0FFFFFFF0h`) at @0x5267A5 whatever the old
// owner: every gang's known bit goes, then the new owner's is set (vt+0x94 @0x5267DB).
GOC_TEST(w51l07_030_racket_setter_clears_every_known_bit) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    CityGrid& g = l7_grid(*w);
    shop->racket_gang = -1;
    shop->known_mask = 0xF;
    goc::core::set_racket_owner(g, *shop, 2);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0x4);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), 2);
    const int g2 = l7_claim(g, *shop, 2);
    const int g0 = l7_claim(g, *shop, 0);
    shop->known_mask = 0xF;
    goc::core::set_racket_owner(g, *shop, 0);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0x1);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), 0);
    EXPECT_EQ(l7_claim(g, *shop, 0), g0 + 1);
    EXPECT(l7_claim(g, *shop, 2) < g2 || g2 == 0);
    EXPECT_EQ(static_cast<int>(goc::core::gang_nibble(*shop, 0)), 0);
}

// The teardown (a2 = 0) with no old owner still runs vt+0x9C: the keeper arm of 0x525710
//calls vt+0xB4(0, 0) on a shop that has no racket.
GOC_TEST(w51l07_030_teardown_clears_all_even_without_owner) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    CityGrid& g = l7_grid(*w);
    shop->racket_gang = -1;
    shop->known_mask = 0xF;
    const int before = l7_claim(g, *shop, 1);
    goc::core::set_racket_owner(g, *shop, -1);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), -1);
    EXPECT_EQ(l7_claim(g, *shop, 1), before);
    shop->known_mask = 0xE;
    goc::core::keeper_install_clears_racket(g, *shop);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0);
}

// 0x657BE0 calls vt+0xB4 and 0x405650 and reveals no block centre; 0x526570 sets the
// cell's own bit only.
GOC_TEST(w51l07_030_generated_grant_reveals_no_block_centre) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    CityGrid g = l7_grid(*w);
    for (auto& c : g.cells_mutable()) {
        if (c.racket_gang >= 0 && (c.type == 3 || c.type == 9)) c.racket_gang = -1;
        c.known_mask = 0;
    }
    const std::vector<Cell> before = g.cells();
    const int granted = goc::core::grant_starting_businesses(g, w->gangs(), 3);
    EXPECT(granted > 0);
    int checked = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const Cell& a = before[i];
        const Cell& b = g.cells()[i];
        if (b.racket_gang >= 0 && a.racket_gang < 0) {
            EXPECT_EQ(static_cast<int>(b.known_mask), 1 << b.racket_gang);
            ++checked;
        } else if (b.racket_gang == a.racket_gang) {
            EXPECT_EQ(static_cast<int>(b.known_mask), static_cast<int>(a.known_mask));
        }
    }
    EXPECT(checked == granted);
}

// ---- ------------------------------------------------------------------------------

// 0x4CC8F0's dispatch order: no cell / type outside 1..11 -> return 1; a gang holds it -> 0;
// vacant -> the vacant arm; then the type switch (3 / 9 business, 6, 7 sub-kind 0); the default
// arm (a non-vacant Lot, types 2 / 4 / 5 / 8 / 10 / 11, a church) returns 1 with nothing done.
GOC_TEST(w51l07_031_buy_dispatch_is_4cc8f0) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    CityGrid& g = l7_grid(*w);
    const int fc = shop->fine_col, fr = shop->fine_row;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::Business);
    const auto saved = *shop;
    shop->type = 5;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::Inert);
    shop->type = 8;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::Inert);
    shop->type = 4;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::Inert);
    shop->type = 1;
    shop->vacant = false;   // a Lot without the flag: the default arm
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::Inert);
    EXPECT(goc::core::buy_stage_class(g, fc, fr) == BuyTarget::Lot);   // the stage side is unchanged
    shop->vacant = true;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::Lot);
    shop->type = 8;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::ClosedShell);   // any vacant type
    shop->type = 3;
    shop->runner_gang = 1;
    EXPECT(goc::core::buy_target_class(g, fc, fr) == BuyTarget::No);
    *shop = saved;
    EXPECT(goc::core::buy_target_class(g, 0xFFF0, 0xFFF0) == BuyTarget::Inert);
}

// A Buy on a default-arm site: no charge, no store, no news, no failure.
GOC_TEST(w51l07_031_inert_buy_settles_nothing) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    const int h = l7_human(*w);
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    std::size_t man = SIZE_MAX;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == h) {
            man = i;
            break;
        }
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    shop->type = 5;   // a type-5 shop no gang holds: 0x4CC8F0's default arm
    EXPECT(goc::core::buy_target_class(l7_grid(*w), shop->fine_col, shop->fine_row) ==
           BuyTarget::Inert);
    w->debug_set_gang_cash(static_cast<std::size_t>(h), 100000);
    const std::int64_t cash = w->gangs()[static_cast<std::size_t>(h)].cash;
    const std::size_t news = w->orders().news_events().size();
    Order b;
    b.kind = OrderKind::BuyPremises;
    b.dest_col = shop->fine_col;
    b.dest_row = shop->fine_row;
    b.money = 500;
    b.set_phase(4);
    w->orders().clear(man);
    w->orders().assign(man, b);
    w->debug_settle_week_buys();   // the gang-list visit order (0x6CFB30), as merge 224 F
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);
    EXPECT(w->gangs()[static_cast<std::size_t>(h)].cash == cash);
    EXPECT_EQ(static_cast<int>(w->orders().news_events().size()), static_cast<int>(news));
}

// ---- ------------------------------------------------------------------------------

// 0x525710 with a new occupier: vt+0x9C (every known bit), then vt+0x94(g), the block-centre
// vt+0x94(g) when its type is 1..10, the racket follow-up, vt+0xD8(0) and vt+0xBC(0).
GOC_TEST(w51l07_032_host_install_clears_others_reveals_centre_and_zeroes_the_timer) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    CityGrid& g = l7_grid(*w);
    shop->known_mask = 0xE;
    shop->closed_weeks = 8;
    shop->racket_gang = -1;
    Cell* centre = const_cast<Cell*>(l7_centre(g, *shop));
    EXPECT(centre != nullptr);
    if (!centre) return;
    if (centre->type < 1 || centre->type > 10) centre->type = 1;
    centre->known_mask = 0;
    goc::core::set_gang_host(g, *shop, 0);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0x1);
    EXPECT_EQ(static_cast<int>(shop->closed_weeks), 0);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), 0);
    const Cell* mc = centre;
    if (centre->master_col != 0xFFFF) mc = g.at(centre->master_col, centre->master_row);
    EXPECT(mc && mc->known_to(0));
    // The non-class-28 release arm is not a 0x525710 call: it keeps the bits.
    shop->known_mask = 0x6;
    goc::core::drop_gang_host_claim(g, *shop, -1);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0x6);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);
}

// The sale's keeper install (0x626FA0 -> vt+0xAC, class 15): vt+0x9C, vt+0xB4(0, 0), the tail.
GOC_TEST(w51l07_032_keeper_install_zeroes_known_and_timer) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    CityGrid& g = l7_grid(*w);
    shop->racket_gang = -1;
    shop->known_mask = 0xA;
    shop->closed_weeks = 8;
    goc::core::keeper_install_clears_racket(g, *shop);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0);
    EXPECT_EQ(static_cast<int>(shop->closed_weeks), 0);
    EXPECT(!shop->vacant);
}

// 0x557AF0: each new Lot's vt+0xAC(owner) wipes the copied nibble and sets the holder's bit and
// the block centre's; vt+0xBC(4) follows the install.
GOC_TEST(w51l07_032_shut_raze_lots_known_to_the_holder_only) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w || !w->econ_state()) return;
    const int h = l7_human(*w);
    Cell* shop = l7_shop(*w);
    EXPECT(shop != nullptr);
    if (!shop) return;
    CityGrid& g = l7_grid(*w);
    const std::size_t ci = g.cell_index_of(*shop);
    const std::uint16_t col = shop->fine_col, row = shop->fine_row;
    shop->runner_gang = static_cast<std::int8_t>(h);
    shop->known_mask = 0xF;
    EXPECT(goc::core::demolish_for_shutdown(
        g, const_cast<goc::data::EconState&>(*w->econ_state()), ci, h));
    const std::size_t bi = (static_cast<std::size_t>(row) / 5u) * 25u;   // silence unused
    (void)bi;
    int lots = 0;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            const Cell* c = g.at(static_cast<std::uint32_t>(static_cast<int>(col) + dx),
                                 static_cast<std::uint32_t>(static_cast<int>(row) + dy));
            if (!c || c->type != 1 || c->runner_gang != h) continue;
            if (c->fine_col / 5u != col / 5u || c->fine_row / 5u != row / 5u) continue;
            EXPECT_EQ(static_cast<int>(c->known_mask & ~(1u << h)), 0);
            EXPECT(c->known_to(h));
            EXPECT_EQ(static_cast<int>(c->closed_weeks), 4);
            ++lots;
        }
    EXPECT(lots >= 1);
}

// 0x61F870 case 1 / vt+0x5C: the Setup cover reads a held centre Lot's known bit and vacant flag.
GOC_TEST(w51l07_032_setup_cover_reads_the_lots_known_bit) {
    if (!l7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l7_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    const int h = l7_human(*w);
    CityGrid& g = l7_grid(*w);
    Cell* c = nullptr;
    for (auto& cc : g.cells_mutable())
        if (cc.fine_col % 5 == 2 && cc.fine_row % 5 == 2 && cc.type == 1 && cc.runner_gang < 0 &&
            !cc.premises && cc.master_col == 0xFFFF) {
            c = &cc;
            break;
        }
    EXPECT(c != nullptr);
    if (!c) return;
    c->runner_gang = static_cast<std::int8_t>(h);
    c->kind_code = 1;
    c->vacant = true;
    // the cover keeps a centre in +0x10C only when a neighbour is held (+0x1DC)
    Cell* nb = const_cast<Cell*>(g.at(c->fine_col - 1u, c->fine_row));
    EXPECT(nb != nullptr);
    if (!nb) return;
    nb->type = 1;
    nb->kind_code = 1;
    nb->master_col = 0xFFFF;
    nb->master_row = 0xFFFF;
    nb->runner_gang = static_cast<std::int8_t>(h);
    const auto& ents = w->entities().all();
    c->known_mask = 0;
    auto s = goc::game::build_setup_sites(g, ents, h, nullptr, nullptr);
    EXPECT(!s.ill.test(c->fine_col, c->fine_row));
    c->known_mask = static_cast<std::uint8_t>(1u << h);
    s = goc::game::build_setup_sites(g, ents, h, nullptr, nullptr);
    EXPECT(s.ill.test(c->fine_col, c->fine_row));
    c->vacant = false;
    s = goc::game::build_setup_sites(g, ents, h, nullptr, nullptr);
    EXPECT(!s.ill.test(c->fine_col, c->fine_row));
    EXPECT(!s.s1.test(c->fine_col, c->fine_row));
}
