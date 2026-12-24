// Lane simrest (1.4, 2026-12-09).
// The reads are " ".
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/entity/entity.h"
#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/map/gang_host.h"
#include "core/orders/order_system.h"
#include "core/sim/command_tabs.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/setup_cover.h"
#include "game/target_gate.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/hire_page.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool sr_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> sr_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs) || !w->grid()) return nullptr;
    return w;
}

CityGrid& sr_grid(World& w) { return *const_cast<CityGrid*>(w.grid()); }
EntityStore& sr_store(World& w) { return const_cast<EntityStore&>(w.entities()); }

// A free keeper-run business master: no gang, no racket, open, not under works.
Cell* sr_free_shop(World& w, const Cell* skip = nullptr) {
    for (Cell& c : sr_grid(w).cells_mutable()) {
        if (&c == skip) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || !c.is_business() || c.biz_kind == 0x80) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0) continue;
        if (c.premises || c.racket_gang >= 0 || c.closed_weeks != 0 || c.works_state != 0)
            continue;
        if ((c.order_flags & 0x100) == 0) continue;
        return &c;
    }
    return nullptr;
}

std::size_t sr_member(const World& w, int g, int tag, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

int sr_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// The marks a previous occupier left on the cell, which a new occupier's 0x525710 resets:
// the nibbles (vt+0xA4(g, 0)), +0x3C (L132), every known bit (vt+0x9C, L575),
// the closure timer (vt+0xBC(0)) and a rival's racket (the install's 0x526570 follow-up).
void sr_dirty(CityGrid& grid, Cell& c, int g, int rival) {
    for (int k = 0; k < 4; ++k) goc::core::set_gang_nibble(c, k, 3);
    c.gang_tiers = 0x55;
    goc::core::set_racket_owner(grid, c, rival);
    c.known_mask = 0x0F;
    (void)g;
}

void sr_expect_installed(const Cell& c, int g) {
    std::printf("  nibbles 0x%04X tiers 0x%02X known 0x%X racket %d closed %d\n",
                static_cast<unsigned>(c.gang_nibbles), static_cast<unsigned>(c.gang_tiers),
                static_cast<unsigned>(c.known_mask), static_cast<int>(c.racket_gang),
                static_cast<int>(c.closed_weeks));
    EXPECT_EQ(static_cast<unsigned>(c.gang_nibbles), 0u);
    EXPECT_EQ(static_cast<unsigned>(c.gang_tiers), 0u);
    // vt+0x9C cleared every bit; the install arm's vt+0x94(g) set the host's (the block-centre
    // reveal may only add the host's bit, on the centre cell).
    EXPECT_EQ(static_cast<unsigned>(c.known_mask), 1u << static_cast<unsigned>(g));
    EXPECT_EQ(static_cast<int>(c.racket_gang), g);
    EXPECT_EQ(static_cast<int>(c.closed_weeks), 0);
}

}  // namespace

// Assets' business pass closes a losing business through vt+0x120 =
// 0x627F10: his +0x150 bit 0 clears (@0x627F4A) and vt+0xAC(his +0x74) @0x627F58 runs the
// whole 0x525710 for the command - the class-28 teardown (home := the HQ), the
// nibbles / +0x3C / known bits, the class-30 install arm (own bit, racket follow-up) and the
// tail vt+0xBC(0). Before the lane only the list move ran, so the cell kept the old marks.
GOC_TEST(simrest_ai_close_627F10_runs_the_full_525710_install) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    CityGrid& grid = sr_grid(*w);
    const int g = 1;
    const int rival = 2;
    Cell* c = sr_free_shop(*w);
    const std::size_t man = sr_member(*w, g, 29);
    EXPECT(c != nullptr && man != SIZE_MAX);
    if (!c || man == SIZE_MAX) return;
    goc::core::set_gang_host(grid, *c, g);
    c->runner_entity = static_cast<std::uint32_t>(man) + 1;
    c->biz_profit = -5;
    c->order_flags = static_cast<std::uint16_t>(c->order_flags | 0x100);
    sr_dirty(grid, *c, g, rival);
    c->closed_weeks = 0;
    Entity& m = sr_store(*w).all_mutable()[man];
    m.post_cleared = false;
    m.home_col = static_cast<std::uint8_t>(c->fine_col);
    m.home_row = static_cast<std::uint8_t>(c->fine_row);
    (void)w->ai_business_pass(static_cast<std::size_t>(g));
    EXPECT_EQ(static_cast<int>(c->order_flags & 0x100), 0);
    EXPECT_EQ(c->runner_entity, 0u);
    EXPECT_EQ(static_cast<int>(c->runner_gang), g);
    sr_expect_installed(*c, g);
    const auto& gd = w->gangs()[static_cast<std::size_t>(g)];
    EXPECT(m.post_cleared);
    EXPECT_EQ(static_cast<int>(m.home_col), gd.hq_col & 0xFF);
    EXPECT_EQ(static_cast<int>(m.home_row), gd.hq_row & 0xFF);
}

// The Run settle 0x4CC360's vt+0xAC(man) (a new occupier) is the whole
// 0x525710 class-28 install, not only the list move: the old marks go and the racket follows
// the host. The Run is driven as test_lane_sellboss drives it.
GOC_TEST(simrest_run_4CC360_runs_the_full_525710_install) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    CityGrid& grid = sr_grid(*w);
    const int hg = sr_human(*w);
    const int rival = (hg + 1) % static_cast<int>(w->gangs().size());
    Cell* c = sr_free_shop(*w);
    const std::size_t occ = sr_member(*w, hg, 29);
    const std::size_t man = occ == SIZE_MAX ? SIZE_MAX : sr_member(*w, hg, 29, occ);
    EXPECT(c != nullptr && occ != SIZE_MAX && man != SIZE_MAX);
    if (!c || occ == SIZE_MAX || man == SIZE_MAX) return;
    goc::core::set_gang_host(grid, *c, hg);
    c->runner_entity = static_cast<std::uint32_t>(occ) + 1;
    c->occupied = 1;
    auto& all = sr_store(*w).all_mutable();
    auto& mv = w->movement();
    bool parked = false;
    for (int r = 1; r <= 5 && !parked; ++r)
        for (int dy = -r; dy <= r && !parked; ++dy)
            for (int dx = -r; dx <= r && !parked; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (!mv.walkable(c->fine_col + dx, c->fine_row + dy)) continue;
                all[man].fine_col = static_cast<std::uint16_t>(c->fine_col + dx);
                all[man].fine_row = static_cast<std::uint16_t>(c->fine_row + dy);
                parked = true;
            }
    EXPECT(parked);
    Order run;
    run.kind = OrderKind::RunBusiness;
    run.dest_col = c->fine_col;
    run.dest_row = c->fine_row;
    w->orders().clear(man);
    w->orders().assign(man, run);
    for (int t = 0; t < 3000 && w->orders().queue(man)->has_current(); ++t) {
        if (t == 0) sr_dirty(grid, *c, hg, rival);
        w->debug_run_ticks(1);
    }
    w->debug_settle_week_buys();
    std::printf("  runner %u (man %zu)\n", c->runner_entity, man);
    EXPECT_EQ(c->runner_entity, static_cast<std::uint32_t>(man) + 1);
    sr_expect_installed(*c, hg);
}

// A cell its command hosts (class 30, no stationed man) in a rival's Extort
// area is listed (0x4D0F90 / 0x49AE90: 0x712D30 is false for another gang's command) and
// 0x6DE6D0 steps the command's home cell (+0x3E / +0x3F): zeroed by the ctor
// 0x6CBE10 (L130), written by his own Run / Buy. Before the lane the cell was dropped.
GOC_TEST(simrest_extort_report_steps_the_hosting_commands_home) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    CityGrid& grid = sr_grid(*w);
    const int g = sr_human(*w);
    const int h = (g + 1) % static_cast<int>(w->gangs().size());
    Cell* hosted = sr_free_shop(*w);
    Cell* home = hosted ? sr_free_shop(*w, hosted) : nullptr;
    const std::uint32_t boss1 = w->designated_boss_index1(static_cast<std::size_t>(h));
    const std::size_t reporter = sr_member(*w, g, 29);
    EXPECT(hosted != nullptr && home != nullptr && boss1 != 0 && reporter != SIZE_MAX);
    if (!hosted || !home || boss1 == 0 || reporter == SIZE_MAX) return;
    goc::core::set_gang_host(grid, *hosted, h);
    hosted->runner_entity = 0;
    goc::core::clear_gang_nibbles(*home);
    Entity& boss = sr_store(*w).all_mutable()[boss1 - 1];
    Order o;
    o.kind = OrderKind::ExtortBusiness;
    o.flags |= goc::core::kOrderReport;
    o.area.resize(static_cast<std::uint16_t>(grid.fine_width()),
                  static_cast<std::uint16_t>(grid.fine_height()));
    o.area.set(hosted->fine_col, hosted->fine_row);
    // The command's ctor home (0, 0): an edge cell outside types 1..10, nothing steps.
    boss.home_col = 0;
    boss.home_row = 0;
    const Cell* edge = grid.at(0, 0);
    EXPECT(edge == nullptr || edge->type < 1 || edge->type > 10);
    w->orders().report_extort_area_nibbles(reporter, o);
    EXPECT_EQ(goc::core::gang_nibble(*home, g), 0);
    // A Run / Buy wrote his home: that cell steps for the reporter's gang, once per report.
    boss.home_col = static_cast<std::uint8_t>(home->fine_col);
    boss.home_row = static_cast<std::uint8_t>(home->fine_row);
    w->orders().report_extort_area_nibbles(reporter, o);
    std::printf("  home (%u,%u) nibble g%d = %d\n", home->fine_col, home->fine_row, g,
                goc::core::gang_nibble(*home, g));
    EXPECT_EQ(goc::core::gang_nibble(*home, g), 1);
    EXPECT_EQ(goc::core::gang_nibble(*hosted, g), 0);
    // The reporter's own command is skipped (0x712D30: class 26..31 of his gang).
    goc::core::set_gang_host(grid, *hosted, g);
    hosted->runner_entity = 0;
    const std::uint32_t own1 = w->designated_boss_index1(static_cast<std::size_t>(g));
    if (own1 != 0) {
        Entity& own = sr_store(*w).all_mutable()[own1 - 1];
        own.home_col = static_cast<std::uint8_t>(home->fine_col);
        own.home_row = static_cast<std::uint8_t>(home->fine_row);
    }
    w->orders().report_extort_area_nibbles(reporter, o);
    EXPECT_EQ(goc::core::gang_nibble(*home, g), 1);
}

