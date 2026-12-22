// Lane SELLBOSS: a Sell booked on a cell run by the boss, a lieutenant
// or a plain hood, watched to the week's end (Scene1 and a generated city); the Run settle's
// occupier gate (0x4CC360); and the +0xC0 readers pinned to their retail reads.
#include <algorithm>
#include <array>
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
#include "core/entity/person_class.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool sb_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> sb_scene(const char* name = "Scene1") {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

struct SbGen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

SbGen& sb_gen() {
    static SbGen f = [] {
        SbGen x;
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
        x.ok = x.names.has_value();
        return x;
    }();
    return f;
}

std::unique_ptr<World> sb_generated() {
    SbGen& f = sb_gen();
    if (!f.ok) return nullptr;
    goc::core::CityGenParams p;
    p.seed = 4244;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                      f.ver_pool, f.hor_pool, nullptr);
    if (!r) return nullptr;
    auto w = std::make_unique<World>();
    w->set_names(&*f.names);
    if (!w->load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                           std::move(r->entities), r->victory))
        return nullptr;
    return w;
}

std::unique_ptr<World> sb_world(int city) { return city == 0 ? sb_scene() : sb_generated(); }

EntityStore& sb_store(World& w) { return const_cast<EntityStore&>(w.entities()); }
goc::core::CityGrid& sb_grid(World& w) { return *const_cast<goc::core::CityGrid*>(w.grid()); }

int sb_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

bool sb_step_week(World& w) {
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.001);
    return w.week() == wk + 1;
}

// A keeper-run type-3 master: occupied, no gang runner, no premises, not under works.
Cell* sb_shop(World& w) {
    for (auto& c : sb_grid(w).cells_mutable()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!c.occupied || c.runner_gang >= 0 || c.premises) continue;
        if (c.biz_kind == 0x80 || c.closed_weeks != 0 || c.works_state != 0) continue;
        return &c;
    }
    return nullptr;
}

enum SbKind { kBoss = 0, kLieutenant = 1, kHood = 2 };

// The boss = the gang command (class 30); a lieutenant = class 31 (raw 28, type_index 31); a
// plain hood = raw 29 (the CHOICE that stands for the class-28 record).
std::size_t sb_man(World& w, int g, int kind, std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    if (kind == kBoss) {
        const std::uint32_t b1 = w.designated_boss_index1(static_cast<std::size_t>(g));
        return b1 != 0 ? b1 - 1 : SIZE_MAX;
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (i == skip || e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
        if (kind == kLieutenant && e.raw_tag == 28 && e.type_index == 31) return i;
        if (kind == kHood && e.raw_tag == 29) return i;
    }
    return SIZE_MAX;
}

int sb_class(const World& w, std::size_t i) {
    std::array<std::uint32_t, 4> cmd{};
    for (std::size_t g = 0; g < 4; ++g) cmd[g] = w.designated_boss_index1(g);
    return goc::core::person_class(w.entities().all()[i], static_cast<std::uint32_t>(i) + 1,
                                   &cmd);
}

void sb_install(Cell& c, int g, std::size_t man) {
    c.runner_gang = static_cast<std::int8_t>(g);
    c.runner_entity = static_cast<std::uint32_t>(man) + 1;
    c.occupied = 1;
    c.order_flags = 0x100;   // trading
}

int sb_sum(const Entity& e) {
    int s = 0;
    for (const std::int32_t v : e.lt_armory) s += v;
    return s;
}

}  // namespace

// 0x6654C0 (@0x665613-@0x66562B) hands a booked 0x200 cell to 0x6D8E60 with ecx = the occupier
// when he is class 30, else his +0x74; 0x6D8E60 case 3 / 9 sells only a class-28
// occupier whose +0x74 is the seller. A hood-run shop (the raw-29 CHOICE for class 28) sells:
// the value goes to cash and the +0x4F8 lane, the gang loses the cell, a fresh keeper holds it.
GOC_TEST(sellboss_hood_run_shop_sells) {
    if (!sb_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int city = 0; city < 2; ++city) {
        auto w = sb_world(city);
        EXPECT(w != nullptr);
        if (!w || !w->grid()) return;
        const int hg = sb_human(*w);
        Cell* c = sb_shop(*w);
        const std::size_t man = sb_man(*w, hg, kHood);
        EXPECT(c != nullptr && man != SIZE_MAX);
        if (!c || man == SIZE_MAX) return;
        EXPECT_EQ(sb_class(*w, man), 29);
        const std::uint16_t fc = c->fine_col, fr = c->fine_row;
        sb_install(*c, hg, man);
        EXPECT(w->book_sale(fc, fr, hg) == World::DisposalRefusal::Ok);
        EXPECT_EQ(static_cast<unsigned>(c->order_flags), 0x240u);   // 0x686740: & 0xFCBF | 0x240
        w->set_ticks_per_week(400);
        EXPECT(sb_step_week(*w));
        const Cell* a = w->grid()->at(fc, fr);
        const long long banked =
            w->last_week().gang_ledgers[static_cast<std::size_t>(hg)].sales_income;
        std::printf("  city %d: banked %lld runner %u gang %d occupied %d\n", city, banked,
                    a->runner_entity, static_cast<int>(a->runner_gang),
                    static_cast<int>(a->occupied));
        EXPECT_EQ(w->telemetry().sales, 1ll);
        EXPECT(banked > 0);
        EXPECT_EQ(static_cast<int>(a->runner_gang), -1);
        EXPECT_EQ(a->runner_entity, 0u);
        EXPECT_EQ(static_cast<int>(a->occupied), 1);
        EXPECT_EQ(a->pending_disposal(), 0);
    }
}

