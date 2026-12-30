// Lane PEOPLE2 (1.4, 2026-12-07),
// .
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "core/entity/person_class.h"
#include "core/map/city_gen.h"
#include "core/police/police_roll.h"
#include "core/sim/person_init.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/xtx/constants.h"
#include "data/xtx/xtx_tables.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

struct P2Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
    explicit P2Rig(const char* tag) {
        if (!assets.load(vfs)) return;
        cfg.game_root = GOC_GAME_ROOT;
        cfg.scene = "Scene1";
        const fs::path ini = fs::path(goctest::temp_fixture_dir(tag).string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        cmd = std::make_unique<goc::game::SimCommands>(world);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, *cmd});
        session = std::make_unique<goc::game::Session>(*ctx);
        ok = true;
    }
};

bool p2_env(const char* name) {
    std::size_t len = 0;   // counts the NUL; test_framework.h supplies getenv_s off MSVC
    return getenv_s(&len, nullptr, 0, name) == 0 && len > 1;
}

// The man's own team link, retail +0xC0: himself for a class-31 lieutenant, else the
// lieutenant whose team he is on (crew_leader_index1), 0 for a man on no team.
std::uint32_t p2_team_link(const World& w, std::uint32_t index1) {
    const auto& all = w.entities().all();
    if (index1 == 0 || index1 > all.size()) return 0;
    const Entity& e = all[index1 - 1];
    goc::core::GangCommands cmd{};
    for (std::size_t g = 0; g < 4; ++g) cmd[g] = w.designated_boss_index1(g);
    if (goc::core::person_class(e, index1, &cmd) == 31) return index1;
    return e.crew_leader_index1;
}

// A session World parks in the planning window at each rollover (the app policy); the runs
// here take the planning-off flow so the weeks roll.
void p2_unpark(World& w) {
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
}

void p2_probe_buys(World& w, const char* label, unsigned weeks) {
    p2_unpark(w);
    w.set_ticks_per_week(400);
    std::size_t last = 0;
    std::map<int, std::array<int, 3>> per_gang;   // total, link 0, link != settler
    const unsigned stop = w.week() + weeks;
    for (int guard = 0; w.week() < stop && guard < 400000; ++guard) {
        w.advance(0.03);   // the rollover runs in advance() (debug_run_ticks has none)
        if (w.planning()) w.begin_working_week();
        const auto& book = w.orders().buy_book();
        if (book.size() < last) last = 0;
        for (std::size_t k = last; k < book.size(); ++k) {
            const auto& b = book[k];
            const auto& all = w.entities().all();
            const int g = b.buyer_index1 && b.buyer_index1 <= all.size()
                              ? all[b.buyer_index1 - 1].gang
                              : -1;
            const std::uint32_t link = p2_team_link(w, b.buyer_index1);
            auto& c = per_gang[g];
            ++c[0];
            if (link == 0) ++c[1];
            if (link != b.settler_index1) ++c[2];
            const Entity& bu = all[b.buyer_index1 - 1];
            std::printf("  %s wk %u g%d kind %d buyer #%u (tag %u type %u crew %u) settler #%u "
                        "link #%u\n",
                        label, w.week(), g, static_cast<int>(b.order.kind), b.buyer_index1,
                        bu.raw_tag, bu.type_index, bu.crew_leader_index1, b.settler_index1, link);
        }
        last = book.size();
    }
    for (const auto& [g, c] : per_gang)
        std::printf("  %s g%d: %d book records, %d with no team link, %d settler != link\n", label,
                    g, c[0], c[1], c[2]);
}

}  // namespace

// Probe (GOC_PEOPLE2_PROBE): the Buy book hand-off 0x4C5D70 @0x4C5E74-@0x4C5E83 books on the
// buyer's +0xC0; how often the recode's buyer has none, per gang, Scene1 and a generated city.
GOC_TEST(people2_probe_buy_book_team_links) {
    if (!p2_env("GOC_PEOPLE2_PROBE")) {
        goctest::skip("  (skipped: GOC_PEOPLE2_PROBE unset)");
        return;
    }
    {
        P2Rig r("goc_people2_probe_s1");
        if (!r.ok) return;
        EXPECT(r.session->load_scene("Scene1"));
        p2_probe_buys(r.world, "Scene1", 10);
    }
    {
        P2Rig r("goc_people2_probe_gen");
        if (!r.ok) return;
        EXPECT(r.session->generate_scene(7, 1, 1, "L. Test"));
        p2_probe_buys(r.world, "gen7", 10);
    }
}