// ---- ---------------------------------------------------------------------

namespace {

struct SrGen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

SrGen& sr_gen() {
    static SrGen f = [] {
        SrGen x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.ok = x.names.has_value() && x.app.ok();
        return x;
    }();
    return f;
}

// New Game reference, 40 x 32. The city constructor enters 0x5330C0
// after 1280 style rolls and returns after 282610 total rolls. The
// fingerprint is over the sorted (block x, block y, slot, kind) records
// read from the original, independent of the order used by CityGrid.
GOC_TEST(citygen_shared_stream_matches_reference_layout_and_every_business) {
    SrGen& f = sr_gen();
    if (!f.ok) { std::printf("  (skipped: no install)\n"); return; }
    rev3::BookRig rig("citygen_shared");
    EXPECT(rig.load());
    goc::core::CityGenParams p;
    p.seed = 799860453u;
    p.person_looks = &rig.world.appearance_tables();
    EXPECT(p.person_looks->ready());
    auto r = goc::core::generate_city(p, f.tables, &f.app, &*f.names, f.ver_pool, f.hor_pool,
                                      &*rig.assets.game_constants, &*rig.assets.chargen_table,
                                      &*rig.assets.crime_table, &*rig.assets.suspicion_table);
    EXPECT(r.has_value());
    if (!r) return;
    EXPECT(r->boot.has_value());
    if (!r->boot) return;
    // The actual 40 x 32 New Game trace. A later rejection loop can
    // rejoin the stream, so pin intermediate positions as well as the end.
    const auto& boot = *r->boot;
    EXPECT_EQ(boot.traffic_rng_state, 813898188u);
    EXPECT_EQ(boot.population_rng_state, 2130706942u);
    EXPECT_EQ(boot.hq_rng_state, 98112497u);
    EXPECT_EQ(boot.supply_rng_state, 67229573u);
    EXPECT_EQ(boot.roster_rng_state, 513453525u);
    EXPECT_EQ(boot.warmup_rng_state, 695070413u);
    EXPECT_EQ(boot.reserve.size(), 119u);
    EXPECT_EQ(boot.hoods[8].fine_col, 97);
    EXPECT_EQ(boot.hoods[8].fine_row, 88);
    EXPECT(std::none_of(boot.reserve.begin(), boot.reserve.end(), [](const auto& e) {
        return e.fine_col == 97 && e.fine_row == 88;
    }));
    const int hq[4][2] = {{42, 52}, {147, 57}, {92, 127}, {152, 112}};
    EXPECT_EQ(r->gangs.size(), 4u);
    for (std::size_t i = 0; i < r->gangs.size() && i < 4; ++i) {
        EXPECT_EQ(r->gangs[i].hq_col, hq[i][0]);
        EXPECT_EQ(r->gangs[i].hq_row, hq[i][1]);
    }
    EXPECT_EQ(r->layout_rng_state, 1092043575u);
    EXPECT_EQ(r->rail_col, 6);
    EXPECT_EQ(r->station_row, 9);
    std::vector<std::array<int, 4>> rows;
    for (const auto& c : r->grid.cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        rows.push_back({c.fine_col / 5, c.fine_row / 5,
                        5 * (c.fine_col % 5) + c.fine_row % 5, c.biz_kind});
    }
    std::sort(rows.begin(), rows.end());
    std::uint32_t fingerprint = 2166136261u;
    for (const auto& row : rows)
        for (int v : row) fingerprint = (fingerprint ^ static_cast<unsigned>(v)) * 16777619u;
    EXPECT_EQ(rows.size(), 1649u);
    EXPECT_EQ(fingerprint, 0xb15e00c2u);
    EXPECT(rig.world.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                    std::move(r->entities), r->victory, nullptr, &r->civic_door,
                                    &r->fbi_zeal, &r->fbi_pool, &r->press_orgs,
                                    std::move(r->name_grids), &boot));
    EXPECT(!rig.world.imported_play());
    EXPECT_EQ(rig.world.debug_last_patrol_budget(), 33);
    EXPECT_EQ(rig.world.debug_rng_state(), 3646088718ull);   // draw 1,256,675
    EXPECT(rig.session->generate_scene(p.seed, 1, 1, ""));
    EXPECT(!rig.world.imported_play());
    EXPECT_EQ(rig.world.debug_rng_state(), 3646088718ull);

}

std::optional<goc::core::CityGenResult> sr_city(std::uint32_t seed, bool pre_v254) {
    SrGen& f = sr_gen();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.generator_pre_v254 = pre_v254;
    return goc::core::generate_city(p, f.tables, &f.app, &*f.names, f.ver_pool, f.hor_pool,
                                    nullptr);
}

// Blocks whose inner 3x3 are all type 6 (the warehouse estates), and how many of their
// cells carry def(6, 0) = cat_base[6] + 0 (245).
void sr_count_warehouses(const goc::core::CityGrid& g, int& blocks, int& cells, int& def60) {
    blocks = cells = def60 = 0;
    const int W = static_cast<int>(g.width()), H = static_cast<int>(g.height());
    const int tpl = static_cast<int>(sr_gen().app.cat_base[6]);
    for (int by = 0; by < H; ++by)
        for (int bx = 0; bx < W; ++bx) {
            bool all6 = true;
            for (int sy = 1; sy <= 3 && all6; ++sy)
                for (int sx = 1; sx <= 3 && all6; ++sx) {
                    const Cell* c = g.at(static_cast<std::uint32_t>(5 * bx + sx),
                                         static_cast<std::uint32_t>(5 * by + sy));
                    all6 = c && c->type == 6;
                }
            if (!all6) continue;
            ++blocks;
            for (int sy = 1; sy <= 3; ++sy)
                for (int sx = 1; sx <= 3; ++sx) {
                    const Cell* c = g.at(static_cast<std::uint32_t>(5 * bx + sx),
                                         static_cast<std::uint32_t>(5 * by + sy));
                    ++cells;
                    def60 += static_cast<int>(c->word_0c) == tpl;
                }
        }
}

}  // namespace

// 0x545A40 case 10 / 0x54D3E0: each of the nine type-6 cells runs its vt+4 0x52C820 - the
// look 0x726C40(look, 6, 0, 2, 2, 0) = def(6, 0) and NP[city+0x9C8] += 64 - then the block's
// NP -= 512: the builders leave +64 a block on the warehouse row (it was -512 a block, with
// the churn port's shed / yard looks).
GOC_TEST(simrest_citygen_type6_vt4_52C820_def60_and_np) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    int checked = 0;
    for (std::uint32_t seed = 1; seed <= 12 && checked < 2; ++seed) {
        auto r = sr_city(seed, false);
        if (!r || r->warehouse_blocks_built == 0) continue;
        int blocks = 0, cells = 0, def60 = 0;
        sr_count_warehouses(r->grid, blocks, cells, def60);
        std::printf("  seed %u: built %d, np %d; standing %d blocks, %d / %d def(6,0)\n", seed,
                    r->warehouse_blocks_built, r->warehouse_np_built, blocks, def60, cells);
        EXPECT_EQ(r->warehouse_np_built, 64 * r->warehouse_blocks_built);
        EXPECT(blocks > 0);
        EXPECT_EQ(def60, cells);
        ++checked;
    }
    EXPECT(checked > 0);
}

