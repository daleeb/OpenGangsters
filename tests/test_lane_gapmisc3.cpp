// Lane GAPMISC round 3: the newspaper orgs' block sets of a generated city (0x654C50 step 18,
// 0x401CC1 / 0x6EFB60), the +0x1DC list order of the F.B.I. laundering raid's walk (0x4F6220 @0x4F6311)
// and the new F.B.I. head's identity roll (0x4F3CE0).
#include <algorithm>
#include <array>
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
#include "core/move/reporter_patrol.h"
#include "core/police/justice.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;
using namespace goc::core;

struct G3Gen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

G3Gen& g3_gen() {
    static G3Gen f = [] {
        G3Gen x;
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

// . 0x654C50 step 18 gives each newspaper org (POI order, v249 = 0..3) its
// +0xBC block set: cleared (0x40234C -> 0x411F40, @0x6555E2), then one quadrant of the city set bit by
// bit (0x405420 -> 0x411E80, @0x6556AA) - case 0 x [0, W/2) y [0, H/2), 1 x [W/2, W) y [0, H/2),
// 2 x [W/2, W) y [H/2, H), 3 x [0, W/2) y [H/2, H) (@0x6555FA-@0x655688). 0x6EFB60 asks only
// 0x401CC1 on +0xBC (no fallback): a crime goes to the first org whose set holds its block.
GOC_TEST(gapmisc3_generated_orgs_each_hold_one_quadrant_and_take_its_crimes) {
    G3Gen& f = g3_gen();
    if (!f.ok) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 777u;
    p.ai_difficulty = 1;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                      f.ver_pool, f.hor_pool, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    const auto rolls = r->press_orgs;
    World w;
    w.set_names(&*f.names);
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory, nullptr, nullptr, nullptr, nullptr,
                            &rolls));
    EXPECT(w.grid() != nullptr);
    if (!w.grid()) return;
    const int W = static_cast<int>(w.grid()->width()), H = static_cast<int>(w.grid()->height());
    const auto& orgs = w.reporters().orgs();
    EXPECT_EQ(orgs.size(), std::size_t{4});
    EXPECT_EQ(rolls.size(), std::size_t{4});
    int seen_quadrants = 0;
    for (std::size_t oi = 0; oi < orgs.size() && oi < w.newspaper_orgs().size(); ++oi) {
        const auto& no = w.newspaper_orgs()[oi];
        int k = -1;
        for (std::size_t j = 0; j < rolls.size(); ++j)
            if (rolls[j].bx == no.office_col / 5 && rolls[j].by == no.office_row / 5)
                k = static_cast<int>(j);
        EXPECT(k >= 0);
        if (k < 0) continue;
        seen_quadrants |= 1 << k;
        const int x0 = (k == 1 || k == 2) ? W >> 1 : 0, x1 = (k == 0 || k == 3) ? W >> 1 : W;
        const int y0 = k >= 2 ? H >> 1 : 0, y1 = k <= 1 ? H >> 1 : H;
        EXPECT_EQ(orgs[oi].w, static_cast<std::uint32_t>(W));
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const bool in = x >= x0 && x < x1 && y >= y0 && y < y1;
                EXPECT_EQ(orgs[oi].covers(x, y), in);
            }
    }
    EXPECT_EQ(seen_quadrants, 15);
    // A crime far from its quadrant's office still goes to the org that holds its block (the nearest
    // office took it before), and every block is one org's.
    auto& rp = w.reporters_mutable();
    for (std::size_t oi = 0; oi < rp.orgs().size(); ++oi) {
        const auto& no = w.newspaper_orgs()[oi];
        // the block of the opposite corner of the org's own quadrant
        int k = 0;
        for (std::size_t j = 0; j < rolls.size(); ++j)
            if (rolls[j].bx == no.office_col / 5 && rolls[j].by == no.office_row / 5)
                k = static_cast<int>(j);
        const int bx = (k == 1 || k == 2) ? W - 1 : 0;
        const int by = k >= 2 ? H - 1 : 0;
        const std::size_t before = rp.orgs()[oi].queue.size();
        EXPECT(rp.report_crime(0x17, static_cast<std::uint16_t>(bx * 5 + 2),
                               static_cast<std::uint16_t>(by * 5 + 2)));
        EXPECT_EQ(rp.orgs()[oi].queue.size(), before + 1);
    }
    // A crime kind outside 0x17..0x1C, and a block no org holds (an org gone), file nothing.
    rp.orgs_mutable()[0].gone = true;
    std::size_t total = 0;
    for (const auto& o : rp.orgs()) total += o.queue.size();
    const int k0 = [&] {
        for (std::size_t j = 0; j < rolls.size(); ++j)
            if (rolls[j].bx == w.newspaper_orgs()[0].office_col / 5 &&
                rolls[j].by == w.newspaper_orgs()[0].office_row / 5)
                return static_cast<int>(j);
        return 0;
    }();
    const int ux = (k0 == 1 || k0 == 2) ? W - 1 : 0, uy = k0 >= 2 ? H - 1 : 0;
    EXPECT(!rp.report_crime(0x17, static_cast<std::uint16_t>(ux * 5 + 2),
                            static_cast<std::uint16_t>(uy * 5 + 2)));
    std::size_t after = 0;
    for (const auto& o : rp.orgs()) after += o.queue.size();
    EXPECT_EQ(after, total);
}

