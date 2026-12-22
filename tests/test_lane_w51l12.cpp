// L12 (law)..126 pins.
#include <algorithm>
#include <array>
#include <cstdint>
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
#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool l12_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> l12_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

struct GenFx {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
    std::optional<goc::data::GameConstants> constants;
    std::optional<goc::data::CharGenTable> chargen;
};

GenFx& l12_fx() {
    static GenFx f = [] {
        GenFx x;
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
        x.constants = goc::data::GameConstants::load_from_dir((root / "Data").string());
        x.chargen = goc::data::CharGenTable::load(
            (root / "Data" / "Character Generation.xtx").string());
        x.ok = true;
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> l12_gen(std::uint32_t seed) {
    GenFx& f = l12_fx();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.difficulty = 1;
    p.ai_difficulty = 1;
    p.starting_cash = 6000;
    p.starting_crew = 6;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                    f.names ? &*f.names : nullptr, f.ver_pool, f.hor_pool,
                                    f.constants ? &*f.constants : nullptr,
                                    f.chargen ? &*f.chargen : nullptr);
}

}  // namespace

// 0x4F3EA0 the zeal byte is the generator's draw (128 + D % 80), installed
// by load_generated; no private LCG seeded from the HQ cells.
GOC_TEST(w51_126_generated_zeal_is_the_generators_byte) {
    if (!l12_fx().ok) { std::printf("  (skipped: no install)\n"); return; }
    for (const std::uint32_t seed : {7u, 77714001u}) {
        auto a = l12_gen(seed);
        auto b = l12_gen(seed);
        EXPECT(a.has_value() && b.has_value());
        if (!a || !b) return;
        EXPECT(a->fbi_zeal >= 128 && a->fbi_zeal <= 207);
        EXPECT_EQ(static_cast<int>(a->fbi_zeal), static_cast<int>(b->fbi_zeal));
        World w;
        const std::uint8_t z = a->fbi_zeal;
        EXPECT(w.load_generated(std::move(a->grid), std::move(a->econ), std::move(a->gangs),
                                std::move(a->entities), a->victory, nullptr, nullptr, &z));
        EXPECT_EQ(static_cast<int>(w.justice().fbi().zeal), static_cast<int>(z));
        // A caller with no generator result keeps the default byte (no hidden draw).
        auto c = l12_gen(seed);
        World w2;
        EXPECT(w2.load_generated(std::move(c->grid), std::move(c->econ), std::move(c->gangs),
                                 std::move(c->entities), c->victory));
        EXPECT_EQ(static_cast<int>(w2.justice().fbi().zeal), 156);
    }
}

// The draw sits on the decor stream directly after the police roster, so a different
// seed gives a different byte somewhere in the pair and the byte is not the old HQ-hash one.
GOC_TEST(w51_126_zeal_varies_with_the_seed) {
    if (!l12_fx().ok) { std::printf("  (skipped: no install)\n"); return; }
    std::array<int, 6> z{};
    int i = 0;
    for (const std::uint32_t seed : {7u, 11u, 13u, 77714001u, 101u, 202u}) {
        auto a = l12_gen(seed);
        EXPECT(a.has_value());
        if (!a) return;
        z[static_cast<std::size_t>(i++)] = a->fbi_zeal;
    }
    EXPECT(*std::min_element(z.begin(), z.end()) != *std::max_element(z.begin(), z.end()));
}

// ---------------------------------------------------------------------------------------------
// Scene1 helpers for the justice / election pins.
namespace {

std::size_t l12_gang_hood(const World& w, int skip = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && skip-- == 0)
            return i;
    return SIZE_MAX;
}

bool l12_on_fbi_list(const World& w, std::size_t i) {
    const auto& l = w.justice().fbi_custody();
    return std::find(l.begin(), l.end(), static_cast<std::uint32_t>(i) + 1) != l.end();
}

}  // namespace