// GOCS v254 placeholder (a migration, not retail): a pre-v254 "New City" save regenerates
// its warehouse blocks with the old stand-in (shed / yard looks, NP -512 a block).
GOC_TEST(simrest_citygen_pre_v254_keeps_the_old_warehouse_blocks) {
    goc::core::SaveGenIdentity gi;
    gi.version = 253;
    EXPECT(goc::core::regen_pre_v254(gi));
    gi.version = 254;
    EXPECT(!goc::core::regen_pre_v254(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v254(gi));
    if (!sr_gen().ok) return;
    int checked = 0;
    for (std::uint32_t seed = 1; seed <= 12 && checked < 1; ++seed) {
        auto r = sr_city(seed, true);
        if (!r || r->warehouse_blocks_built == 0) continue;
        int blocks = 0, cells = 0, def60 = 0;
        sr_count_warehouses(r->grid, blocks, cells, def60);
        std::printf("  seed %u (pre-v254): built %d, np %d; %d / %d def(6,0)\n", seed,
                    r->warehouse_blocks_built, r->warehouse_np_built, def60, cells);
        EXPECT_EQ(r->warehouse_np_built, -512 * r->warehouse_blocks_built);
        EXPECT(def60 < cells);
        ++checked;
    }
    EXPECT(checked > 0);
}

// ---- Round 2 ----------------------------------------------

namespace {

// Pushes a held abduction of `captive` by the human's `captor` and kills him (0x4A7D90).
bool sr_kill_captive(World& w, std::size_t captor, std::size_t captive, int human) {
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(captor + 1);
    ab.captive_index1 = static_cast<std::uint32_t>(captive + 1);
    ab.held = true;
    w.orders().abductions_mutable().push_back(ab);
    return w.set_prisoner_action(w.orders().abductions().size() - 1, goc::core::kPrisonerKill,
                                 static_cast<std::size_t>(human));
}

bool sr_is_tab(const World& w, int g, std::size_t i) {
    const std::vector<std::size_t> t = goc::core::command_tabs(w, g, SIZE_MAX);
    return std::find(t.begin(), t.end(), i) != t.end();
}

}  // namespace

// (GZ1): the prisoner kill unlinks with 0x6D80A0, whose lieutenant walk
// calls vt+0x15C = 0x48DC70 (class-31 vtable 0x77E848); its inverted +0x1E0 test (@0x48DCD3
// `jnz`) returns found for any man not on the first lieutenant's +0x1E0, so the walk ends at
// the first +0xFC lieutenant. A captive of the first lieutenant's +0x1A0 is unlisted; one of
// the second lieutenant's stays listed, and so does the second lieutenant himself (a dead
// page tab until the rollover purge 0x6DF710); the first lieutenant is taken off (0x406EC4).
GOC_TEST(simrest_captive_kill_6D80A0_stops_at_the_first_lieutenant) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    auto& all = sr_store(*w).all_mutable();
    int g = -1;
    std::vector<std::size_t> tabs;
    for (int k = 0; k < 4 && g < 0; ++k) {
        if (k == human) continue;
        tabs = goc::core::command_tabs(*w, k, SIZE_MAX);
        if (tabs.size() >= 2) g = k;
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::size_t l1 = tabs[0], l2 = tabs[1];
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != g || e.raw_tag != 29 ||
            e.crew_leader_index1 != 0 || e.head_index1 != 0)
            continue;
        if (a == SIZE_MAX) a = i;
        else if (b == SIZE_MAX) b = i;
    }
    const std::size_t captor = sr_member(*w, human, 28);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX && captor != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX || captor == SIZE_MAX) return;
    all[a].crew_leader_index1 = static_cast<std::uint32_t>(l1 + 1);   // the first's +0x1A0
    all[b].crew_leader_index1 = static_cast<std::uint32_t>(l2 + 1);   // the second's +0x1A0
    std::printf("  gang %d: lieutenants #%zu, #%zu; men #%zu (first), #%zu (second)\n", g, l1, l2,
                a, b);
    EXPECT(sr_kill_captive(*w, captor, a, human));
    EXPECT(!all[a].alive);
    EXPECT(all[a].delisted);   // 0x48DC70: found on +0x1A0
    EXPECT(sr_kill_captive(*w, captor, b, human));
    EXPECT(!all[b].alive);
    EXPECT(!all[b].delisted);   // the first lieutenant answered "found" (GZ1)
    EXPECT(sr_kill_captive(*w, captor, l2, human));
    EXPECT(!all[l2].alive);
    EXPECT(!all[l2].delisted);
    EXPECT(sr_is_tab(*w, g, l2));   // still on +0xFC, a dead tab
    EXPECT(sr_kill_captive(*w, captor, l1, human));
    EXPECT(all[l1].delisted);   // the first lieutenant himself (0x406EC4)
    EXPECT(!sr_is_tab(*w, g, l1));
}

// (GL3): a class 28 / 31 convict's release re-makes him into a NEW 0xCC
// hood (the copy keeps the +0x40 id and the +0x24 life state, 0x5A18C0 @0x5A1A24) and retires the
// old record; 0x485030 jails the case's pointer (the old record) and unlinks it from +0x124,
// where it is not. Convicted at large: the copy stays on +0x124 for hire, free. Held (life
// state 3): the copy is retired too, nobody is for hire. A class-29 hood is jailed and unlinked.
GOC_TEST(simrest_conviction_at_large_leaves_the_copy_for_hire) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    auto& store = sr_store(*w);
    int g = -1;
    std::vector<std::size_t> tabs;
    for (int k = 0; k < 4 && g < 0; ++k) {
        if (k == human) continue;
        tabs = goc::core::command_tabs(*w, k, SIZE_MAX);
        if (tabs.size() >= 2) g = k;
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::size_t at_large = tabs[0], held = tabs[1];
    const std::size_t hood = sr_member(*w, g, 29);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    const std::uint32_t id = store.all()[at_large].id;
    for (const std::size_t i : {at_large, held, hood}) {
        store.all_mutable()[i].convicted = true;   // the verdict (JusticeSystem)
        store.all_mutable()[i].custody = i == held;
    }
    const std::size_t n0 = store.size();
    w->release_convicts({static_cast<std::uint32_t>(at_large + 1),
                         static_cast<std::uint32_t>(held + 1),
                         static_cast<std::uint32_t>(hood + 1)});
    EXPECT_EQ(store.size(), n0 + 1);   // one copy: the man at large's
    if (store.size() != n0 + 1) return;
    const auto& all = store.all();
    const Entity& jailed = all[at_large];
    const Entity& copy = all[n0];
    const auto& res = w->reserve_list();
    const auto on_res = [&](std::size_t i) {
        return std::find(res.begin(), res.end(), static_cast<std::uint32_t>(i + 1)) != res.end();
    };
    std::printf("  jailed #%zu (raw %d type %d) copy #%zu (raw %d, on_map %d)\n", at_large,
                static_cast<int>(jailed.raw_tag), static_cast<int>(jailed.type_index), n0,
                static_cast<int>(copy.raw_tag), copy.on_map() ? 1 : 0);
    EXPECT(jailed.convicted && jailed.detached && !jailed.on_map());
    EXPECT_EQ(static_cast<int>(jailed.raw_tag), 28);
    EXPECT_EQ(static_cast<int>(jailed.type_index), 31);
    EXPECT_EQ(jailed.gang, -1);
    EXPECT(!on_res(at_large));
    EXPECT(on_res(n0));   // the copy, for hire
    EXPECT_EQ(static_cast<int>(copy.raw_tag), 29);
    EXPECT_EQ(copy.gang, -1);
    EXPECT(!copy.convicted && !copy.custody && !copy.detached && copy.on_map());
    EXPECT_EQ(copy.id, id);   // 0x5A18C0 copies +0x40
    EXPECT(!on_res(held) && all[held].convicted && !all[held].detached);
    EXPECT(!on_res(hood) && all[hood].convicted);
}

// A man copied while the city plays (the convict above; the record a promoted constable leaves on a
// lawyer's payroll) is a runtime record. As one of the city's own he broke every save written after him.
GOC_TEST(simrest_a_save_with_a_copied_man_opens) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool police : {false, true}) {
        auto w = sr_scene1();
        auto fresh = sr_scene1();
        EXPECT(w && fresh);
        if (!w || !fresh) return;
        auto& store = sr_store(*w);
        const std::size_t n0 = store.size();
        if (police) {
            const auto& all = store.all();
            std::size_t cop = 0;
            while (cop < n0 && !(all[cop].kind == EntityKind::Person && all[cop].alive && all[cop].raw_tag == 17 &&
                                 !all[cop].detached && all[cop].squad_index1 == 0 &&
                                 !w->police_squads().find(static_cast<std::uint32_t>(cop + 1)))) ++cop;
            const std::size_t lawyer = sr_member(*w, 1, 29);
            EXPECT(cop < n0 && lawyer != SIZE_MAX);
            if (cop >= n0 || lawyer == SIZE_MAX) return;
            store.all_mutable()[lawyer].payroll.push_back({static_cast<std::uint32_t>(cop + 1), 50, false});
            EXPECT(goc::core::promote_to_squad_head(store, w->police_squads(), cop, goc::core::SquadList::Guard));
        } else {
            int g = -1;
            std::vector<std::size_t> tabs;
            for (int k = 0; k < 4 && g < 0; ++k) {
                if (k == sr_human(*w)) continue;
                tabs = goc::core::command_tabs(*w, k, SIZE_MAX);
                if (!tabs.empty()) g = k;
            }
            EXPECT(g >= 0);
            if (g < 0) return;
            store.all_mutable()[tabs[0]].convicted = true;
            w->release_convicts({static_cast<std::uint32_t>(tabs[0] + 1)});
        }
        EXPECT_EQ(store.size(), n0 + 1);
        const std::string path = goctest::temp_fixture(police ? "goc_copied_cop" : "goc_copied_convict");
        EXPECT(goc::core::save_world_state(*w, "Scene1", path));
        EXPECT(goc::core::load_world_state(*fresh, "Scene1", path));
        EXPECT_EQ(fresh->entities().size(), n0 + 1);
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
}