// The F.B.I. head's new name (0x4F3CE0 @0x4F3CE4-@0x4F3D3B): the replacement head's
// opening is the chief's 0x56D040 sequence (0x5D1FB0, the man bit, 0x58DD20 on city+0x1210,
// 0x666CC0), not one stand-in draw: his identity carries the rolled look (face word / appearance row).
GOC_TEST(gapmisc3_new_fbi_head_takes_the_rolled_identity_0x4F3CE0) {
    G3Gen& f = g3_gen();
    if (!f.ok) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 778u;
    p.ai_difficulty = 1;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                      f.ver_pool, f.hor_pool, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    const auto rolls = r->press_orgs;
    World w;
    w.set_names(&*f.names);
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory, nullptr, nullptr, nullptr, nullptr,
                            &rolls));
    w.replace_chief(1);
    const World::OfficialPerson hd = w.official_person(World::kOfficialFbiHead);
    EXPECT(hd.face_bits != 0 || hd.sprite_row != 0);
    EXPECT_EQ(hd.female, 0);   // +0x28 &= ~1: the man
    std::string first, sur;
    EXPECT(w.official_name(World::kOfficialFbiHead, first, sur));
    EXPECT(!first.empty() && !sur.empty());
}

namespace {

std::optional<World> g3_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(w);
    return w;
}

std::size_t g3_gangster(const World& w, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang == gang)
            return i;
    return SIZE_MAX;
}

CrimeEvent g3_solved(std::uint32_t serial, std::size_t man) {
    CrimeEvent c;
    c.serial = serial;
    c.order_type = 0x1A;
    c.owner = 0;
    c.state = CrimeState::Solved;
    c.gang = 1;
    c.suspicion = 500;
    c.grace = 5;
    c.suspects = {static_cast<std::uint32_t>(man) + 1};
    return c;
}

}  // namespace