// 0x724DD0 @0x724FA9 / @0x724FAE clears 0x40 then 0x80 of every suspect of a deleted
// dropped crime: the held bit goes with the wanted bit (`arrested`, and a command's
// held_standing), with no list change.
GOC_TEST(w51_124_dropped_delete_clears_the_held_bit) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = l12_gang_hood(*w);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    all[h].arrested = true;
    all[h].held_standing = true;
    all[h].wanted = true;
    goc::core::CrimeEvent c;
    c.serial = w->justice().next_serial();
    w->justice().set_next_serial(c.serial + 1);
    c.order_type = 20;
    c.state = goc::core::CrimeState::Dropped;
    c.grace = 0;
    c.owner = 0;
    c.suspects.push_back(static_cast<std::uint32_t>(h) + 1);
    w->justice().crimes_mutable().push_back(c);
    w->debug_run_justice_weekly();
    EXPECT(!all[h].wanted);
    EXPECT(!all[h].arrested);
    EXPECT(!all[h].held_standing);
}

// C.2 / E: the F.B.I. walk deletes only the CURRENT goal (0x4F4340): the
// pending queue survives with no current, and the save keeps that shape.
GOC_TEST(w51_123_custody_walk_drops_only_the_current_order) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = l12_gang_hood(*w);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    all[h].arrested = true;
    all[h].wanted = false;
    w->justice().fbi_custody().push_back(static_cast<std::uint32_t>(h) + 1);
    w->orders().clear(h);
    for (int k = 0; k < 3; ++k) {
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GoTo;
        o.dest_col = static_cast<std::uint16_t>(10 + k);
        o.dest_row = 10;
        w->orders().assign(h, o);
    }
    w->debug_run_justice_weekly();
    const goc::core::OrderQueue* q = w->orders().queue(h);
    EXPECT(q != nullptr);
    if (!q) return;
    EXPECT(!q->has_current());
    EXPECT_EQ(static_cast<int>(q->pending_count()), 2);
    EXPECT(!l12_on_fbi_list(*w, h));
    const std::string tmp = goctest::temp_fixture("goc_lane_w51l12_nocurrent");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = l12_scene1();
    EXPECT(w2 != nullptr);
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const goc::core::OrderQueue* q2 = w2->orders().queue(h);
    EXPECT(q2 != nullptr);
    if (q2) {
        EXPECT(!q2->has_current());
        EXPECT_EQ(static_cast<int>(q2->pending_count()), 2);
    }
}

// C.4: a wanted accountant on the F.B.I. list with a positive evasion ring files a fresh
// owner-1 row-37 crime every weekly and stays listed and held; a not-wanted one goes home.
GOC_TEST(w51_123_custody_walk_class26_arm) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = l12_gang_hood(*w);
    const std::size_t u = l12_gang_hood(*w, 1);
    EXPECT(h != SIZE_MAX && u != SIZE_MAX);
    if (h == SIZE_MAX || u == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    for (const std::size_t i : {h, u}) {
        all[i].raw_tag = 26;
        all[i].arrested = true;
        all[i].custody = true;
        w->justice().fbi_custody().push_back(static_cast<std::uint32_t>(i) + 1);
    }
    all[h].wanted = true;
    all[h].evasion_ring[0] = 5;
    all[h].evasion_ring[1] = 5;
    all[h].evasion_ring[2] = 5;
    all[u].wanted = false;
    const auto count37 = [&] {
        int n = 0;
        for (const auto& c : w->justice().crimes())
            if (c.order_type == 37 && c.owner == 1 &&
                std::find(c.suspects.begin(), c.suspects.end(),
                          static_cast<std::uint32_t>(h) + 1) != c.suspects.end())
                ++n;
        return n;
    };
    w->debug_run_justice_weekly();
    EXPECT(count37() >= 1);
    EXPECT(l12_on_fbi_list(*w, h));
    EXPECT(all[h].arrested);
    EXPECT(all[h].wanted);
    EXPECT(!l12_on_fbi_list(*w, u));
    EXPECT(!all[u].arrested);
    EXPECT(!all[u].custody);
    // A wanted accountant with an empty ring: nothing at all - stays listed, held.
    all[h].evasion_ring.fill(0);
    const int before = count37();
    w->debug_run_justice_weekly();
    EXPECT(l12_on_fbi_list(*w, h));
    EXPECT(all[h].arrested);
    EXPECT_EQ(count37(), before);
}