// (GW10): the gang weekly's +0x1BC arm (0x6CFB30: an unposted
// class-28 man) re-makes him a 0xCC hood with no vt+0x158, so the man on his +0x114 keeps +0xBC
// on the retired record (vt+8 0x4E05D0: life state 3, not freed) and is not freed to the pool.
GOC_TEST(simrest_unposted_1BC_head_leaves_his_crew_on_the_retired_record) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    auto& store = sr_store(*w);
    int g = -1;
    std::size_t h = SIZE_MAX, m = SIZE_MAX;
    for (int k = 0; k < 4 && g < 0; ++k) {
        if (k == human) continue;
        h = sr_member(*w, k, 29);
        m = h == SIZE_MAX ? SIZE_MAX : sr_member(*w, k, 29, h);
        if (h != SIZE_MAX && m != SIZE_MAX) g = k;
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    {
        auto& all = store.all_mutable();
        Entity& hd = all[h];   // an unposted class-28 man with no team: the +0x1BC arm
        hd.raw_tag = 28;
        hd.type_index = 28;
        hd.crew_leader_index1 = 0;
        hd.head_index1 = 0;
        hd.squad = {static_cast<std::uint32_t>(m + 1)};
        all[m].head_index1 = static_cast<std::uint32_t>(h + 1);   // his +0x114 man (+0xBC)
        all[m].squad_leader1 = static_cast<std::uint32_t>(h + 1);
    }
    const std::size_t n0 = store.size();
    w->debug_run_week_planners();
    const auto& all = store.all();
    std::size_t r = SIZE_MAX;
    for (std::size_t i = n0; i < all.size(); ++i)
        if (all[i].detached && all[i].kind == EntityKind::Person && all[i].id == all[h].id) r = i;
    std::printf("  head #%zu (raw %d) man #%zu: head link %u, retired record #%zu\n", h,
                static_cast<int>(all[h].raw_tag), m, static_cast<unsigned>(all[m].head_index1),
                r);
    EXPECT(r != SIZE_MAX);
    if (r == SIZE_MAX) return;
    std::printf("  head now raw %d type %d crew %u squad %zu; record squad %zu (raw %d) man sl %u\n",
                static_cast<int>(all[h].raw_tag), static_cast<int>(all[h].type_index),
                static_cast<unsigned>(all[h].crew_leader_index1), all[h].squad.size(),
                all[r].squad.size(), static_cast<int>(all[r].raw_tag),
                static_cast<unsigned>(all[m].squad_leader1));
    // The record is the head as he was (class 28, his +0x40 id), retired: no employer (+0x74 := 0),
    // off the world. What the same AI turn then does with the copy and the man (the muster takes
    // a man with no crew link from the recode's link-derived pool) is not this arm's.
    EXPECT_EQ(static_cast<int>(all[r].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[r].type_index), 28);
    EXPECT_EQ(all[r].gang, -1);
    EXPECT(all[r].detached && !all[r].on_map());
    EXPECT(all[m].head_index1 != h + 1);   // no longer the copy's
}

// (0x5AB150): the person page's map pick is the row table built from the
// page's own list (0x5B1D70 case 0x16: Kill's list +13236 with its plane +12488): a listed man
// standing on a lit cell is picked whether or not he passes stage_person_ok, and an unlisted
// man is never picked, stage_person_ok or not. Ported (game::page_row_person).
GOC_TEST(simrest_person_map_5AB150_takes_the_page_list_not_stage_person_ok) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    const CityGrid& g = *w->grid();
    const auto& all = w->entities().all();
    // A cell whose footprint (0x528C00) is its own cell only: not types 3 / 5..10.
    const auto own_only = [&](const Entity& e) {
        const Cell* c = g.at(e.fine_col, e.fine_row);
        return c && (c->type <= 2 || c->type == 4 || c->type > 10);
    };
    std::size_t civ = SIZE_MAX, cop = SIZE_MAX;
    int people = 0, pass = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        ++people;
        const bool ok = goc::game::stage_person_ok(e, human);
        if (ok) ++pass;
        if (civ == SIZE_MAX && !ok && e.gang != human && own_only(e)) civ = i;
    }
    for (std::size_t i = 0; i < all.size() && civ != SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || !goc::game::stage_person_ok(e, human))
            continue;
        if (e.fine_col / 5 == all[civ].fine_col / 5 && e.fine_row / 5 == all[civ].fine_row / 5)
            continue;
        cop = i;
        break;
    }
    std::printf("  on-map people %d, stage_person_ok %d; civ #%zu, listed-out #%zu\n", people,
                pass, civ, cop);
    EXPECT(civ != SIZE_MAX && cop != SIZE_MAX);
    if (civ == SIZE_MAX || cop == SIZE_MAX) return;
    goc::game::SetupSites s;
    s.kill.reset(static_cast<int>(g.fine_width()), static_cast<int>(g.fine_height()));
    s.kill.set(all[civ].fine_col, all[civ].fine_row);
    s.kill.set(all[cop].fine_col, all[cop].fine_row);
    s.kill_men = {civ};
    EXPECT(goc::game::page_row_person(s, 0x1A, g, all, all[civ].fine_col, all[civ].fine_row) ==
           civ);
    EXPECT(goc::game::page_row_person(s, 0x1A, g, all, all[cop].fine_col, all[cop].fine_row) ==
           SIZE_MAX);
}

// ---- Round 3 (the GW10 residual) -------------------

// 0x6D80A0's lieutenant arm is `a2 == *node` -> 0x406EC4 (a bare
// CList remove) with no vt+0x158, and the kill's vt+8 (0x49C150) empties no list, so a killed
// FIRST lieutenant's team stays on his retired record, on no list: no rollover walk (0x48E140,
// 0x6DF710) reaches him. A later lieutenant, which the walk does not reach (GZ1), stays listed
// and dead, and the rollover purge releases his team (release_dead_heads).
GOC_TEST(simrest_first_lt_kill_6D80A0_leaves_his_team_on_the_retired_record) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    auto& all = sr_store(*w).all_mutable();
    int g = -1;
    std::vector<std::size_t> tabs;
    for (int k = 0; k < 4 && g < 0; ++k) {
        if (k == human) continue;
        tabs = goc::core::command_tabs(*w, k, SIZE_MAX);
        if (tabs.size() >= 2) g = k;
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::size_t l1 = tabs[0], l2 = tabs[1];
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != g || e.raw_tag != 29 ||
            e.crew_leader_index1 != 0 || e.head_index1 != 0)
            continue;
        if (a == SIZE_MAX) a = i;
        else if (b == SIZE_MAX) b = i;
    }
    const std::size_t captor = sr_member(*w, human, 28);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX && captor != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX || captor == SIZE_MAX) return;
    all[a].crew_leader_index1 = static_cast<std::uint32_t>(l1 + 1);   // the first's +0x1A0
    all[b].crew_leader_index1 = static_cast<std::uint32_t>(l2 + 1);   // the second's +0x1A0
    EXPECT(goc::core::on_gang_lists(all[a], g, all));
    // The second lieutenant first: the walk answers at the first (GZ1), he stays listed.
    EXPECT(sr_kill_captive(*w, captor, l2, human));
    EXPECT(!all[l2].delisted && !all[l2].detached);
    EXPECT(sr_kill_captive(*w, captor, l1, human));
    EXPECT(all[l1].delisted && all[l1].detached);   // off +0xFC, the retired record
    // His man is still employed (+0x74) but on no list the command walks.
    EXPECT(goc::core::on_gang_lists(all[a], g));
    EXPECT(!goc::core::on_gang_lists(all[a], g, all));
    {
        const std::vector<std::size_t> seq = w->gang_list_sequence(g);
        EXPECT(std::find(seq.begin(), seq.end(), a) == seq.end());
        const std::vector<std::size_t> units = w->debug_ai_field_units(static_cast<std::size_t>(g));
        EXPECT(std::find(units.begin(), units.end(), a) == units.end());
    }
    w->debug_run_weekly_crew_morale();   // the rollover's dead arm and purge (release_dead_heads)
    std::printf("  gang %d: lieutenants #%zu (first) #%zu; man #%zu crew %u, man #%zu crew %u\n", g,
                l1, l2, a, static_cast<unsigned>(all[a].crew_leader_index1), b,
                static_cast<unsigned>(all[b].crew_leader_index1));
    EXPECT_EQ(all[a].crew_leader_index1, static_cast<std::uint32_t>(l1 + 1));   // not released
    EXPECT(!goc::core::on_gang_lists(all[a], g, all));
    EXPECT_EQ(all[b].crew_leader_index1, 0u);   // the purge released the listed one's team
    EXPECT(goc::core::on_gang_lists(all[b], g, all));
}

