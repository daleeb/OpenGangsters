// L29 (people_ai): people_ai-17 / people_ai-18 items.
//   0x4C9A60 case 20 files its 0x481000 Msg_SeenSomeone for the human looker (part B)
//   0x6566A0 band tail: HQ fronts (class-28 hosts) are not seeded
//   0x6D8D10 f.35 vt+0x9C: the roster men's +0x20 refreshed at the HQ block
//   0x6CBE10 named arm needs a forename; 0x46C010 names every gang
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::TelegramKind;

struct GenFix {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

GenFix& genfix() {
    static GenFix f = [] {
        GenFix x;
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
        x.ok = true;
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> gen_with(goc::core::CityGenParams p) {
    GenFix& f = genfix();
    if (!f.ok) return std::nullopt;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                    f.names ? &*f.names : nullptr, f.ver_pool, f.hor_pool,
                                    nullptr);
}

std::optional<goc::core::CityGenResult> gen(std::uint32_t seed) {
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    return gen_with(p);
}

// ---- fixture (the pattern) ---------------------------------------------
std::optional<goc::core::World> scene1() {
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

std::vector<goc::core::GangDef>& gangs_of(goc::core::World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}
std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

struct Pair {
    std::optional<goc::core::World> w;
    std::size_t g0 = SIZE_MAX, g1 = SIZE_MAX, looker = SIZE_MAX, sender = SIZE_MAX;
    bool ok = false;
};

Pair make_pair_fixture() {
    Pair f;
    f.w = scene1();
    if (!f.w) return f;
    auto& w = *f.w;
    w.debug_run_ticks(0);
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (!w.gangs()[g].active) continue;
        if (f.g0 == SIZE_MAX) f.g0 = g;
        else if (f.g1 == SIZE_MAX) f.g1 = g;
    }
    if (f.g1 == SIZE_MAX) return f;
    auto& all = people_of(w);
    const auto first_of = [&](std::size_t g) {
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].gang == static_cast<int>(g) &&
                all[i].raw_tag == 28 && all[i].alive)
                return i;
        return SIZE_MAX;
    };
    f.looker = first_of(f.g0);
    f.sender = first_of(f.g1);
    if (f.looker == SIZE_MAX || f.sender == SIZE_MAX) return f;
    // two cells apart on the sender's cell; custody drops everybody else's interference
    Entity& s = all[f.sender];
    Entity& l = all[f.looker];
    l.fine_col = static_cast<std::uint16_t>(s.fine_col + 2);
    l.fine_row = s.fine_row;
    l.sub_x = l.sub_y = 48;
    l.aboard = false;
    l.custody = false;
    l.arrested = false;
    s.aboard = false;
    s.custody = false;
    l.crew_leader_index1 = 0;
    s.crew_leader_index1 = 0;
    l.intelligence = 255;   // 255 + h % 64 > 0 always passes the roll
    s.stealth = 0;
    w.orders().clear(f.looker);
    w.orders().clear(f.sender);
    f.ok = true;
    return f;
}

int seen_rival_raw(goc::core::World& w) {
    int n = 0;
    for (const auto& ev : w.telegram_feed().raw())
        if (ev.kind == TelegramKind::SeenRival) ++n;
    return n;
}

}  // namespace

// Part B: 0x4C9A60 case 20 @0x4CA446 files 0x481000 (reporter = the looker, the SEEN man's
// street) before the book node 0x4386E0.
GOC_TEST(w51_215_order_end_sighting_files_seen_rival) {
    Pair f = make_pair_fixture();
    if (!f.ok) { std::printf("  [skip] no install / fixture\n"); return; }
    auto& w = *f.w;
    for (std::size_t g = 0; g < gangs_of(w).size(); ++g) gangs_of(w)[g].human = (g == f.g0);
    w.telegram_feed().raw().clear();
    w.orders().clear_seen_rival_log();
    goc::core::EndedOrder eo;
    eo.entity_index = static_cast<std::uint32_t>(f.sender);
    eo.kind = static_cast<goc::core::OrderKind>(0x15);
    w.debug_street_look_order_ended(eo);
    EXPECT_EQ(seen_rival_raw(w), 1);
    const Entity& s = w.entities().all()[f.sender];
    for (const auto& ev : w.telegram_feed().raw()) {
        if (ev.kind != TelegramKind::SeenRival) continue;
        EXPECT_EQ(ev.reporter_index1, static_cast<std::uint32_t>(f.looker) + 1);
        EXPECT_EQ(ev.seen_index1, static_cast<std::uint32_t>(f.sender) + 1);
        EXPECT_EQ(static_cast<int>(ev.seen_gang), s.gang);
        EXPECT_EQ(ev.cell_c, s.fine_col);
        EXPECT_EQ(ev.cell_r, s.fine_row);
    }
    EXPECT_EQ(static_cast<int>(w.orders().seen_rival_log().size()), 1);   // the book node as before
}

