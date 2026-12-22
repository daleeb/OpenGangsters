// Lane GAPMISC (OpenGOC gap sort rows 8, 9, 15): the lawyer's weekly plan driver (0x760E00 /
// 0x75F2A0), the lawyer's Die (0x75EF50), the newspaper org's weekly (0x6F0320) and the tram
// weekly's stride (0x622790).
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/move/rail.h"
#include "core/rng/rng.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/constants.h"
#include "data/scenario/section15.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using namespace goc::core;

bool gm_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<std::vector<goc::data::Section>> gm_sections(const char* file) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / file, std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

struct GmCtx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<GmCtx> gm_scene1() {
    auto secs = gm_sections("Scene1.dat");
    if (!secs) return nullptr;
    auto ctx = std::make_unique<GmCtx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(*secs)) return nullptr;
    ctx->w.reanchor_systems();
    return ctx;
}

std::size_t gm_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return SIZE_MAX;
}

// The human gang's retained lawyer: the slot's man, else a man of the gang made one (class 27).
std::size_t gm_lawyer(World& w, std::size_t h) {
    auto& gangs = const_cast<std::vector<GangDef>&>(w.gangs());
    auto& all = w.entities_mutable().all_mutable();
    std::uint32_t l1 = gangs[h].attorney_index1;
    if (l1 != 0 && l1 <= all.size() && all[l1 - 1].alive) return l1 - 1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(h) ||
            e.raw_tag != 29 || !w.orders().queue(i))
            continue;
        e.raw_tag = 27;
        e.type_index = 27;
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;
        gangs[h].attorney_index1 = static_cast<std::uint32_t>(i) + 1;
        return i;
    }
    return SIZE_MAX;
}

Order gm_order(OrderKind k, bool repeat = false) {
    Order o;
    o.kind = k;
    if (repeat) o.flags = static_cast<std::uint16_t>(o.flags | kOrderWeeklyRepeat);
    return o;
}

}  // namespace