namespace {

std::optional<std::vector<goc::data::Section>> p2_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// A city off the generator with the rig's tables (the session's own inputs aside).
std::optional<goc::core::CityGenResult> p2_gen(const P2Rig& r, std::uint32_t seed, int w, int h,
                                               bool pre_v215, bool pre_v299 = false) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    static std::vector<std::string> ver, hor;
    if (ver.empty()) goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = w;
    p.height = h;
    p.ai_difficulty = 1;
    p.generator_pre_v215 = pre_v215;
    p.generator_pre_v299 = pre_v299;
    if (r.world.appearance_tables().ready()) p.person_looks = &r.world.appearance_tables();
    return goc::core::generate_city(p, *tables, nullptr, r.assets.names_dat ? &*r.assets.names_dat : nullptr,
                                    ver, hor, r.assets.game_constants ? &*r.assets.game_constants : nullptr,
                                    r.assets.chargen_table ? &*r.assets.chargen_table : nullptr);
}

bool p2_generated_constable(const Entity& e) {
    return e.kind == EntityKind::Person && e.source_section == 15 &&
           (e.raw_tag == 17 || e.raw_tag == 18);
}

// 0x666CC0 for class 17 / 18 (066/00666CC0.txt f.75-f.78): +0x0C = 4 * poolB[...] of the pool
// his face's HEAD record names (+0x24 & 0x3F); the +0x60 pose is 0 (0x516240 f.35).
bool p2_pool_b_outfit(const goc::core::PersonLookTables& t, const Entity& e) {
    const std::size_t head = e.face_bits & 0x3Fu;
    if (head >= t.heads.size()) return false;
    const int pool = t.heads[head].pool;
    if (pool < 0 || static_cast<std::size_t>(pool) >= t.pools.size()) return false;
    const auto& b = t.pools[static_cast<std::size_t>(pool)].b;
    if (e.sprite_row % 4u != 0) return false;
    return std::find(b.begin(), b.end(), static_cast<std::uint16_t>(e.sprite_row / 4u)) != b.end();
}

// 0x516240 f.38-f.118 at city+0x25BD = 1 (the else arm): +0x70 = rand % 220, +0x71 / +0x72 =
// rand % 36 + 5, the weapon from +0x70, +0x58 := +0x73; the POLICE pairs: hostility C[45] +
// rand % C[44] (a byte), fear rand % C[18] + C[19] (clamped), +0x20 = C[71] + h - f (a byte).
int p2_off_rule(const Entity& e, const goc::data::GameConstants* c) {
    int bad = 0;
    if (e.police_stats[0] >= 220) ++bad;
    for (int s = 1; s <= 2; ++s)
        if (e.police_stats[s] < 5 || e.police_stats[s] > 40) ++bad;
    if (e.police_stats[3] != goc::core::police_weapon_for(e.police_stats[0])) ++bad;
    if (e.anim_set != e.police_stats[3]) ++bad;
    const int fr = goc::data::constant_or(c, 18, 128), fb = goc::data::constant_or(c, 19, 0);
    const int sq = goc::data::constant_or(c, 71, 200);
    for (std::size_t k = 0; k < 4; ++k) {
        const int h = e.attitude_hostility[k], f = e.attitude_fear[k];
        if (f < std::max(0, fb) || f > std::min(255, fb + fr - 1)) ++bad;
        if (e.attitude_crime[k] != static_cast<std::uint8_t>((sq + h - f) & 0xFF)) ++bad;
    }
    return bad;
}

}  // namespace