// D1: a dead held hood is not freed before 0x6F9300 reads +0x84: he still runs 0x668AD0.
GOC_TEST(w51_125_dead_held_hood_release_still_splits_his_crime) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = l12_gang_hood(*w);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    const std::uint32_t me = static_cast<std::uint32_t>(h) + 1;
    goc::core::CrimeEvent c;
    c.serial = w->justice().next_serial();
    w->justice().set_next_serial(c.serial + 1);
    c.order_type = 20;
    c.state = goc::core::CrimeState::Solved;
    c.owner = 0;
    c.suspects.push_back(me);
    w->justice().crimes_mutable().push_back(c);
    const std::size_t n0 = w->justice().crimes().size();
    all[h].arrested = true;
    all[h].alive = false;
    w->debug_release_gang_member(h);
    // 0x668AD0 made the man's Concluded copy (a new event beside the original).
    EXPECT(w->justice().crimes().size() > n0 - 1);
    int concluded = 0;
    for (const auto& e : w->justice().crimes())
        if (e.state == goc::core::CrimeState::Concluded &&
            std::find(e.suspects.begin(), e.suspects.end(), me) != e.suspects.end())
            ++concluded;
    EXPECT_EQ(concluded, 1);
}

// ElectionRace_Begin's official walk (0x4BCD00 @0x4BCDE9-@0x4BCDF1): with no official
// drafted the walk ends on the LAST one; a drafted one met in order mints a fresh judge.
GOC_TEST(w51_118_begin_walk_last_then_mint) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& p = w->politics();
    p.mayor_org = false;
    p.race_phase = 0;
    p.drafted.clear();
    std::uint32_t last = 0;
    {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21)
                last = static_cast<std::uint32_t>(i) + 1;
    }
    EXPECT(last != 0);
    const std::size_t n0 = w->entities().size();
    w->debug_election_begin_race();
    EXPECT_EQ(p.principal_a_index1, last);          // the last official walked
    EXPECT(p.principal_b_index1 > n0);              // B's walk met A's flag: a fresh mint
    const Entity& b = w->entities().all()[p.principal_b_index1 - 1];
    EXPECT_EQ(static_cast<int>(b.raw_tag), 21);
    EXPECT(std::find(p.drafted.begin(), p.drafted.end(), p.principal_b_index1) !=
           p.drafted.end());
    EXPECT_EQ(w->entities().size(), n0 + 1);
}

// The top-ups (0x4BD090 L80 / 0x4BD310 L240) take the first undrafted official and
// mint nothing: with every official drafted the slot stays empty and the store keeps its size.
GOC_TEST(w51_118_topup_takes_first_undrafted_and_never_mints) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    auto& p = w->politics();
    p.drafted.clear();
    std::uint32_t first = 0;
    {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size() && !first; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21)
                first = static_cast<std::uint32_t>(i) + 1;
    }
    EXPECT(first != 0);
    EXPECT_EQ(w->debug_election_draw_official(), first);
    const std::size_t n0 = w->entities().size();
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 21)
            p.drafted.push_back(static_cast<std::uint32_t>(i) + 1);
    EXPECT_EQ(w->debug_election_draw_official(), 0u);
    EXPECT_EQ(w->entities().size(), n0);
}

// 0x4870E0 - a minted judge stands at the Courthouse post with its low bytes as home,
// and rolls the four attitude pairs; the +0x20 channel is clamp(base + h - f) (0x4871C0 / 0x5A43B0).
GOC_TEST(w51_118_minted_judge_init) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::uint32_t m = w->debug_mint_official(false);
    EXPECT(m != 0);
    if (!m) return;
    const Entity& e = w->entities().all()[m - 1];
    EXPECT_EQ(static_cast<int>(e.raw_tag), 21);
    EXPECT_EQ(static_cast<int>(e.home_col), static_cast<int>(e.fine_col & 0xFF));
    EXPECT_EQ(static_cast<int>(e.home_row), static_cast<int>(e.fine_row & 0xFF));
    for (std::size_t k = 0; k < 4; ++k) {
        // 0x4871C0 returns a byte (C[81] + (h - f) in cl / al, @0x4871F3-@0x487202) and the caller
        // zero-extends AL (@0x48719C-@0x48719E) into 0x5A43B0: the sum wraps, it does not clamp.
        // Scene1 with no Constants file takes the stock C[81] = 200.
        const int expect = (200 + static_cast<int>(e.attitude_hostility[k]) -
                            static_cast<int>(e.attitude_fear[k])) & 0xFF;
        EXPECT_EQ(static_cast<int>(e.attitude_crime[k]), expect);
    }
    EXPECT(std::find(w->politics().drafted.begin(), w->politics().drafted.end(), m) ==
           w->politics().drafted.end());
}