// GW10 residual: the planner's pool is 0x6D4690's walk of +0x13C, which never reaches a
// man whose +0x114 owner is the retired record of the +0x1BC re-make (0x6CFB30).
// After the arm the stranded man is neither on the gang's lists nor a field unit, and the same
// turn's muster does not take him (his crew link stays 0, his head link the retired record).
GOC_TEST(simrest_gw10_stranded_man_is_not_in_the_planner_pool) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    auto& store = sr_store(*w);
    int g = -1;
    std::size_t h = SIZE_MAX, m = SIZE_MAX;
    for (int k = 0; k < 4 && g < 0; ++k) {
        if (k == human) continue;
        h = sr_member(*w, k, 29);
        m = h == SIZE_MAX ? SIZE_MAX : sr_member(*w, k, 29, h);
        if (h != SIZE_MAX && m != SIZE_MAX) g = k;
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    {
        auto& all = store.all_mutable();
        Entity& hd = all[h];   // an unposted class-28 man with no team: the +0x1BC arm
        hd.raw_tag = 28;
        hd.type_index = 28;
        hd.crew_leader_index1 = 0;
        hd.head_index1 = 0;
        hd.squad = {static_cast<std::uint32_t>(m + 1)};
        all[m].head_index1 = static_cast<std::uint32_t>(h + 1);
        all[m].squad_leader1 = static_cast<std::uint32_t>(h + 1);
    }
    w->debug_run_week_planners();
    const auto& all = store.all();
    const std::uint32_t r1 = all[m].head_index1;
    EXPECT(r1 != 0 && r1 <= all.size() && all[r1 - 1].detached);
    if (r1 == 0 || r1 > all.size()) return;
    std::printf("  man #%zu: head link #%u (retired), crew link %u\n", m, r1 - 1,
                static_cast<unsigned>(all[m].crew_leader_index1));
    EXPECT(goc::core::on_retired_record(all[m], all));
    EXPECT(!goc::core::on_gang_lists(all[m], g, all));
    EXPECT_EQ(all[m].crew_leader_index1, 0u);   // no team took him
    const std::vector<std::size_t> units = w->debug_ai_field_units(static_cast<std::size_t>(g));
    EXPECT(std::find(units.begin(), units.end(), m) == units.end());

    const auto file = goctest::temp_fixture("r7_stranded_man");
    EXPECT(goc::core::save_world_state(*w, "Scene1", file));
    auto loaded = sr_scene1();
    EXPECT(loaded != nullptr);
    if (loaded) {
        EXPECT(goc::core::load_world_state(*loaded, "Scene1", file));
        const auto& after = loaded->entities().all();
        EXPECT_EQ(after[m].head_index1, r1);
        EXPECT(goc::core::on_retired_record(after[m], after));
    }
    std::error_code ec;
    fs::remove(file, ec);
}

// The three person pages' 0x5AB500 arms. Audit (page 0x18, 0x5AF567):
// the class-28 occupier of each master the human holds. Bribe Officials (page 0x19, 0x5AE070):
// the class 0x15 / 0x16 / 0x20 / 0x21 men on the occupant chain of a type-8 building of civic
// sub-kind 0 / 1 / 7, which lights. Deliver Money (page 7, 0x5AD9C7): the occupier of a church
// or orphanage (charity sub-kind 1 / 2), which lights; a soup kitchen (0) does not.
GOC_TEST(simrest_pages_7_18_19_person_lists_5AB500) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    CityGrid& grid = sr_grid(*w);
    auto& all = sr_store(*w).all_mutable();
    int rival = -1;
    for (int k = 0; k < 4 && rival < 0; ++k)
        if (k != human && sr_member(*w, k, 28) != SIZE_MAX) rival = k;
    const std::size_t mine = sr_member(*w, human, 28);
    const std::size_t theirs = rival >= 0 ? sr_member(*w, rival, 28) : SIZE_MAX;
    Cell* s1 = sr_free_shop(*w);
    Cell* s2 = sr_free_shop(*w, s1);
    EXPECT(mine != SIZE_MAX && theirs != SIZE_MAX && s1 && s2);
    if (mine == SIZE_MAX || theirs == SIZE_MAX || !s1 || !s2) return;
    s1->runner_gang = static_cast<std::int8_t>(human);   // the human's front: held
    s1->runner_entity = static_cast<std::uint32_t>(mine + 1);
    s2->runner_gang = static_cast<std::int8_t>(rival);   // a rival's front: not held
    s2->runner_entity = static_cast<std::uint32_t>(theirs + 1);
    // A type-8 building of sub-kind 0 / 1 / 7 and the officials standing in it.
    Cell* civic = nullptr;
    Cell* church = nullptr;
    Cell* kitchen = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!civic && c.type == 8 && (c.civic_kind == 0 || c.civic_kind == 1 || c.civic_kind == 7))
            civic = &c;
        const int sub = c.type == 7 ? grid.charity_subkind(c.fine_col, c.fine_row) : -1;
        if (!church && (sub == 1 || sub == 2)) church = &c;
        if (!kitchen && sub == 0) kitchen = &c;
    }
    EXPECT(civic && church && kitchen);
    if (!civic || !church || !kitchen) return;
    std::size_t judge = SIZE_MAX, cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        if (judge == SIZE_MAX && (e.raw_tag == 0x15 || e.raw_tag == 0x16 || e.raw_tag == 0x20 ||
                                  e.raw_tag == 0x21))
            judge = i;
        if (cop == SIZE_MAX && e.raw_tag == 17) cop = i;
    }
    EXPECT(judge != SIZE_MAX && cop != SIZE_MAX);
    if (judge == SIZE_MAX || cop == SIZE_MAX) return;
    for (const std::size_t i : {judge, cop}) {
        all[i].fine_col = civic->fine_col;
        all[i].fine_row = civic->fine_row;
    }
    church->runner_gang = static_cast<std::int8_t>(rival);   // its occupier (cell+0x2C)
    church->runner_entity = static_cast<std::uint32_t>(theirs + 1);
    const goc::game::SetupSites s = goc::game::build_setup_sites(grid, all, human);
    const auto has = [](const std::vector<std::size_t>* v, std::size_t i) {
        return v && std::find(v->begin(), v->end(), i) != v->end();
    };
    const auto* audit = goc::game::page_person_list(s, 0x18);
    const auto* officials = goc::game::page_person_list(s, 0x19);
    const auto* deliver = goc::game::page_person_list(s, 0x07);
    std::printf("  audit %zu, officials %zu, deliver %zu\n", audit ? audit->size() : 0,
                officials ? officials->size() : 0, deliver ? deliver->size() : 0);
    EXPECT(has(audit, mine));
    EXPECT(!has(audit, theirs));
    for (const std::size_t i : *audit) EXPECT_EQ(static_cast<int>(all[i].raw_tag), 28);
    EXPECT(has(officials, judge));
    EXPECT(!has(officials, cop));
    EXPECT(goc::game::page_person_plane(s, 0x19)->test(civic->fine_col, civic->fine_row));
    EXPECT(has(deliver, theirs));
    EXPECT(goc::game::page_person_plane(s, 0x07)->test(church->fine_col, church->fine_row));
    EXPECT(!goc::game::page_person_plane(s, 0x07)->test(kitchen->fine_col, kitchen->fine_row));
    EXPECT(goc::game::page_person_plane(s, 0x18)->test(s1->fine_col, s1->fine_row));
    EXPECT(goc::game::page_person_list(s, 0x11) == nullptr);
}

// ---- Round 4 (CITYGEN-PREMIUM-0x54E450, the retired-record UI walks) ----------------------------

namespace {

std::optional<goc::core::CityGenResult> sr_city258(std::uint32_t seed, bool pre_v258) {
    SrGen& f = sr_gen();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.generator_pre_v258 = pre_v258;
    return goc::core::generate_city(p, f.tables, &f.app, &*f.names, f.ver_pool, f.hor_pool,
                                    nullptr);
}

const Cell& sr_slot(const goc::core::CityGenResult& r, int bx, int by, int sx, int sy) {
    return *r.grid.at(static_cast<std::uint32_t>(5 * bx + sx), static_cast<std::uint32_t>(5 * by + sy));
}

}  // namespace

// CITYGEN-PREMIUM-0x54E450: each premium corner block (0x545A40 case 16) holds case 16's centre Lot
// and 0x54E450's layout. Record 102 (the Bank, never a candidate) is always v74[0] and the start
// position rng(0xE5) & 6 is a corner, so the bank's 0x552910 line is always built: its master on an
// edge centre, its two parts on the corners either side. The fill pass leaves no slot empty, puts at
// most one soup kitchen (0x55E8B0(cell, 0)) and at most one base cell (type 12), never on a corner.
// The picks are distinct kinds of Size 1 or 3. A Size-1 master's look flag is the sort's
// stale ebx (max(1, picks)): with three or more picked kinds it is never 0, so a def whose every
// variant group has an attic list always takes the attic (count 2 + 3 levels).
GOC_TEST(simrest_citygen_premium_54E450_layout) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    const auto& app = sr_gen().app;
    int blocks = 0, kitchens = 0, bases = 0, attic_checked = 0;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        auto r = sr_city258(seed, false);
        if (!r) continue;
        for (const goc::core::CityGenPoi& q : r->pois) {
            if (q.content != 16) continue;
            ++blocks;
            const int bx = q.bx, by = q.by;
            EXPECT(sr_slot(*r, bx, by, 2, 2).type == 1);   // case 16's Lot
            int bank_masters = 0, kit = 0, base = 0, others = 0;
            std::vector<int> kinds;
            for (int sy = 1; sy <= 3; ++sy)
                for (int sx = 1; sx <= 3; ++sx) {
                    const Cell& c = sr_slot(*r, bx, by, sx, sy);
                    EXPECT(c.type == 1 || c.type == 3 || c.type == 7 || c.type == 12);
                    const bool corner = sx != 2 && sy != 2;
                    if (c.type == 7) {
                        EXPECT_EQ(static_cast<int>(c.civic_kind), 0);
                        ++kit;
                    }
                    if (c.type == 12) {
                        EXPECT(!corner);
                        ++base;
                    }
                    if (c.type != 3 || c.master_col != 0xFFFF) continue;
                    const int k = c.biz_kind;
                    EXPECT(std::find(kinds.begin(), kinds.end(), k) == kinds.end());
                    kinds.push_back(k);
                    const int sz = r->econ.records[static_cast<std::size_t>(k)].size;
                    EXPECT(sz == 1 || sz == 3);
                    if (k == 102) {
                        ++bank_masters;
                        EXPECT(!corner && !(sx == 2 && sy == 2));   // an edge centre
                        // its parts: the corners either side along the ring
                        const int ax = sy == 2 ? sx : 1, ay = sy == 2 ? 1 : sy;
                        const int bx2 = sy == 2 ? sx : 3, by2 = sy == 2 ? 3 : sy;
                        for (const auto& pp : {std::pair<int, int>{ax, ay}, {bx2, by2}}) {
                            const Cell& part = sr_slot(*r, bx, by, pp.first, pp.second);
                            EXPECT(part.type == 3);
                            EXPECT_EQ(static_cast<int>(part.master_col), 5 * bx + sx);
                            EXPECT_EQ(static_cast<int>(part.master_row), 5 * by + sy);
                        }
                    } else {
                        ++others;
                    }
                }
            EXPECT_EQ(bank_masters, 1);
            EXPECT(kit <= 1);
            EXPECT(base <= 1);
            kitchens += kit;
            bases += base;
            if (others < 3) continue;
            for (int sy = 1; sy <= 3; ++sy)
                for (int sx = 1; sx <= 3; ++sx) {
                    const Cell& c = sr_slot(*r, bx, by, sx, sy);
                    if (c.type != 3 || c.master_col != 0xFFFF) continue;
                    const int k = c.biz_kind;
                    if (r->econ.records[static_cast<std::size_t>(k)].size != 1) continue;
                    const std::size_t tpl =
                        static_cast<std::size_t>(app.cat_base[3]) + static_cast<std::size_t>(k);
                    if (tpl >= app.defs.size() || app.defs[tpl].variants.empty()) continue;
                    bool all_attic = true;
                    for (const std::uint8_t g : app.defs[tpl].variants)
                        all_attic = all_attic && g < app.groups.size() && !app.groups[g].t1.empty();
                    if (!all_attic) continue;
                    EXPECT_EQ(c.levels.size(), static_cast<std::size_t>(5));
                    ++attic_checked;
                }
        }
    }
    std::printf("  %d premium blocks: %d soup kitchens, %d base cells; %d attic masters checked\n",
                blocks, kitchens, bases, attic_checked);
    EXPECT(blocks > 0);
    EXPECT(kitchens > 0);
}