// The boss (class 30) and a lieutenant (class 31) are not class 28: 0x6D8E60 returns 0, nothing
// is sold and no money moves. The booking is not left hanging: the rollover's mask 0x663A00
// (`& 0x1C0`, @0x663E00-@0x663E2F) drops the 0x200 that week, so the Sell can be booked again.
// The shop stays shut: 0x686740's write cleared the trading bit 0x100 and 0x6654C0 sets the
// window bit 0x40 on a cell without it, week after week, until Commence Trading (0x686300).
// Retail books this Sell (the populate 0x6B10A0 tests no occupier class) and lets it lapse.
GOC_TEST(sellboss_boss_and_lieutenant_run_shops_do_not_sell_and_the_booking_lapses) {
    if (!sb_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int city = 0; city < 2; ++city) {
        for (const int kind : {static_cast<int>(kBoss), static_cast<int>(kLieutenant)}) {
            auto w = sb_world(city);
            EXPECT(w != nullptr);
            if (!w || !w->grid()) return;
            const int hg = sb_human(*w);
            Cell* c = sb_shop(*w);
            const std::size_t man = sb_man(*w, hg, kind);
            EXPECT(c != nullptr && man != SIZE_MAX);
            if (!c || man == SIZE_MAX) return;
            EXPECT_EQ(sb_class(*w, man), kind == kBoss ? 30 : 31);
            const std::uint16_t fc = c->fine_col, fr = c->fine_row;
            sb_install(*c, hg, man);
            EXPECT(w->book_sale(fc, fr, hg) == World::DisposalRefusal::Ok);
            w->set_ticks_per_week(400);
            for (int wk = 1; wk <= 2; ++wk) {
                EXPECT(sb_step_week(*w));
                const Cell* a = w->grid()->at(fc, fr);
                std::printf("  city %d kind %d week +%d: sales %lld flags 0x%x runner %u\n", city,
                            kind, wk, static_cast<long long>(w->telemetry().sales),
                            static_cast<unsigned>(a->order_flags), a->runner_entity);
                EXPECT_EQ(w->telemetry().sales, 0ll);
                EXPECT_EQ(w->last_week().gang_ledgers[static_cast<std::size_t>(hg)].sales_income,
                          0ll);
                EXPECT_EQ(a->runner_entity, static_cast<std::uint32_t>(man) + 1);
                EXPECT_EQ(static_cast<int>(a->runner_gang), hg);
                EXPECT_EQ(a->pending_disposal(), 0);      // the 0x200 lapsed
                EXPECT_EQ(a->order_flags & 0x100, 0);     // not trading
                EXPECT_EQ(a->order_flags & 0x40, 0x40);   // the window bit
                EXPECT(w->disposal_gate(fc, fr, hg, true) == World::DisposalRefusal::Ok);
            }
        }
    }
}