// B: 0x5A18C0 the new org takes the winning official's +0x18..+0x23.
GOC_TEST(w51_117_new_org_takes_winner_attitudes) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::uint32_t a1 = w->debug_mint_official(false);   // a second official: two candidates
    const std::uint32_t j = w->debug_mint_official(false);
    EXPECT(a1 != 0 && j != 0);
    if (!j || !a1) return;
    Entity& e = w->entities_mutable().all_mutable()[j - 1];
    e.attitude_hostility = {200, 10, 128, 0};
    e.attitude_fear = {0, 200, 128, 255};
    auto& p = w->politics();
    p.principal_a_index1 = a1;
    p.principal_b_index1 = j;
    p.principal_a_is_mayor = false;
    p.race_extras.fill(-1);
    p.tallies.fill(0);
    p.tallies[1] = 60;
    p.race_phase = 6;
    w->debug_election_resolve();
    EXPECT(p.mayor_org);
    EXPECT_EQ(p.mayor_person_index1, j);
    const auto& m = w->mayor_sentiment();
    for (std::size_t k = 0; k < 4; ++k) {
        EXPECT_EQ(static_cast<int>(m.hostility[k]), static_cast<int>(e.attitude_hostility[k]));
        EXPECT_EQ(static_cast<int>(m.counter[k]), static_cast<int>(e.attitude_fear[k]));
    }
}
// 0x4BDA70 0x6DF6C0 - gang g's own HQ block (a type-2 premises whose occupier
// is its GangCommand) reads hostility 106 and the boss's +0x1C: with fear 0 that is avg 181 (dropped);
// the old keeper-byte read (own hostility 0, the cell's fear 128) kept it as reluctant.
GOC_TEST(w51_119_support_own_command_reads_106_and_the_boss_fear) {
    if (!l12_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = l12_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const goc::core::GangDef& gd = w->gangs()[0];
    EXPECT(gd.hq_col >= 0);
    if (gd.hq_col < 0) return;
    const int W = static_cast<int>(w->grid()->width());
    const int H = static_cast<int>(w->grid()->height());
    const int bx = gd.hq_col / 5, by = gd.hq_row / 5;
    const std::uint32_t boss1 = w->designated_boss_index1(0);
    EXPECT(boss1 != 0);
    if (boss1 == 0) return;
    auto& ents = w->entities_mutable().all_mutable();
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    // Isolate the premises cell: the other business cells of the block hold no occupier.
    goc::core::Cell* hq = nullptr;
    for (int sy = 0; sy < 5; ++sy)
        for (int sx = 0; sx < 5; ++sx) {
            goc::core::Cell* c = grid.at_mutable(static_cast<std::uint32_t>(bx * 5 + sx), static_cast<std::uint32_t>(by * 5 + sy));
            if (!c) continue;
            if (c->type == 2) { hq = c; continue; }
            c->occupied = 0;
            c->runner_gang = -1;
            c->runner_entity = 0;
        }
    EXPECT(hq && hq->premises);
    if (!hq || !hq->premises) return;
    hq->premises->owner_gang = 0;
    std::vector<std::uint8_t> bm(static_cast<std::size_t>(W * H), 0);
    bm[static_cast<std::size_t>(by * W + bx)] = 1;
    ents[boss1 - 1].attitude_fear[0] = 0;
    EXPECT_EQ(w->election_support(0, bm), 0);
    bm.assign(static_cast<std::size_t>(W * H), 0);
    bm[static_cast<std::size_t>(by * W + bx)] = 1;
    ents[boss1 - 1].attitude_fear[0] = 255;   // (106 - 255 + 256) >> 1 = 53: kept
    EXPECT_EQ(w->election_support(0, bm), 1);
}