// An AI looker's 0x481000 copy goes to an inbox nobody reads (1d): no human telegram.
GOC_TEST(w51_215_ai_looker_files_no_human_telegram) {
    Pair f = make_pair_fixture();
    if (!f.ok) { std::printf("  [skip] no install / fixture\n"); return; }
    auto& w = *f.w;
    for (std::size_t g = 0; g < gangs_of(w).size(); ++g) gangs_of(w)[g].human = false;
    w.telegram_feed().raw().clear();
    goc::core::EndedOrder eo;
    eo.entity_index = static_cast<std::uint32_t>(f.sender);
    eo.kind = static_cast<goc::core::OrderKind>(0x15);
    w.debug_street_look_order_ended(eo);
    EXPECT_EQ(seen_rival_raw(w), 0);
}

// 0x6566A0's band tail runs over class-15 occupiers only; every front is a class-28 host
// (f.428-f.431, f.588) by the time a gang's tail runs, so its staging bytes survive.
GOC_TEST(w51_219_band_tail_skips_hq_fronts) {
    if (!genfix().ok) { std::printf("  [skip] no install\n"); return; }
    int fronts = 0, bad = 0;
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        // merge-168 re-pin: the 96..159 staging is the pre-v277 step-28 fixup's (96 + rand % 64,
        // a migration, not retail). On the v277 generator the keepers are the builders' 0x5A2CD0
        // rolls, whose range is not a marker, so the skip rule is read on the pre-v277
        // generator, where a byte outside 96..159 can only be the tail's write.
        goc::core::CityGenParams gp;
        gp.seed = seed;
        gp.width = 40;
        gp.height = 32;
        gp.generator_pre_v277 = true;
        auto r = gen_with(gp);
        if (!r) continue;
        std::vector<std::uint8_t> churned(r->grid.cells().size(), 0);
        for (std::uint32_t ci : r->grid.churn_log())
            if (ci < churned.size()) churned[ci] = 1;
        for (const auto& c : r->grid.cells()) {
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.runner_gang < 0) continue;
            if (churned[r->grid.cell_index_of(c)]) continue;
            ++fronts;
            // gang k's tail runs after fronts 0..k exist: slots k >= the front's gang keep staging
            for (std::size_t g = static_cast<std::size_t>(c.runner_gang); g < 4; ++g)
                if (c.occ_hostility[g] < 96 || c.occ_hostility[g] > 159 || c.occ_fear[g] < 96 ||
                    c.occ_fear[g] > 159)
                    ++bad;
        }
    }
    std::printf("  %d front cells, %d bytes off the 96..159 staging\n", fronts, bad);
    EXPECT(fronts > 0);
    EXPECT_EQ(bad, 0);
}