// 0x760E00 (the human turn 0x6D6860 @0x6D6AF4): from the back only the last 0x27 / 0x2A and the
// last 0x28 / 0x2B stay; from the front 0x75F2A0 makes each listed kind an order APPENDED to his
// queue (0x568FE0: his current order stays), an unlisted kind none, 0x10 takes the HQ as its
// position; a plan without the repeat bit (+0xC & 0x200) leaves the list.
GOC_TEST(gapmisc_lawyer_week_appends_the_plans_as_0x760E00_and_0x75F2A0) {
    if (!gm_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = gm_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t h = gm_human(w);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    const std::size_t law = gm_lawyer(w, h);
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    const auto law1 = static_cast<std::uint32_t>(law) + 1;
    w.enter_planning();
    EXPECT(w.planning());
    // His order of last week, still running.
    Order cur = gm_order(OrderKind::GoTo);
    cur.dest_col = w.entities().all()[law].fine_col;
    cur.dest_row = w.entities().all()[law].fine_row;
    w.orders().clear(law);
    w.orders().assign(law, cur);
    w.plan_append(h, law, gm_order(OrderKind::EmployPolice));
    w.plan_append(h, law, gm_order(OrderKind::GoStraight));        // dropped: a later 0x2A
    w.plan_append(h, law, gm_order(OrderKind::ResumeCrime));
    w.plan_append(h, law, gm_order(OrderKind::RunForOffice));      // dropped: a later 0x28
    w.plan_append(h, law, gm_order(OrderKind::RunForOffice));
    w.plan_append(h, law, gm_order(OrderKind::ExtortBusiness));    // no 0x75F2A0 arm
    w.plan_append(h, law, gm_order(OrderKind::ReturnToBase, true));
    w.begin_working_week();
    const OrderQueue* q = w.orders().queue(law);
    EXPECT(q != nullptr);
    if (!q) return;
    EXPECT(q->has_current());
    if (q->has_current()) EXPECT(q->current()->kind == OrderKind::GoTo);   // not cleared
    std::vector<OrderKind> kinds;
    for (const Order& o : q->pending()) kinds.push_back(o.kind);
    const std::vector<OrderKind> want = {OrderKind::EmployPolice, OrderKind::ResumeCrime,
                                         OrderKind::RunForOffice, OrderKind::ReturnToBase};
    EXPECT(kinds == want);
    if (q->pending().size() == 4) {
        const Order& rtb = q->pending()[3];
        EXPECT_EQ(static_cast<int>(rtb.dest_col), w.gangs()[h].hq_col);   // gang +0x2D0
        EXPECT_EQ(static_cast<int>(rtb.dest_row), w.gangs()[h].hq_row);
        EXPECT((rtb.flags & kOrderReport) != 0);   // a booked week order
    }
    // Only the repeat plan is still on his list, with its position.
    int left = 0;
    for (const CapturedOrder& c : w.week_plan(h).entries)
        if (c.unit_index1 == law1) {
            ++left;
            EXPECT(c.order.kind == OrderKind::ReturnToBase);
            EXPECT_EQ(static_cast<int>(c.order.dest_col), w.gangs()[h].hq_col);
        }
    EXPECT_EQ(left, 1);
}

// 0x75EF50: the lawyer's plan list is freed, and the car on his +0xEC goes onto the gang
// command's garage +0x19C (0x42C4B0, the tail) when he has a gang (+0x74).
GOC_TEST(gapmisc_lawyer_die_frees_his_plans_and_garages_his_car_as_0x75EF50) {
    if (!gm_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = gm_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t h = gm_human(w);
    if (h == SIZE_MAX) return;
    const std::size_t law = gm_lawyer(w, h);
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    const auto law1 = static_cast<std::uint32_t>(law) + 1;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
        if (World::is_gang_vehicle(all[i]) && all[i].gang == static_cast<int>(h) &&
            all[i].car_holder1 == 0)
            car = i;
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    all[car].car_holder1 = law1;   // a Give vehicle to him (0x684660)
    const int garage0 = w.gangs()[h].garage_vehicles;
    w.enter_planning();
    w.plan_append(h, law, gm_order(OrderKind::EmployPolice, true));
    w.orders().clear(law);
    DefaultRng rng(0x75EFu);
    EXPECT(w.orders().die(law, w.entities_mutable(), rng));
    EXPECT_EQ(all[car].car_holder1, 0u);
    EXPECT_EQ(w.gangs()[h].garage_vehicles, garage0 + 1);
    std::uint32_t top_seq = 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle && e.car_seq > top_seq) top_seq = e.car_seq;
    EXPECT_EQ(all[car].car_seq, top_seq);   // the garage's tail
    for (const CapturedOrder& c : w.week_plan(h).entries) EXPECT(c.unit_index1 != law1);
}

// 0x6F0320: every org's crime queue +0x9C is freed at its weekly; then (alive) each class-15
// keeper of a type 1..10 anchor cell within +-50 of +0xCC takes (org - keeper) / 10 hostility per
// gang (vt+0x6C = 0x5A2B10, saturating).
GOC_TEST(gapmisc_press_org_weekly_frees_its_queue_and_spreads_its_opinion_as_0x6F0320) {
    if (!gm_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = gm_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& rp = w.reporters_mutable();
    auto& orgs = rp.orgs_mutable();
    EXPECT(!orgs.empty());
    if (orgs.empty() || !w.grid()) return;
    auto& live = w.newspaper_orgs_mutable();
    EXPECT_EQ(live.size(), orgs.size());   // one org list, parallel (file order)
    // Only org 0 spreads: the others are taken off city+0x44 (no weekly, no spread).
    std::size_t org = SIZE_MAX;
    for (std::size_t i = 0; i < orgs.size(); ++i)
        if (!orgs[i].gone && orgs[i].office_col >= 0 && org == SIZE_MAX) org = i;
        else orgs[i].gone = true;
    EXPECT(org != SIZE_MAX && org < live.size());
    if (org == SIZE_MAX || org >= live.size()) return;
    auto& grid = const_cast<CityGrid&>(*w.grid());
    Cell* keeper = nullptr;
    const int ox = orgs[org].office_col, oy = orgs[org].office_row;
    for (Cell& c : grid.cells_mutable()) {
        if (keeper) break;
        const auto t = static_cast<std::int8_t>(c.type);
        if (t <= 0 || t >= 11 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!keeper_is_class15(c)) continue;
        if (std::abs(static_cast<int>(c.fine_col) - ox) > 50 ||
            std::abs(static_cast<int>(c.fine_row) - oy) > 50)
            continue;
        keeper = &c;
    }
    EXPECT(keeper != nullptr);
    if (!keeper) return;
    // Round 2: the source is the org's live +0x18 (World::newspaper_orgs, the byte the Newspaper
    // buy / Donate / crime reactions write), 0x5A2AB0 on the org @0x6F0548.
    live[org].hostility = {200, 10, 128, 255};
    const std::uint8_t k0[4] = {100, 100, 128, 250};
    for (int g = 0; g < 4; ++g) keeper->occ_hostility[g] = k0[g];
    orgs[org].queue.emplace_back(std::uint16_t{1}, std::uint16_t{1});
    rp.weekly(w.entities_mutable(), w.movement(), *w.grid());
    EXPECT(orgs[org].queue.empty());
    w.run_press_opinion_spread();
    // (200-100)/10 = +10, (10-100)/10 = -9, 0, (255-250)/10 = 0.
    EXPECT_EQ(static_cast<int>(keeper->occ_hostility[0]), 110);
    EXPECT_EQ(static_cast<int>(keeper->occ_hostility[1]), 91);
    EXPECT_EQ(static_cast<int>(keeper->occ_hostility[2]), 128);
    EXPECT_EQ(static_cast<int>(keeper->occ_hostility[3]), 250);
    // A later write to the live byte (e.g. the Newspaper buy's halving, 0x4CC8F0) is what the
    // next spread reads: 110 -> 110 + (55 - 110) / 10 = 105.
    live[org].hostility[0] = 55;
    w.run_press_opinion_spread();   // (Scene1's org was culled by that weekly; it still spread)
    EXPECT_EQ(static_cast<int>(keeper->occ_hostility[0]), 105);
}

// 0x622790 (the tram weekly, vt+0x34 of the class-8 trams on city+0x21C) sets the stride bytes
// +0x48 / +0x49 / +0x50 := type record 4 byte 4 + (+0x158 bit 2). In every stock scene each tram's
// packed +0x158 bit 2 (stream bit 5, 0x610430) is clear and its +0x48 already that byte, which is
// the recode's constant tram stride: the weekly reset changes no recode state.
GOC_TEST(gapmisc_tram_weekly_stride_is_the_type_record_byte_in_every_stock_scene) {
    if (!gm_install()) { std::printf("  (skipped: no install)\n"); return; }
    int scenes = 0, trams = 0;
    for (int n = 1; n <= 10; ++n) {
        const std::string file = "Scene" + std::to_string(n) + ".dat";
        auto secs = gm_sections(file.c_str());
        if (!secs) continue;
        for (const auto& s : *secs) {
            if (s.id != 14) continue;
            const auto t = goc::data::parse_section14(s.data);
            EXPECT(t.ok);
            if (!t.ok) continue;
            ++scenes;
            const int base = t.type_records[4 * 11 + 4];
            EXPECT_EQ(base, RailSystem::kTramSpeed);
            for (const auto& m : t.el_trains) {
                ++trams;
                const int stride = base + ((m.pk158 >> 5) & 1);
                if (stride != RailSystem::kTramSpeed || m.speed48 != stride)
                    std::printf("  %s tram %u: +0x48 %u, +0x158 pack 0x%02X\n", file.c_str(),
                                static_cast<unsigned>(m.id), static_cast<unsigned>(m.speed48),
                                static_cast<unsigned>(m.pk158));
                EXPECT_EQ(stride, RailSystem::kTramSpeed);
                EXPECT_EQ(static_cast<int>(m.speed48), stride);
            }
        }
    }
    std::printf("  %d scenes, %d trams\n", scenes, trams);
    EXPECT(scenes > 0);
}

// Round 2. 0x6F0320 L66 (@0x6F042B): the spread and the refill run only while the org's +0x24 life
// state (bits 27..29) is not 2 (0x10000000, dead); a dead org instead hands itself to a walker
// (the succession, @0x6F0655-). A stock org's state is the M base's last stream byte (0x5A3140 L86,
// read through 0x6EF380 -> 0x5D20C0). Every stock org is alive, so at Scene1's first rollover all four
// spread before the 0x660B70 cull (live: the list went 4 -> 0 and no successor appeared,
// /b25_press_orgs_and_nodes_log.txt). Its hostility is the record's +14..+17.
GOC_TEST(gapmisc_press_stock_orgs_are_alive_so_0x6F0320_spreads_their_record_hostility) {
    if (!gm_install()) { std::printf("  (skipped: no install)\n"); return; }
    int orgs = 0;
    for (int n = 1; n <= 10; ++n) {
        const std::string file = "Scene" + std::to_string(n) + ".dat";
        auto secs = gm_sections(file.c_str());
        if (!secs) continue;
        for (const auto& s : *secs) {
            if (s.id != 5) continue;
            const auto s5 = goc::data::parse_section5(s.data);
            EXPECT(s5.ok);
            for (std::size_t i = 0; i < s5.newspaper_orgs.size(); ++i) {
                const auto& o = s5.newspaper_orgs[i];
                ++orgs;
                std::printf("  %s org %zu: state %u home %u,%u pos6 %d,%d hostility %u %u %u %u "
                            "fear %u %u %u %u walkers %zu\n",
                            file.c_str(), i, static_cast<unsigned>(o.life_state),
                            static_cast<unsigned>(o.home_col), static_cast<unsigned>(o.home_row),
                            o.office_col, o.office_row, static_cast<unsigned>(o.hostility[0]),
                            static_cast<unsigned>(o.hostility[1]), static_cast<unsigned>(o.hostility[2]),
                            static_cast<unsigned>(o.hostility[3]), static_cast<unsigned>(o.fear[0]),
                            static_cast<unsigned>(o.fear[1]), static_cast<unsigned>(o.fear[2]),
                            static_cast<unsigned>(o.fear[3]),
                            i < s5.reporters.size() ? s5.reporters[i].size() : 0);
                EXPECT_EQ(static_cast<int>(o.life_state), 0);
            }
        }
    }
    EXPECT(orgs > 0);
    if (auto c = goc::data::GameConstants::load_from_dir(
            (fs::path(GOC_GAME_ROOT) / "Data").string()))
        std::printf("  Constants[85] (REPORTER_SQUEAL_BASE, byte_902800) = %d\n",
                    static_cast<int>(goc::data::constant_or(&*c, 85, -1)));
}

namespace {

struct GmGen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

GmGen& gm_gen() {
    static GmGen f = [] {
        GmGen x;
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

}  // namespace

// Round 2. 0x654C50 step 18 builds each newspaper org and calls its vt+0xC 0x6EFA50,
// which runs 0x702710 on the org (@0x6EFA70) and on its 8 new walkers: per gang an AI gang
// (0x46C4B0) draws hostility 118 + rand % 32 and fear 86 + rand % 64; the human gang at AI
// difficulty 1 (city+0x25BD) 120 + rand % 32 / 86 + rand % 64 (0x702710 @0x702755-@0x702897).
// The org's pair is its live +0x18 / +0x1C (World::newspaper_orgs), which 0x6F0320 spreads.
GOC_TEST(gapmisc_press_generated_orgs_take_their_0x702710_init_draws) {
    GmGen& f = gm_gen();
    if (!f.ok) { std::printf("  (skipped: no install)\n"); return; }
    for (const int diff : {0, 1, 2}) {
        goc::core::CityGenParams p;
        p.seed = 4242u + static_cast<std::uint32_t>(diff);
        p.ai_difficulty = diff;
        auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                          f.ver_pool, f.hor_pool, nullptr);
        EXPECT(r.has_value());
        if (!r) continue;
        EXPECT(!r->press_orgs.empty());
        std::array<int, 4> lo{}, hi{}, flo{}, fhi{};
        for (std::size_t g = 0; g < 4; ++g) {
            const bool human = g < r->gangs.size() && r->gangs[g].human;
            if (!human) { lo[g] = 118; hi[g] = 149; flo[g] = 86; fhi[g] = 149; continue; }
            if (diff == 0) { lo[g] = 70; hi[g] = 101; flo[g] = 100; fhi[g] = 163; }
            else if (diff == 1) { lo[g] = 120; hi[g] = 151; flo[g] = 86; fhi[g] = 149; }
            else { lo[g] = 180; hi[g] = 211; flo[g] = 40; fhi[g] = 103; }
        }
        const auto in = [&](const std::array<std::uint8_t, 4>& h,
                            const std::array<std::uint8_t, 4>& fe) {
            for (std::size_t g = 0; g < 4; ++g) {
                EXPECT(h[g] >= lo[g] && h[g] <= hi[g]);
                EXPECT(fe[g] >= flo[g] && fe[g] <= fhi[g]);
            }
        };
        for (const auto& o : r->press_orgs) {
            in(o.hostility, o.fear);
            for (std::size_t k = 0; k < 8; ++k) in(o.walker_hostility[k], o.walker_fear[k]);
        }
        // 0x6566A0: neutral toward the employer, +0x80 fixed,
        // +0x9c rolled independently before 0x6D8D10.
        int runners = 0;
        for (const auto& c : r->grid.cells()) {
            if (!c.runner_entity || c.runner_entity > r->entities.size()) continue;
            const auto& man = r->entities[c.runner_entity - 1];
            if (man.gang < 0 || man.gang >= 4 || man.raw_tag != 28) continue;
            const auto g = static_cast<std::size_t>(man.gang);
            EXPECT_EQ(man.attitude_hostility[g], 128);
            EXPECT_EQ(man.attitude_fear[g], 128);
            EXPECT_EQ(man.intelligence, 128);
            EXPECT(man.loyalty >= 64 && man.loyalty < 192);
            EXPECT_EQ(man.identity_known_mask, 1u << g);   // 0x6D8D10 L31
            EXPECT_EQ(man.attitude_crime[g], 70);   // 0x4DB6A0 before the install
            EXPECT_EQ(man.home_col, c.fine_col);
            EXPECT_EQ(man.home_row, c.fine_row);
            ++runners;
        }
        EXPECT(runners > 0);
        const auto rolls = r->press_orgs;
        World w;
        w.set_names(&*f.names);
        EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                std::move(r->entities), r->victory, nullptr, nullptr, nullptr,
                                nullptr, &rolls));
        EXPECT(!w.newspaper_orgs().empty());
        int matched = 0;
        for (std::size_t oi = 0; oi < w.newspaper_orgs().size(); ++oi) {
            const auto& no = w.newspaper_orgs()[oi];
            for (const auto& ro : rolls)
                if (ro.bx == no.office_col / 5 && ro.by == no.office_row / 5) {
                    ++matched;
                    EXPECT_EQ(ro.bx, rolls[oi].bx);
                    EXPECT_EQ(ro.by, rolls[oi].by);
                    in(no.hostility, no.fear);
                    // 0x7029B0: step 18 precedes all commands
                    // (0x654C50), so 0x6096B0 always fails.
                    for (std::size_t g = 0; g < 4; ++g) {
                        const int base = 200 + no.hostility[g] - no.fear[g];
                        EXPECT_EQ(no.crime[g], static_cast<std::uint8_t>(base + 20));
                    }
                    std::size_t k = 0;
                    for (const auto& wk : w.reporters().walkers()) {
                        if (wk.org != oi) continue;
                        const Entity& e = w.entities().all()[wk.entity_index];
                        in(e.attitude_hostility, e.attitude_fear);
                        for (std::size_t g = 0; g < 4; ++g)
                            EXPECT_EQ(e.attitude_crime[g], static_cast<std::uint8_t>(
                                220 + e.attitude_hostility[g] - e.attitude_fear[g]));
                        ++k;
                    }
                    EXPECT_EQ(k, std::size_t{8});
                }
        }
        std::printf("  diff %d: %zu rolls, %zu orgs, %d matched; org0 h %u %u %u %u\n", diff,
                    rolls.size(), w.newspaper_orgs().size(), matched,
                    static_cast<unsigned>(w.newspaper_orgs()[0].hostility[0]),
                    static_cast<unsigned>(w.newspaper_orgs()[0].hostility[1]),
                    static_cast<unsigned>(w.newspaper_orgs()[0].hostility[2]),
                    static_cast<unsigned>(w.newspaper_orgs()[0].hostility[3]));
        EXPECT_EQ(static_cast<std::size_t>(matched), w.newspaper_orgs().size());
    }
}

// Round 2. 0x6F0320 unlinks and deletes each dead follower; (org alive) then
// builds new ones (ctor 0x702640, vt+0xC 0x702710 on the main stream, 0x712810, vt+4 to the org's
// +0xCC, +0x3E / +0x3F := its low bytes) while the list holds fewer than 8. The recode reuses the
// dead slot (the cohort is contiguous).
GOC_TEST(gapmisc_press_org_refills_its_followers_to_8_as_0x6F0320) {
    if (!gm_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = gm_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& rp = w.reporters_mutable();
    auto& orgs = rp.orgs_mutable();
    EXPECT(!orgs.empty());
    if (orgs.empty() || !w.grid()) return;
    // Keep org 0 on the list (its own cell its office, as a generated org's, 0x6EFA50).
    orgs[0].home_col = orgs[0].office_col;
    orgs[0].home_row = orgs[0].office_row;
    EXPECT(ReporterPatrol::org_survives(orgs[0], *w.grid()));
    std::vector<std::size_t> mine;
    for (std::size_t i = 0; i < rp.walkers().size(); ++i)
        if (rp.walkers()[i].org == 0) mine.push_back(i);
    EXPECT_EQ(mine.size(), std::size_t{8});
    if (mine.size() < 3) return;
    auto& all = w.entities_mutable().all_mutable();
    const std::uint32_t e1 = rp.walkers()[mine[1]].entity_index;
    const std::uint32_t e2 = rp.walkers()[mine[2]].entity_index;
    const std::uint32_t old_id = all[e1].id;
    for (const std::uint32_t ei : {e1, e2}) {
        all[ei].alive = false;
        all[ei].action = 13;
        all[ei].fine_col = 3;
        all[ei].fine_row = 3;
    }
    rp.weekly(w.entities_mutable(), w.movement(), *w.grid());
    EXPECT_EQ(rp.refill_slots().size(), std::size_t{2});   // 8 - 6 live
    goc::core::CrimeEvent old_case;
    old_case.victim_index1 = e1 + 1u;
    w.justice().crimes_mutable().push_back(old_case);
    w.debug_track_limbo();
    w.run_press_refill();
    // 0x6F0320 /179-200: the victim and his replacement are distinct.
    const auto held = w.justice().crimes().back().victim_index1;
    EXPECT(held && held <= all.size() && held != e1 + 1u);
    if (!held || held > all.size()) return;
    EXPECT_EQ(all[held - 1].id, old_id);
    EXPECT(all[held - 1].limbo && all[held - 1].corpse_swept);
    EXPECT(!all[e1].limbo);
    for (int n = 0; n < 3; ++n) w.debug_week_cleanup_bodies();
    EXPECT_EQ(all[held - 1].body_age, 0);
    w.justice().crimes_mutable().pop_back();
    for (int n = 0; n < 3; ++n) w.debug_week_cleanup_bodies();
    EXPECT(all[held - 1].kind == goc::core::EntityKind::Unknown);
    for (const std::uint32_t ei : {e1, e2}) {
        const Entity& e = all[ei];
        EXPECT(e.alive);
        EXPECT_EQ(static_cast<int>(e.raw_tag), 25);
        EXPECT_EQ(static_cast<int>(e.anim_set), 6);   // 0x702710 @0x70289D
        EXPECT_EQ(static_cast<int>(e.gender), 1);     // +0x28 &= ~1
        EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(orgs[0].office_col));
        EXPECT_EQ(static_cast<int>(e.fine_row), static_cast<int>(orgs[0].office_row));
        EXPECT_EQ(static_cast<int>(e.home_col), orgs[0].office_col & 0xFF);
        const int d = w.opponents_ai();   // city+0x25BD
        for (std::size_t g = 0; g < 4; ++g) {
            const bool human = g < w.gangs().size() && w.gangs()[g].human;
            int lo = 118, hi = 149, flo = 86, fhi = 149;
            if (human && d == 0) { lo = 70; hi = 101; flo = 100; fhi = 163; }
            if (human && (d == 1 || d == 3)) { lo = 120; hi = 151; }
            if (human && d == 2) { lo = 180; hi = 211; flo = 40; fhi = 103; }
            EXPECT(e.attitude_hostility[g] >= lo && e.attitude_hostility[g] <= hi);
            EXPECT(e.attitude_fear[g] >= flo && e.attitude_fear[g] <= fhi);
        }
    }
    EXPECT(all[e1].id != old_id);   // 0x5A2CD0 mints a new id (city+0x16F4)
    // A full org refills nothing.
    rp.weekly(w.entities_mutable(), w.movement(), *w.grid());
    EXPECT(rp.refill_slots().empty());
}