// Scene1's section-5 L1 civilians keep their authored home +0x3E / +0x3F. The
// M base read 0x44CC60 takes this+62 / this+63 for every class (the weekly 0x5D1EC0 gates it).
GOC_TEST(people2_scene1_civilians_load_their_authored_home) {
    const auto secs = p2_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::map<std::uint32_t, goc::data::MobileRecord> authored;
    for (const auto& s : *secs)
        if (s.id == 5)
            for (const auto& m : goc::data::parse_section5(s.data).l1)
                if (m.tag == 16) authored[m.id] = m;
    World w;
    EXPECT(w.load(*secs));
    int civs = 0, same = 0, homed = 0, nonzero = 0;
    std::set<std::uint32_t> cells;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || e.raw_tag != 16 || e.source_section != 5) continue;
        ++civs;
        if (e.has_home) ++homed;
        if (e.home_col != 0 || e.home_row != 0) ++nonzero;
        cells.insert((static_cast<std::uint32_t>(e.home_row) << 8) | e.home_col);
        const auto it = authored.find(e.id);
        if (it != authored.end() && it->second.home_col == e.home_col &&
            it->second.home_row == e.home_row)
            ++same;
    }
    std::printf("  Scene1: %d civilians, %d as authored, %d homed, %d off (0, 0), %zu home cells\n",
                civs, same, homed, nonzero, cells.size());
    EXPECT(civs > 0);
    EXPECT_EQ(same, civs);
    EXPECT_EQ(homed, civs);
    EXPECT(nonzero > 0);
}

// Step 20 makes C[0] - [city+0x10] civilians (0x654C50 @0x655989-@0x655996),
// and city+0x10 (the civilian list city+0x04's count) is 0 there: the opening clear 0x653560
// zeroes it and nothing before step 20 lists a civilian. A small city (under 750 business
// blocks) made fewer; a pre-v215 save's regeneration still does (GOCS v215 migration).
GOC_TEST(people2_generated_city_makes_constants0_civilians) {
    P2Rig r("goc_people2_civcount");
    if (!r.ok) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int c0 = goc::data::constant_or(
        r.assets.game_constants ? &*r.assets.game_constants : nullptr,
        goc::data::GameConstants::kCiviliansInCity, 2000);
    const auto count = [](const goc::core::CityGenResult& g) {
        int n = 0;
        for (const Entity& e : g.entities)
            if (e.kind == EntityKind::Person && e.raw_tag == 16) ++n;
        return n;
    };
    for (const auto& [w, h] : {std::pair<int, int>{40, 32}, std::pair<int, int>{24, 24}}) {
        const auto now = p2_gen(r, 7, w, h, false);
        const auto old = p2_gen(r, 7, w, h, true);
        EXPECT(now.has_value() && old.has_value());
        if (!now || !old) return;
        std::printf("  %dx%d: %d civilians (C[0] %d; pre-v215 %d)\n", w, h, count(*now), c0,
                    count(*old));
        EXPECT_EQ(count(*now), c0);
        EXPECT_EQ(now->civilian_count, c0);
        EXPECT(count(*old) <= c0);
    }
    goc::core::SaveGenIdentity gi;
    gi.version = 204;
    EXPECT(goc::core::regen_pre_v215(gi));
    gi.version = 218;
    EXPECT(!goc::core::regen_pre_v215(gi));
    gi.version = 0;   // no file: a fresh start
    EXPECT(!goc::core::regen_pre_v215(gi));
}