// . 0x723FC0 case 4 (LABEL_31-LABEL_51) seats each juror as `rand(0x236) % count`
// over city+0x27C and a forward walk to the first one whose +0x24 bit 0x8000 is clear (0x723C40 sets
// it); that list is the class-15 keepers (0x5A1580's class byte, the shop / kitchen builders append,
// 0x5A3A70 unlinks). The jury is 12 keepers' cells, never a civilian, and a keeper seated on one case
// is busy for the next; its hostility toward the gang is the keeper's +0x18 (0x5A2AB0).
GOC_TEST(gapmisc3_jury_is_seated_from_the_keepers_and_a_busy_keeper_is_skipped) {
    auto w = g3_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->justice().set_grid(w->grid());
    const std::vector<std::uint32_t> pool = w->justice().juror_pool();
    EXPECT(pool.size() > 24);
    for (const std::uint32_t ref : pool) {
        EXPECT(ref >= 1 && ref <= w->grid()->cells().size());
        const Cell& c = w->grid()->cells()[ref - 1];
        EXPECT(c.occupied != 0 && keeper_is_class15(c));
    }
    const std::size_t man1 = g3_gangster(*w, 1), man2 = g3_gangster(*w, 2);
    EXPECT(man1 != SIZE_MAX && man2 != SIZE_MAX);
    if (man1 == SIZE_MAX || man2 == SIZE_MAX) return;
    w->justice().crimes_mutable().push_back(g3_solved(990101, man1));
    w->justice().crimes_mutable().push_back(g3_solved(990102, man2));
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<GangDef>&>(w->gangs());
    DefaultRng rng(31);
    w->justice().weekly_tick(ents, &gangs, rng);
    std::vector<std::uint32_t> a, b;
    for (const CrimeEvent& c : w->justice().crimes()) {
        if (c.serial == 990101) a = c.jurors;
        if (c.serial == 990102) b = c.jurors;
    }
    EXPECT_EQ(a.size(), std::size_t{12});
    EXPECT_EQ(b.size(), std::size_t{12});
    for (const std::uint32_t ref : a) {
        EXPECT(std::find(pool.begin(), pool.end(), ref) != pool.end());
        EXPECT(std::find(b.begin(), b.end(), ref) == b.end());   // bit 0x8000: busy on the first case
    }
    for (const std::uint32_t ref : b) EXPECT(std::find(pool.begin(), pool.end(), ref) != pool.end());
}

// 0x5A2AB0(g) on the juror is the keeper's +0x18[g]; 0 for g >= 4 (a gangless suspect).
GOC_TEST(gapmisc3_juror_hostility_is_the_keepers_0x18_toward_the_gang) {
    auto w = g3_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->justice().set_grid(w->grid());
    const std::vector<std::uint32_t> pool = w->justice().juror_pool();
    EXPECT(!pool.empty());
    if (pool.empty()) return;
    auto& cells = const_cast<CityGrid*>(w->grid())->cells_mutable();
    cells[pool[0] - 1].occ_hostility[2] = 201;
    EXPECT_EQ(w->justice().juror_hostility(pool[0], 2), 201);
    EXPECT_EQ(w->justice().juror_hostility(pool[0], 4), 0);
    EXPECT_EQ(w->justice().juror_hostility(pool[0], -1), 0);
}

// 0x724770 (the crime weekly's list upkeep): a juror whose object is no longer a normal one leaves
// the jury (his 0x8000 cleared). A keeper that was killed (his cell no longer holds one) is gone.
GOC_TEST(gapmisc3_a_keeper_who_is_gone_leaves_the_jury_at_the_weekly) {
    auto w = g3_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->justice().set_grid(w->grid());
    const std::vector<std::uint32_t> pool = w->justice().juror_pool();
    EXPECT(pool.size() > 13);
    if (pool.size() <= 13) return;
    const std::size_t man = g3_gangster(*w, 1);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    CrimeEvent c = g3_solved(990103, man);
    c.jurors.assign(pool.begin(), pool.begin() + 11);   // 11 seated: the next weekly seats the 12th
    w->justice().crimes_mutable().push_back(c);
    const_cast<CityGrid*>(w->grid())->cells_mutable()[pool[3] - 1].occupied = 0;   // his keeper is dead
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<GangDef>&>(w->gangs());
    DefaultRng rng(32);
    w->justice().weekly_tick(ents, &gangs, rng);
    for (const CrimeEvent& k : w->justice().crimes())
        if (k.serial == 990103) {
            EXPECT(std::find(k.jurors.begin(), k.jurors.end(), pool[3]) == k.jurors.end());
            EXPECT_EQ(k.jurors.size(), std::size_t{12});   // re-seated from the keepers that are left
        }
}