// The pre-v165 generator still seeds the fronts (band 0 for the gang's own: hostility < 50).
GOC_TEST(w51_219_pre_v165_generator_seeds_the_fronts) {
    if (!genfix().ok) { std::printf("  [skip] no install\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 1;
    p.width = 40;
    p.height = 32;
    p.generator_pre_v165 = true;
    auto r = gen_with(p);
    EXPECT(r.has_value());
    if (!r) return;
    int own_band0 = 0;
    for (const auto& c : r->grid.cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.runner_gang < 0) continue;
        if (c.occ_hostility[static_cast<std::size_t>(c.runner_gang)] < 50) ++own_band0;
    }
    EXPECT(own_band0 > 0);
}

// The hire register's vt+0x9C leaves +0x20[k] = base + h - f + (turf_k(HQ block) ? 0 : 20),
// with the final pairs; a gang's own HQ block holds its claim (no +20), the others' do not.
GOC_TEST(w51_220_roster_crime_byte_refreshed_at_hq) {
    if (!genfix().ok) { std::printf("  [skip] no install\n"); return; }
    const int hood_base = 100;   // Constants[69] stock
    int checked = 0, own = 0, bad = 0;
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        auto r = gen(seed);
        if (!r) continue;
        for (const Entity& e : r->entities) {
            if (e.kind != EntityKind::Person || e.gang < 0 || e.gang >= 4) continue;
            int base;
            if (e.raw_tag == 28 && e.type_index == 31) base = 10;       // v74 (0x49B4A0)
            else if (e.raw_tag == 29) base = hood_base;                  // v73 / crew (0x6F9720)
            else continue;
            const auto& gd = r->gangs[static_cast<std::size_t>(e.gang)];
            const auto* cl = r->grid.block_claims(static_cast<std::uint32_t>(gd.hq_col) / 5u,
                                                  static_cast<std::uint32_t>(gd.hq_row) / 5u);
            if (!cl) continue;
            for (std::size_t k = 0; k < 4; ++k) {
                const bool turf = (*cl)[k] > 0;
                const int want = (base + e.attitude_hostility[k] - e.attitude_fear[k] +
                                  (turf ? 0 : 20)) & 0xFF;
                ++checked;
                if (static_cast<std::size_t>(e.gang) == k) {
                    ++own;
                    if (!turf) ++bad;   // the HQ block carries its own gang's claim
                }
                if (e.attitude_crime[k] != want) ++bad;
            }
        }
    }
    std::printf("  %d bytes checked (%d toward the own gang), bad %d\n", checked, own, bad);
    EXPECT(checked > 0);
    EXPECT(own > 0);
    EXPECT_EQ(bad, 0);
}

// The forename decides the named arm; the gang is named by 0x46C010 from the command's
// strings, not by params.player_name.
GOC_TEST(w51_221_gang_name_from_blob_strings) {
    if (!genfix().ok) { std::printf("  [skip] no install\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    p.player_name = "Something Else";
    p.leader.first = "Louie";
    p.leader.last = "Hothouse";
    auto r = gen_with(p);
    EXPECT(r.has_value());
    if (!r) return;
    EXPECT_EQ(r->gangs[0].name, std::string("L. Hothouse"));
    bool named = false;
    for (const Entity& e : r->entities)
        if (e.raw_tag == 31 && e.gang == 0) named = e.name_first == "Louie" && e.name_last == "Hothouse";
    EXPECT(named);
}

// 0x6CBE10 f.134: strlen(a2 + 33) == 0 -> the else arm rolls the strings; the surname alone is rolled.
GOC_TEST(w51_221_surname_only_blob_is_rolled) {
    if (!genfix().ok) { std::printf("  [skip] no install\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    p.leader.last = "Hothouse";
    auto r = gen_with(p);
    EXPECT(r.has_value());
    if (!r) return;
    const Entity* cmd = nullptr;
    for (const Entity& e : r->entities)
        if (e.raw_tag == 31 && e.gang == 0) cmd = &e;
    EXPECT(cmd != nullptr);
    if (!cmd) return;
    EXPECT(cmd->name_first.empty());
    EXPECT(cmd->name_last.empty());
    goc::core::PersonName pn;
    const goc::data::NamesDat* names = genfix().names ? &*genfix().names : nullptr;
    EXPECT(goc::core::person_name_parts(names, *cmd, pn));
    const std::string want = pn.first.empty() ? std::string() : std::string(1, pn.first[0]) + ". " + pn.sur;
    EXPECT_EQ(r->gangs[0].name, want);
}

// The pre-v165 generator (an older "New City #seed" save) keeps naming gang 0 by player_name.
GOC_TEST(w51_221_pre_v165_keeps_the_player_name) {
    if (!genfix().ok) { std::printf("  [skip] no install\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    p.player_name = "Louie Hothouse";
    p.generator_pre_v165 = true;
    auto r = gen_with(p);
    EXPECT(r.has_value());
    if (r) EXPECT_EQ(r->gangs[0].name, std::string("Louie Hothouse"));
}