// GOCS v258 placeholder (a migration, not retail): a pre-v258 "New City" save regenerates its
// premium blocks with the old stand-in (one business, six type-6 yard cells).
GOC_TEST(simrest_citygen_pre_v258_keeps_the_old_premium_blocks) {
    goc::core::SaveGenIdentity gi;
    gi.version = 257;
    EXPECT(goc::core::regen_pre_v258(gi));
    gi.version = 258;
    EXPECT(!goc::core::regen_pre_v258(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v258(gi));
    if (!sr_gen().ok) return;
    auto r = sr_city258(1, true);
    EXPECT(r.has_value());
    if (!r) return;
    int blocks = 0;
    for (const goc::core::CityGenPoi& q : r->pois) {
        if (q.content != 16) continue;
        ++blocks;
        int type6 = 0;
        for (int sy = 1; sy <= 3; ++sy)
            for (int sx = 1; sx <= 3; ++sx) type6 += sr_slot(*r, q.bx, q.by, sx, sy).type == 6;
        EXPECT_EQ(type6, 7);
    }
    EXPECT(blocks > 0);
}

// The retired-record UI walks (lane simrest round 4): retail's HOODS page walks the pool +0x13C and
// the Clipboard's colour list (0x501C80) walks the command's lists, so a man whose list hangs off a
// retired record (here a +0x114 man whose head is the retired record, GW10) is on neither;
// the recode's link-derived lists drop him through core::on_retired_record.
GOC_TEST(simrest_retired_record_man_is_off_the_hoods_page_and_the_clipboard) {
    rev3::BookRig rig{"simrest_retired"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    World& w = rig.world;
    const int h = rig.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    auto& all = sr_store(w).all_mutable();
    const std::vector<std::size_t> pool = goc::game::ui::book::pool_hoods(w);
    EXPECT(pool.size() >= 2);
    if (pool.size() < 2) return;
    const std::size_t m = pool[0], rec = pool[1];
    all[m].identity_known_mask |= static_cast<std::uint8_t>(1u << h);
    const int list = 13 + w.gangs()[static_cast<std::size_t>(h)].colour_index;
    const auto listed = [&](std::size_t i) {
        for (const auto& r : goc::game::ui::book::clipboard_people(rig.bx(), list))
            if (r.ent == i) return true;
        return false;
    };
    EXPECT(listed(m));
    all[rec].detached = true;   // the retired record
    all[m].head_index1 = static_cast<std::uint32_t>(rec + 1);
    EXPECT(goc::core::on_retired_record(all[m], all));
    const std::vector<std::size_t> after = goc::game::ui::book::pool_hoods(w);
    EXPECT(std::find(after.begin(), after.end(), m) == after.end());
    EXPECT(!listed(m));
    EXPECT(!listed(rec));
}

// (a): the lawyer's Bribe Officials card (job card page 0x19) filters the
// Clipboard by its 0x5AB500 list (0x50B9A0): the class 0x15 / 0x16 / 0x20 / 0x21 persons standing in
// a City Hall / Courthouse / police HQ (civic kinds 0 / 1 / 7). The mayor and the chief (SetPos'd
// on City Hall and the HQ by their builders 0x4C2FD0 / 0x56D040) stay; the F.B.I. head (his post
// is the F.B.I. HQ, kind 3) and the constables / investigators (0x11 / 0x12) go; every person row
// that stays is on the page list.
GOC_TEST(simrest_bribe_officials_card_filters_the_clipboard_by_page_19) {
    rev3::BookRig rig{"simrest_officials"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    namespace bk = goc::game::ui::book;
    auto& st = rig.st;
    st.left_mode = goc::game::ui::BookLeft::Lawyer;
    st.law_orders = true;
    st.law_order = 0;
    st.order_pending = -1;
    const auto filtered = [&](int list) {
        std::vector<bk::ClipRow> rows = bk::clipboard_people(rig.bx(), list);
        const std::size_t before = rows.size();
        bk::clipboard_page_filter(rig.bx(), rows);
        std::printf("  list %d: %zu -> %zu rows\n", list, before, rows.size());
        return rows;
    };
    const auto has_official = [](const std::vector<bk::ClipRow>& v, int o) {
        for (const auto& r : v)
            if (r.ent == SIZE_MAX && r.official == o) return true;
        return false;
    };
    rig.st.strip_cover.refresh(rig.world);
    const std::vector<std::size_t>* list19 =
        goc::game::page_person_list(rig.st.strip_cover.sites, 0x19);
    EXPECT(list19 != nullptr);
    if (!list19) return;
    const auto mayor = filtered(0);
    const auto chief = filtered(1);
    const auto fbi = filtered(2);
    const auto police = filtered(7);
    EXPECT(has_official(chief, bk::kClipOfficialChief));
    EXPECT(has_official(police, bk::kClipOfficialChief));
    EXPECT(!has_official(fbi, bk::kClipOfficialFbiHead));
    if (rig.world.politics().mayor_org && !rig.world.politics().mayor_person_index1) EXPECT(has_official(mayor, bk::kClipOfficialMayor));
    for (const int l : {0, 3, 5, 7, 9, 10})
        for (const auto& r : filtered(l)) {
            if (r.ent == SIZE_MAX) continue;
            EXPECT(std::find(list19->begin(), list19->end(), r.ent) != list19->end());
            const int t = rig.world.entities().all()[r.ent].raw_tag;
            EXPECT(t != 17 && t != 18);
        }
}

// (b), the read: the occupier retail gives a church at generation is its
// class-24 keeper (0x654C50: four 0x8C records on the city+9350 church records, SetPos and the
// cell's vt+0xAC); 0x55E8B0 gives sub-kinds 1 / 2 none. So Deliver Money's page list (0x5AB500 page
// 7) holds Scene1's four church keepers, each anchored on a church cell, and no orphanage person.
GOC_TEST(simrest_deliver_money_page_lists_the_church_keepers) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    CityGrid& grid = sr_grid(*w);
    const auto& all = w->entities().all();
    const goc::game::SetupSites s = goc::game::build_setup_sites(grid, all, human);
    const auto* deliver = goc::game::page_person_list(s, 0x07);
    EXPECT(deliver != nullptr);
    if (!deliver) return;
    int keepers = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (!World::is_class24_record(all[i])) continue;
        const Cell* c = grid.at(static_cast<std::uint32_t>(all[i].anchor_col),
                                static_cast<std::uint32_t>(all[i].anchor_row));
        if (!c || c->type != 7) continue;
        ++keepers;
        EXPECT_EQ(grid.charity_subkind(c->fine_col, c->fine_row), 1);
        EXPECT(std::find(deliver->begin(), deliver->end(), i) != deliver->end());
    }
    std::printf("  %d church keepers, page 7 list %zu\n", keepers, deliver->size());
    EXPECT_EQ(keepers, 4);
    for (const std::size_t i : *deliver) EXPECT(all[i].raw_tag == 24 || all[i].raw_tag == 28);
}

// ---- Round 5 ((b)) ------------------------------------

namespace {

std::optional<goc::core::CityGenResult> sr_city259(std::uint32_t seed, bool pre_v259) {
    SrGen& f = sr_gen();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.generator_pre_v259 = pre_v259;
    return goc::core::generate_city(p, f.tables, &f.app, &*f.names, f.ver_pool, f.hor_pool,
                                    nullptr);
}

}  // namespace

// 0x654C50 has one class-24 site, step 23's church loop (four
// new(0x8C) 0x405B14 -> 0x468AB0 at the city+9350 church records, +0x70 / +0x72 := (5x + 1,
// 5y + 2), +0x3E / +0x3F := its low bytes, SetPos there, appended to city+0x04 after step 20's
// civilians, the cell's vt+0xAC). So a generated city's class-24 records (World::is_class24_record,
// the priests of 0x4692D0, the opinion spread, the press targets, page 7) are four keepers on
// church cells, after every generated civilian in the store, and none stands on a civic building.
// A pre-v259 save's city keeps the old records (four civic anchors, the keepers as props).
GOC_TEST(simrest_gen_class24_keepers_stand_on_the_churches_654C50) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        auto r = sr_city259(seed, false);
        EXPECT(r.has_value());
        if (!r) continue;
        int keepers = 0, props24 = 0;
        std::size_t last_civ = 0, first_keeper = SIZE_MAX;
        for (std::size_t i = 0; i < r->entities.size(); ++i) {
            const Entity& e = r->entities[i];
            if (e.kind == EntityKind::Person && e.raw_tag == 16) last_civ = i;
            if (e.raw_tag == 24 && e.kind != EntityKind::Building) ++props24;
            if (!World::is_class24_record(e)) continue;
            ++keepers;
            if (first_keeper == SIZE_MAX) first_keeper = i;
            EXPECT_EQ(static_cast<int>(e.anchor_col), static_cast<int>(e.fine_col));
            EXPECT_EQ(static_cast<int>(e.anchor_row), static_cast<int>(e.fine_row));
            EXPECT_EQ(e.fine_col % 5, 1);
            EXPECT_EQ(e.fine_row % 5, 2);
            EXPECT(e.has_home);
            EXPECT_EQ(static_cast<int>(e.home_col), e.fine_col & 0xFF);
            EXPECT_EQ(static_cast<int>(e.home_row), e.fine_row & 0xFF);
            const Cell* c = r->grid.at(e.fine_col, e.fine_row);
            EXPECT(c != nullptr);
            if (!c) continue;
            EXPECT_EQ(static_cast<int>(c->type), 7);
            EXPECT_EQ(static_cast<int>(c->civic_kind), 1);   // church
            EXPECT(c->occupied);
        }
        std::printf("  seed %u: %d keepers (first at %zu, last civilian %zu), %d tag-24 props\n", seed,
                    keepers, first_keeper, last_civ, props24);
        EXPECT_EQ(keepers, 4);
        EXPECT_EQ(props24, 0);
        EXPECT(first_keeper != SIZE_MAX && first_keeper > last_civ);
        // GOCS v259 placeholder: the old generator for a pre-v259 save.
        auto o = sr_city259(seed, true);
        EXPECT(o.has_value());
        if (!o) continue;
        int civic = 0, old_props = 0;
        for (const Entity& e : o->entities) {
            if (World::is_class24_record(e)) {
                const Cell* c = o->grid.at(e.fine_col, e.fine_row);
                if (c && c->type == 8) ++civic;
            }
            if (e.raw_tag == 24 && e.kind == EntityKind::Prop) ++old_props;
        }
        EXPECT_EQ(civic, 4);
        EXPECT_EQ(old_props, 4);
        EXPECT_EQ(o->entities.size(), r->entities.size() + 4);
    }
    goc::core::SaveGenIdentity gi;
    gi.version = 258;
    EXPECT(goc::core::regen_pre_v259(gi));
    gi.version = 259;
    EXPECT(!goc::core::regen_pre_v259(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v259(gi));
}