// Each generated constable's vt+0x0C 0x516240 runs in full on the one
// stream (051/00516240.txt): the identity half (0x5D1FB0, the man bit, the male names, the
// second 0x666CC0, pool B for class 17), then the quartet by city+0x25BD, the weapon, the four
// POLICE pairs and +0x58 := +0x73; 0x56D040 sets him on the HQ door with home := its low bytes.
// A pre-v215 save's bootstrap keeps the generator's row 1620, quartet and pairs.
GOC_TEST(people2_generated_constables_run_0x516240_in_full) {
    P2Rig r("goc_people2_cops");
    if (!r.ok || !r.assets.names_dat) {
        std::printf("  (no install - skip)\n");
        return;
    }
    EXPECT(r.session->generate_scene(7, 1, 1, "L. Test"));   // the session's tables on the World
    const auto& looks = r.world.appearance_tables();
    EXPECT(looks.ready());
    const goc::data::GameConstants* k = r.assets.game_constants ? &*r.assets.game_constants : nullptr;
    struct Cop {
        std::uint16_t row;
        std::array<std::uint8_t, 4> stats;
        goc::PerGang<std::uint8_t> host, fear;
        std::uint8_t first, second, ethnic;
    };
    std::map<std::uint32_t, Cop> gen_roll, pre, now;
    std::vector<std::uint32_t> order;   // the generated force in store order
    for (const bool pre_v215 : {true, false}) {
        auto g = p2_gen(r, 7, 40, 32, false);
        EXPECT(g.has_value());
        if (!g) return;
        if (pre_v215)
            for (const Entity& e : g->entities)
                if (p2_generated_constable(e))
                    gen_roll[e.id] = Cop{e.sprite_row, e.police_stats, e.attitude_hostility,
                                         e.attitude_fear, 0, 0, 0};
        r.world.set_generated_pre_v215(pre_v215);
        EXPECT(r.world.load_generated(std::move(g->grid), std::move(g->econ), std::move(g->gangs),
                                      std::move(g->entities), g->victory));
        int cops = 0, men = 0, homed = 0, outfit = 0, off = 0;
        for (const Entity& e : r.world.entities().all()) {
            if (!p2_generated_constable(e)) continue;
            ++cops;
            if (e.gender == 1) ++men;
            if (e.has_home && e.home_col == (e.fine_col & 0xFF) && e.home_row == (e.fine_row & 0xFF))
                ++homed;
            if (p2_pool_b_outfit(looks, e)) ++outfit;
            off += p2_off_rule(e, k);
            if (pre_v215) order.push_back(e.id);
            (pre_v215 ? pre : now)[e.id] = Cop{e.sprite_row, e.police_stats, e.attitude_hostility,
                                               e.attitude_fear, e.first_name, e.second_name,
                                               e.ethnic};
        }
        std::printf("  %s: %d constables, %d men, %d homed on the HQ door, %d pool-B outfits, "
                    "%d off the 0x516240 rule\n",
                    pre_v215 ? "pre-v215" : "v215", cops, men, homed, outfit, off);
        EXPECT(cops > 0);
        EXPECT_EQ(men, cops);
        EXPECT_EQ(homed, cops);
        EXPECT_EQ(off, 0);
        if (!pre_v215) EXPECT_EQ(outfit, cops);
    }
    // The pre-v215 bootstrap keeps the generator's roll; the full init re-rolls it on the
    // stream. Each man's eleven draws now come before the next man's identity, so the first man
    // of the force rolls the same identity both ways and the rest of the force moves on.
    int pre_kept = 0, names_same = 0, rerolled = 0, row1620 = 0;
    for (const auto& [id, c] : gen_roll) {
        const auto p = pre.find(id), n = now.find(id);
        if (p == pre.end() || n == now.end()) continue;
        if (p->second.row == c.row && p->second.stats == c.stats && p->second.host == c.host &&
            p->second.fear == c.fear)
            ++pre_kept;
        if (p->second.first == n->second.first && p->second.second == n->second.second &&
            p->second.ethnic == n->second.ethnic)
            ++names_same;
        if (n->second.stats != c.stats || n->second.host != c.host) ++rerolled;
        if (p->second.row == 1620) ++row1620;
    }
    std::printf("  %zu generated: pre-v215 kept %d (row 1620 %d), same identity %d, re-rolled %d\n",
                gen_roll.size(), pre_kept, row1620, names_same, rerolled);
    EXPECT_EQ(pre_kept, static_cast<int>(gen_roll.size()));
    EXPECT_EQ(row1620, static_cast<int>(gen_roll.size()));
    EXPECT(!order.empty());
    if (!order.empty()) {
        const Cop& a = pre[order.front()];
        const Cop& b = now[order.front()];
        EXPECT(a.first == b.first && a.second == b.second && a.ethnic == b.ethnic);
    }
    EXPECT(names_same < static_cast<int>(gen_roll.size()));
    EXPECT(rerolled > 0);
}