// 0x4CC360 (@0x4CC3CC-@0x4CC44E): the Run settle reads the owned cell's occupier class:
// 28 -> swapped, 30 (the command) -> installed, any other (a class-31 lieutenant) -> the man's
// +0x150 bit 0 clears and he is NOT installed. The raw-29 runner is the class-28 CHOICE.
GOC_TEST(sellboss_run_does_not_displace_a_lieutenant_occupier) {
    if (!sb_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const int kind :
         {static_cast<int>(kBoss), static_cast<int>(kLieutenant), static_cast<int>(kHood)}) {
        auto w = sb_scene();
        EXPECT(w != nullptr);
        if (!w || !w->grid()) return;
        const int hg = sb_human(*w);
        Cell* c = sb_shop(*w);
        const std::size_t occ = sb_man(*w, hg, kind);
        EXPECT(c != nullptr && occ != SIZE_MAX);
        if (!c || occ == SIZE_MAX) return;
        const std::size_t man = sb_man(*w, hg, kHood, occ);
        EXPECT(man != SIZE_MAX);
        if (man == SIZE_MAX) return;
        sb_install(*c, hg, occ);
        auto& all = sb_store(*w).all_mutable();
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
        for (int t = 0; t < 3000 && w->orders().queue(man)->has_current(); ++t)
            w->debug_run_ticks(1);
        w->debug_settle_week_buys();
        std::printf("  occupier kind %d (class %d): runner %u (man %zu) post_cleared %d\n", kind,
                    sb_class(*w, occ), c->runner_entity, man,
                    static_cast<int>(all[man].post_cleared));
        if (kind == kLieutenant) {
            EXPECT_EQ(c->runner_entity, static_cast<std::uint32_t>(occ) + 1);
            EXPECT(all[man].post_cleared);
        } else {
            EXPECT_EQ(c->runner_entity, static_cast<std::uint32_t>(man) + 1);
            EXPECT(!all[man].post_cleared);
        }
    }
}

// 0x4D6060 (@0x4D693F-@0x4D695C): the brawl's head is picked on the target's CLASS
// byte: 28 himself, 29 his +0xBC, 31 himself when his +0xC0 is himself, else his +0xBC, any
// other class none. The recode's boss is raw 31 but class 30: no head (was himself).
GOC_TEST(sellboss_bout_head_reads_the_class_byte) {
    if (!sb_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sb_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = sb_human(*w);
    const std::size_t boss = sb_man(*w, hg, kBoss);
    const std::size_t lt = sb_man(*w, hg, kLieutenant);
    const std::size_t hood = sb_man(*w, hg, kHood);
    EXPECT(boss != SIZE_MAX && lt != SIZE_MAX && hood != SIZE_MAX);
    if (boss == SIZE_MAX || lt == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = sb_store(*w).all_mutable();
    EXPECT_EQ(static_cast<int>(all[boss].raw_tag), 31);
    EXPECT_EQ(w->orders().bout_head_of(static_cast<std::uint32_t>(boss) + 1), 0u);
    all[lt].crew_leader_index1 = 0;   // a lieutenant's own +0xC0 (himself, kept 0)
    EXPECT_EQ(w->orders().bout_head_of(static_cast<std::uint32_t>(lt) + 1),
              static_cast<std::uint32_t>(lt) + 1);
    all[hood].head_index1 = static_cast<std::uint32_t>(lt) + 1;   // +0xBC
    EXPECT_EQ(w->orders().bout_head_of(static_cast<std::uint32_t>(hood) + 1),
              static_cast<std::uint32_t>(lt) + 1);
}

// 0x6F8D70: the dropped gun comes off `[this+0xC0]`'s dword when above 0, else the gang's
// stock. +0xC0 is his own team link: the boss has none, so his own dwords are not spent (was
// top_crew_head: himself); a team man spends his lieutenant's, a lieutenant his own.
GOC_TEST(sellboss_drop_weapon_reads_the_own_team_link) {
    if (!sb_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = sb_scene();
    EXPECT(w != nullptr);
    if (!w) return;
    const int hg = sb_human(*w);
    const std::size_t boss = sb_man(*w, hg, kBoss);
    const std::size_t lt = sb_man(*w, hg, kLieutenant);
    const std::size_t hood = sb_man(*w, hg, kHood);
    EXPECT(boss != SIZE_MAX && lt != SIZE_MAX && hood != SIZE_MAX);
    if (boss == SIZE_MAX || lt == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = sb_store(*w).all_mutable();
    const std::uint8_t pistol = 1;   // +0xC4 code 1 -> +0x190 (0x6F8D70 case 1)
    all[boss].weapon = pistol;
    all[boss].crew_leader_index1 = 0;
    for (auto& v : all[boss].lt_armory) v = 3;
    w->drop_weapon_stock(all[boss]);
    EXPECT_EQ(sb_sum(all[boss]), 18);
    all[hood].weapon = pistol;
    all[hood].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    for (auto& v : all[lt].lt_armory) v = 2;
    w->drop_weapon_stock(all[hood]);
    EXPECT_EQ(sb_sum(all[lt]), 11);
    all[lt].weapon = pistol;
    w->drop_weapon_stock(all[lt]);
    EXPECT_EQ(sb_sum(all[lt]), 10);
}