// The bootstrap runs each keeper's vt+0xC 0x468C80 (vtable 0x77E5B8 +0xC):
// 0x5D1FB0, a man, then per gang the 0x702710-shaped pairs (an AI gang rand % 32 + 118, else by
// city+0x25BD; fear rand % 64 + 86 / 100 / 40) and +0x20 := u8(C[87] + h + (turf ? 0 : 20) - f)
// (vt+0x78 = 0x468E30, C[87] = RELIGIOUS_LEADER_SQUEAL_BASE 200); then step 23 puts him back on
// his church cell with home := its low bytes. The opinion spread (0x4692D0) and page 7 read him.
GOC_TEST(simrest_gen_keeper_init_468C80_rolls_the_pairs) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    auto r = sr_city259(2, false);
    EXPECT(r.has_value());
    if (!r) return;
    const int level = r->victory.opponents_ai;
    World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    if (!w.grid()) return;
    const auto& all = w.entities().all();
    int keepers = 0, bad = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!World::is_class24_record(e)) continue;
        ++keepers;
        EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(e.anchor_col));
        EXPECT_EQ(static_cast<int>(e.fine_row), static_cast<int>(e.anchor_row));
        EXPECT(e.has_home && e.home_col == (e.anchor_col & 0xFF) && e.home_row == (e.anchor_row & 0xFF));
        EXPECT_EQ(static_cast<int>(e.gender), 1);
        for (std::size_t g = 0; g < 4; ++g) {
            const bool ai = g < w.gangs().size() && !w.gangs()[g].human;
            const int h = e.attitude_hostility[g], f = e.attitude_fear[g];
            int hlo = 118, hhi = 149, flo = 86;
            if (!ai) {
                switch (level) {
                    case 0: hlo = 70; hhi = 101; flo = 100; break;
                    case 1: case 3: hlo = 120; hhi = 151; break;
                    case 2: hlo = 180; hhi = 211; flo = 40; break;   // (r % 32 - 76) as a byte
                    default: break;
                }
            }
            if (h < hlo || h > hhi || f < flo || f > flo + 63) ++bad;
            const int c = e.attitude_crime[g];
            if (c != ((200 + h - f) & 0xFF) && c != ((220 + h - f) & 0xFF)) ++bad;
        }
    }
    std::printf("  %d keepers initialised (AI level %d), %d out of rule\n", keepers, level, bad);
    EXPECT_EQ(keepers, 4);
    EXPECT_EQ(bad, 0);
}

// (b): Deliver Money is the person page 7 (0x5B1D70 case 7: 0x405407 over the
// 0x5AB500 list +13172 and plane +12360, +12641 / +12648 := 1, 0x40340E; 0x5B8DC0 case 7 packs the
// picked person into +0x18 and his Pos into +0x10 / +0x12). So the card stages a person through the
// 0x5AB150 row table over page 7's list (a church keeper, on his own cell), its Clipboard keeps only
// the page list's rows (0x50B9A0), and Clipboard lists 18 / 19 are 0x503120's: every class-24
// record of city+0x04, in list order.
GOC_TEST(simrest_deliver_money_card_picks_a_church_keeper) {
    rev3::BookRig rig{"simrest_deliver"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    namespace bk = goc::game::ui::book;
    using goc::core::OrderKind;
    EXPECT(goc::game::stage_target_class(OrderKind::DeliverMoney) ==
           goc::game::StageTargetClass::Person);
    World& w = rig.world;
    const auto& all = w.entities().all();
    rig.st.strip_cover.refresh(w);
    const goc::game::SetupSites& s = rig.st.strip_cover.sites;
    const int k = static_cast<int>(OrderKind::DeliverMoney);
    EXPECT(goc::game::target_page_list(s, k) == goc::game::page_person_list(s, 0x07));
    EXPECT(goc::game::target_page_plane(s, k) == goc::game::page_person_plane(s, 0x07));
    std::vector<std::size_t> keepers;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Building && all[i].raw_tag == 24) keepers.push_back(i);
    EXPECT_EQ(keepers.size(), std::size_t{4});
    int picked = 0;
    for (const std::size_t i : keepers) {
        const goc::game::PageRow row = goc::game::page_row_entry(
            s, k, *w.grid(), all, all[i].fine_col, all[i].fine_row,
            w.economy() ? &w.economy()->state() : nullptr);
        if (row.ent == i) ++picked;
    }
    std::printf("  %zu keepers, %d picked on their own cells\n", keepers.size(), picked);
    EXPECT_EQ(picked, 4);
    // Lists 18 / 19: the class-24 records (0x503120), both the same.
    for (const int list : {18, 19}) {
        std::vector<std::size_t> got;
        for (const auto& r : bk::clipboard_people(rig.bx(), list)) got.push_back(r.ent);
        std::sort(got.begin(), got.end());
        EXPECT(got == keepers);
    }
    // The armed card filters the Clipboard by page 7's list.
    rig.st.order_pending = k;
    std::vector<bk::ClipRow> rows = bk::clipboard_people(rig.bx(), 19);
    bk::clipboard_page_filter(rig.bx(), rows);
    const std::vector<std::size_t>* page = goc::game::page_person_list(s, 0x07);
    EXPECT(page != nullptr && !rows.empty());
    for (const auto& r : rows)
        EXPECT(page && std::find(page->begin(), page->end(), r.ent) != page->end());
    rig.st.order_pending = -1;
}

// ---- Round 6 (B-KITCHEN-BUILDERS, GOCS v272 placeholder) -----------------------------------

namespace {

std::optional<goc::core::CityGenResult> sr_city272(std::uint32_t seed, bool pre_v272) {
    SrGen& f = sr_gen();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.generator_pre_v272 = pre_v272;
    return goc::core::generate_city(p, f.tables, &f.app, &*f.names, f.ver_pool, f.hor_pool,
                                    nullptr);
}

}  // namespace