// The top-up's man (0x56D5E0 @0x56DF04-@0x56DFA8: new(0x98) + 0x516240,
// SetPos on the HQ point, home := its low bytes @0x56DF81 / @0x56DF8B) is homed there, and his
// outfit is his own second 0x666CC0 (pool B), not a copy of a live constable's row.
GOC_TEST(people2_minted_constables_home_on_the_hq_point) {
    P2Rig r("goc_people2_mint");
    if (!r.ok) {
        std::printf("  (no install - skip)\n");
        return;
    }
    EXPECT(r.session->load_scene("Scene1"));
    p2_unpark(r.world);
    r.world.set_ticks_per_week(400);
    const auto& looks = r.world.appearance_tables();
    std::size_t first = SIZE_MAX;
    for (int guard = 0; first == SIZE_MAX && r.world.week() < 3 && guard < 200000; ++guard) {
        const auto& all = r.world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].raw_tag == 17 &&
                all[i].source_section == 0xFE) {
                first = i;
                break;
            }
        if (first == SIZE_MAX) {
            r.world.advance(0.03);   // the rollover runs in advance()
            if (r.world.planning()) r.world.begin_working_week();
        }
    }
    EXPECT(first != SIZE_MAX);
    if (first == SIZE_MAX) return;
    int minted = 0, homed = 0, outfit = 0;
    std::set<std::uint32_t> homes;
    const auto& all = r.world.entities().all();
    for (std::size_t i = first; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 17 || e.source_section != 0xFE) continue;
        ++minted;
        homes.insert((static_cast<std::uint32_t>(e.home_row) << 8) | e.home_col);
        if (e.has_home && e.home_col == (e.fine_col & 0xFF) && e.home_row == (e.fine_row & 0xFF))
            ++homed;
        if (looks.ready() && p2_pool_b_outfit(looks, e)) ++outfit;
    }
    std::printf("  Scene1 wk %u: %d minted constables, %d homed on their mint point, %zu home "
                "cell(s), %d pool-B outfits\n",
                r.world.week(), minted, homed, homes.size(), outfit);
    EXPECT(minted > 0);
    EXPECT_EQ(homed, minted);
    EXPECT_EQ(static_cast<int>(homes.size()), 1);
    if (looks.ready()) EXPECT_EQ(outfit, minted);
}

// The order done path 0x4C5D70 hands a Buy / Donate record to the man's
// +0xC0 (@0x4C5E74-@0x4C5E83, `mov ecx, [esi+0C0h]; test ecx, ecx; jz` past 0x402040 ->
// 0x495770): a team man books on his lieutenant, a class-31 lieutenant on himself, and a man on
// no team (the command included) books nothing. Scene1's people, straight through the door.
GOC_TEST(people2_buy_book_hands_off_to_the_team_link) {
    const auto secs = p2_sections("Scene1");
    if (!secs) {
        std::printf("  (no install - skip)\n");
        return;
    }
    World w;
    EXPECT(w.load(*secs));
    const auto& all = w.entities().all();
    goc::core::GangCommands cmd{};
    for (std::size_t g = 0; g < 4; ++g) cmd[g] = w.designated_boss_index1(g);
    std::uint32_t member = 0, lieutenant = 0, loner = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        if (e.kind != EntityKind::Person || e.gang < 0 || !e.alive) continue;
        const int cls = goc::core::person_class(e, i1, &cmd);
        if (!lieutenant && cls == 31) lieutenant = i1;
        if (!member && (cls == 28 || cls == 29) && e.crew_leader_index1 != 0) member = i1;
        if (!loner && cls == 29 && e.crew_leader_index1 == 0) loner = i1;
    }
    const std::uint32_t boss = cmd[0];
    std::printf("  Scene1: member #%u (lieutenant #%u), lieutenant #%u, no-team hood #%u, boss #%u\n",
                member, member ? all[member - 1].crew_leader_index1 : 0, lieutenant, loner, boss);
    EXPECT(member != 0 && lieutenant != 0 && boss != 0);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BuyPremises;
    o.set_phase(4);
    auto& orders = w.orders();
    const std::size_t n0 = orders.buy_book().size();
    EXPECT(orders.book_on_team(member, o, "buy"));
    EXPECT(orders.book_on_team(lieutenant, o, "buy"));
    EXPECT(!orders.book_on_team(boss, o, "buy"));
    if (loner) EXPECT(!orders.book_on_team(loner, o, "buy"));
    const auto& book = orders.buy_book();
    EXPECT_EQ(book.size(), n0 + 2);
    if (book.size() == n0 + 2) {
        EXPECT_EQ(book[n0].settler_index1, all[member - 1].crew_leader_index1);
        EXPECT_EQ(book[n0].buyer_index1, member);
        EXPECT_EQ(book[n0 + 1].settler_index1, lieutenant);
    }
}