// 0x54D850 (mixed blocks) and 0x54E450 (premium) are the only soup-kitchen builders: a generated
// city has no stand-in kitchen phase, so every block holds at most one kitchen (0x55E8B0(cell, 0))
// and at most one base cell (type 12, never on a corner), and a kitchen sits only in a block whose
// centre is the case-15/17/18 Lot. The pre-v272 stand-in placed 2..5 kitchens on the Lots of
// commercial blocks anywhere.
GOC_TEST(simrest_kitchen_builders_54D850_one_kitchen_per_block_no_stand_in_phase) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    int blocks_with_kitchen = 0, mixed_like = 0;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        auto r = sr_city272(seed, false);
        if (!r) continue;
        const int w = static_cast<int>(r->grid.width()), h = static_cast<int>(r->grid.height());
        for (int by = 0; by < h; ++by)
            for (int bx = 0; bx < w; ++bx) {
                int kit = 0, base = 0, biz = 0;
                for (int sy = 1; sy <= 3; ++sy)
                    for (int sx = 1; sx <= 3; ++sx) {
                        const Cell& c = sr_slot(*r, bx, by, sx, sy);
                        if (c.type == 7 && c.civic_kind == 0) ++kit;
                        if (c.type == 12) {
                            ++base;
                            EXPECT(!(sx != 2 && sy != 2));
                        }
                        if (c.type == 3) ++biz;
                    }
                EXPECT(kit <= 1);
                EXPECT(base <= 1);
                if (kit == 1) {
                    ++blocks_with_kitchen;
                    EXPECT(sr_slot(*r, bx, by, 2, 2).type == 1);
                    EXPECT(biz > 0);
                }
                if (sr_slot(*r, bx, by, 2, 2).type == 1 && biz > 0) ++mixed_like;
            }
    }
    std::printf("  %d blocks with a kitchen, %d Lot-centred business blocks\n", blocks_with_kitchen,
                mixed_like);
    EXPECT(blocks_with_kitchen > 0);
    EXPECT(mixed_like > 0);
}

// The migration: a pre-v272 "New City" save regenerates with the stand-ins.
GOC_TEST(simrest_citygen_pre_v272_keeps_the_stand_in_kitchens) {
    goc::core::SaveGenIdentity gi;
    gi.version = 271;
    EXPECT(goc::core::regen_pre_v272(gi));
    gi.version = 272;
    EXPECT(!goc::core::regen_pre_v272(gi));
    gi.version = 0;
    EXPECT(!goc::core::regen_pre_v272(gi));
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    auto a = sr_city272(2, false);
    auto b = sr_city272(2, true);
    if (!a || !b) return;
    int ka = 0, kb = 0;
    const std::uint32_t n = a->grid.fine_width() * a->grid.fine_height();
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint32_t x = i % a->grid.fine_width(), y = i / a->grid.fine_width();
        const Cell* ca = a->grid.at(x, y);
        const Cell* cb = b->grid.at(x, y);
        if (ca && ca->type == 7 && ca->civic_kind == 0) ++ka;
        if (cb && cb->type == 7 && cb->civic_kind == 0) ++kb;
    }
    std::printf("  seed 2: %d kitchens (0x54D850 / 0x54E450 fills) vs %d (stand-in)\n", ka, kb);
    EXPECT(kb >= 2);
}

// 0x556110 case 3, the Size-8 / 9 arm (@0x556B0E): kinds 0x1F / 0x43 / 0x44 run their own
// ring builders (0x4028CE / 0x407036 / 0x408A8A) and every other kind runs 0x4034DB = 0x54D850, the
// mixed block's candidate builder, which takes no kind. The stock Economics table has exactly three
// commercial rows of Size 8 / 9 (Department Store 31, Bank (Large) 67, Hotel (Large) 68), so the
// 0x54D850 arm is unreachable by data and the recode's refusal (lot_churn.cpp build_legal_order,
// `kind != 31 && kind != 67 && kind != 68`) is the whole retail behaviour for a stock table.
GOC_TEST(simrest_556110_size8_9_arm_default_0x54D850_is_unreachable_by_stock_economics) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    auto r = sr_city272(1, false);
    if (!r) { std::printf("  (skipped: no city)\n"); return; }
    const auto g1 = static_cast<std::size_t>(r->econ.group_starts[1]);
    int n = 0;
    for (std::size_t k = 0; k < g1 && k < r->econ.records.size(); ++k) {
        const int sz = r->econ.records[k].size;
        if (sz != 8 && sz != 9) continue;
        ++n;
        EXPECT(k == 31 || k == 67 || k == 68);
    }
    EXPECT(n == 3);
}

// 0x58DD20 retries without a new draw. Use a real marked-to-free
// boundary so this fails if the generator's marks disappear at install.
GOC_TEST(r7_generated_name_reservations_survive_replacement_and_reload) {
    if (!sr_gen().ok) { std::printf("  (skipped: no install)\n"); return; }
    const auto& names = *sr_gen().names;
    auto r = sr_city259(2, false);
    EXPECT(r.has_value());
    if (!r) return;
    auto w = std::make_unique<World>();
    w->set_names(&names);
    const auto marks = r->name_grids;
    EXPECT_EQ(marks.size(), names.groups().size());
    EXPECT(w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                             std::move(r->entities), r->victory, nullptr, &r->civic_door,
                             &r->fbi_zeal, &r->fbi_pool, &r->press_orgs, std::move(r->name_grids)));
    auto& roller = w->debug_names_roller();
    const auto file = goctest::temp_fixture("r7_name_grid");
    const std::string scene = "New City #2";
    EXPECT(goc::core::save_world_state(*w, scene, file));
    for (std::size_t g = 0; g < marks.size(); ++g) {
        const auto& before = marks[g].male;
        const auto& now = roller.grids()[g].male;
        const auto width = names.groups()[g].male.size();
        for (std::size_t k = 0; k + 1 < before.size(); ++k) {
            if (!before[k] || before[k + 1] || now[k + 1]) continue;
            EXPECT(now[k]);
            struct Pair final : goc::core::IRng {
                std::uint32_t x{}, y{}, calls{};
                void seed(std::uint32_t) override {}
                std::uint32_t next_u32() override { return calls++ == 0 ? x : y; }
            };
            const auto retry = [&] {
                Pair draws;
                draws.x = static_cast<std::uint32_t>(k % width);
                draws.y = static_cast<std::uint32_t>(k / width);
                std::uint8_t x{}, y{};
                EXPECT(roller.roll(static_cast<std::uint8_t>(g), false, draws, x, y));
                EXPECT_EQ(draws.calls, 2u);
                EXPECT_EQ(y * width + x, k + 1);
            };
            retry();
            EXPECT(goc::core::load_world_state(*w, scene, file));
            retry();
            // Free one bench seat. Replay the exact first replacement with
            // his original pick reserved, then repeat from that saved bitmap.
            for (auto& e : w->entities_mutable().all_mutable()) {
                if (e.alive && e.raw_tag == 21 && !e.retired_judge) {
                    e.alive = false;
                    break;
                }
            }
            EXPECT(goc::core::save_world_state(*w, scene, file));
            const auto first = w->entities().size();
            EXPECT_EQ(w->debug_run_officials_top_up(), 1);
            if (first >= w->entities().size()) return;
            const Entity pick = w->entities().all()[first];
            const auto state = w->debug_rng_state();
            EXPECT_EQ(pick.raw_tag, 21);
            EXPECT(goc::core::load_world_state(*w, scene, file));
            const auto count = names.groups()[pick.ethnic].male.size();
            const auto idx = pick.second_name * count + pick.first_name;
            auto& used = roller.grids_mutable()[pick.ethnic].male;
            EXPECT(!used[idx]);
            used[idx] = 1;
            std::size_t next = (idx + 1) % used.size();
            while (next != idx && used[next]) next = (next + 1) % used.size();
            EXPECT(next != idx);
            EXPECT(goc::core::save_world_state(*w, scene, file));
            for (int pass = 0; pass < 2; ++pass) {
                if (pass) EXPECT(goc::core::load_world_state(*w, scene, file));
                EXPECT_EQ(w->debug_run_officials_top_up(), 1);
                if (first >= w->entities().size()) return;
                const Entity& judge = w->entities().all()[first];
                EXPECT_EQ(judge.ethnic, pick.ethnic);
                EXPECT_EQ(judge.second_name * count + judge.first_name, next);
                EXPECT_EQ(w->debug_rng_state(), state);
            }
            std::error_code ec;
            fs::remove(file, ec);
            return;
        }
    }
    EXPECT(false);   // no occupied/free boundary
}

GOC_TEST(fixes_conviction_removes_hire) {
    if (!sr_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sr_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const int human = sr_human(*w);
    auto& store = sr_store(*w);
    int g = -1;
    std::vector<std::size_t> tabs;
    for (int k = 0; k < 4 && g < 0; ++k) {
        if (k == human) continue;
        tabs = goc::core::command_tabs(*w, k, SIZE_MAX);
        if (tabs.size() >= 2) g = k;
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::size_t at_large = tabs[0], held = tabs[1];
    const std::size_t hood = sr_member(*w, g, 29);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    for (const std::size_t i : {at_large, held, hood}) {
        store.all_mutable()[i].convicted = true;   // the verdict (JusticeSystem)
        store.all_mutable()[i].custody = i == held;
    }
    const std::size_t n0 = store.size();
    w->set_fix_original_bugs(true);
    w->release_convicts({static_cast<std::uint32_t>(at_large + 1),
                         static_cast<std::uint32_t>(held + 1),
                         static_cast<std::uint32_t>(hood + 1)});
    EXPECT_EQ(store.size(), n0);
    for (const auto i : {at_large, held, hood}) {
        const auto& pool = w->reserve_list();
        EXPECT(std::find(pool.begin(), pool.end(), i + 1) == pool.end());
        EXPECT(store.all()[i].convicted && !store.all()[i].on_map());
    }
}