GOC_TEST(people2_lawyer_plan_precedes_life_gate_and_car_unlinks_on_die) {
    const auto secs = p2_sections("Scene1");
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    auto& store = w.entities_mutable();
    auto& all = store.all_mutable();
    std::size_t man = all.size(), car = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 16 && all[i].alive) man = i;
        if (all[i].kind == EntityKind::Vehicle && all[i].alive && !all[i].driver_index1) car = i;
    }
    EXPECT(man < all.size() && car < all.size());
    if (man == all.size() || car == all.size()) return;
    Entity& p = all[man];
    p.raw_tag = 27;
    p.gang = 0;
    p.no_employer = false;
    p.custody = true;
    p.aboard = true;
    p.vehicle_index1 = static_cast<std::uint32_t>(car + 1);
    all[car].car_holder1 = all[car].driver_index1 = static_cast<std::uint32_t>(man + 1);
    const auto before = w.week_plan(0).entries.size();
    w.plan_append(0, man, {});
    EXPECT_EQ(w.week_plan(0).entries.size(), before + 1);
    goc::core::DefaultRng rng;
    EXPECT(!w.orders().die(man, store, rng));
    EXPECT_EQ(w.week_plan(0).entries.size(), before);
    EXPECT(p.aboard && p.alive && all[car].car_holder1 == man + 1);
    p.custody = false;
    EXPECT(w.orders().die(man, store, rng));
    EXPECT(!all[man].aboard && all[man].vehicle_index1 == 0);
    EXPECT(!all[car].driver_index1 && !all[car].car_holder1);
}

GOC_TEST(people2_crew_draws_include_typed_skills_and_keep_old_replay) {
    P2Rig r("people2_crew");
    if (!r.ok || !r.assets.chargen_table) return;
    goc::core::Msvc1998Rng actual(7), expected(7);
    goc::core::PersonInitCtx ctx{actual};
    ctx.chargen = &*r.assets.chargen_table;
    Entity hood;
    for (int row : {10, -1}) {
        goc::core::hood_chargen_fill(hood, ctx, row);
        for (int i = 0; i < (row < 0 ? 12 : 11); ++i) (void)expected.next_u32();
        EXPECT_EQ(actual.next_u32(), expected.next_u32());
    }
    const auto now = p2_gen(r, 7, 40, 32, false);
    const auto old = p2_gen(r, 7, 40, 32, false, true);
    EXPECT(now && old);
    if (!now || !old) return;
    int fixed = 0, differences = 0;
    for (std::size_t i = 0; i < now->entities.size() && i < old->entities.size(); ++i) {
        const auto& man = now->entities[i];
        const auto& legacy = old->entities[i];
        if (man.raw_tag != 28 || man.type_index != 31) continue;
        EXPECT_EQ(legacy.id, man.id);
        // 0x5330C0 now consumes gameplay draws before HQ selection.
        // 0x6D8D10 registers each roster at its own replay's office.
        EXPECT_EQ(man.gang, legacy.gang);
        const auto g = static_cast<std::size_t>(man.gang);
        EXPECT(g < now->gangs.size() && g < old->gangs.size());
        if (g >= now->gangs.size() || g >= old->gangs.size()) return;
        EXPECT_EQ(man.fine_col, now->gangs[g].hq_col);
        EXPECT_EQ(man.fine_row, now->gangs[g].hq_row);
        EXPECT_EQ(legacy.fine_col, old->gangs[g].hq_col);
        EXPECT_EQ(legacy.fine_row, old->gangs[g].hq_row);
        EXPECT(man.gender == 1 && man.intelligence == 160);
        EXPECT(man.stealth == 35 && man.intimidation == 20 && man.firearms == 32);
        EXPECT(man.loyalty >= 64 && man.loyalty <= 191);
        if (man.loyalty != legacy.loyalty || man.ethnic != legacy.ethnic) ++differences;
        ++fixed;
    }
    EXPECT(fixed > 0 && differences > 0);
}
