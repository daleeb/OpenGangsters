// The replacement and generated police roll their stat
// quartet, weapon and attitudes as retail's constable randomizer vt+0x0C 0x516240 does (the
// sergeant's 0x743C70 calls it): +0x70 by the AI difficulty city+0x25BD (0: % 192, 2:
// |rand| & 0xFF, else % 220), the weapon +0x73 from it (>= 0x9F rifle 1, >= 0x3F shotgun 2,
// else pistol 9), +0x71 / +0x72, four {hostility, fear, +0x20} and +0x58 := +0x73 (PT8).
// PT10.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_gen.h"
#include "core/police/police_roll.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/constants.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"
#include "util/png.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool pt10_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& pt10_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

const goc::data::GameConstants* pt10_constants() {
    static const auto c =
        goc::data::GameConstants::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    return c ? &*c : nullptr;
}

bool pt10_police(const Entity& e) {
    return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20;
}

// The difficulty's +0x71 / +0x72 range and +0x70 modulus (0x516240).
struct Pt10Band {
    int melee_mod, lo, hi;
};
Pt10Band pt10_band(int d) {
    if (d == 0) return {192, 5, 30};
    if (d == 2) return {256, 15, 55};
    return {220, 5, 40};
}

// One man's checks against the roll's shape. `attitudes`: the attitude bytes are the roll's
// (a fresh generator man; the Scene1 replacements meet the rollover's attitude passes).
int pt10_bad_man(const Entity& e, int d, bool attitudes) {
    const Pt10Band b = pt10_band(d);
    int bad = 0;
    if (e.police_stats[0] >= b.melee_mod) ++bad;
    if (e.police_stats[3] != goc::core::police_weapon_for(e.police_stats[0])) ++bad;
    for (int s : {1, 2})
        if (e.police_stats[s] < b.lo || e.police_stats[s] > b.hi) ++bad;
    if (e.anim_set != e.police_stats[3]) ++bad;
    if (attitudes)
        for (std::size_t k = 0; k < 4; ++k) {
            const int h = e.attitude_hostility[k], f = e.attitude_fear[k];
            if (f > 127) ++bad;   // POLICE_FEAR 128 / 0
            const int crime = e.raw_tag == 18 ? (h - f - 6) & 0xFF : (200 + h - f) & 0xFF;
            if (e.attitude_crime[k] != crime) ++bad;
        }
    return bad;
}

}  // namespace

// The draw order: three draws for the quartet, then {hostility, fear} for k = 0..3, eleven in
// all; a scripted source pins each byte to its draw (difficulty 0, the stock constants:
// POLICE_HOSTILITY 256 / 0, POLICE_FEAR 128 / 0, POLICE_SQUEAL_BASE 200).
GOC_TEST(pt10_roll_draw_order_and_bytes) {
    const std::array<std::uint32_t, 11> script{100, 7, 8, 300, 5, 1, 200, 255, 127, 0, 129};
    std::size_t at = 0;
    const auto next = [&]() { return script[at++ % script.size()]; };
    Entity e;
    e.raw_tag = 17;
    goc::core::roll_police_officer(e, 0, nullptr, false, next, next, goc::GangSlots{});
    EXPECT_EQ(static_cast<int>(at), 11);
    EXPECT_EQ(static_cast<int>(e.police_stats[0]), 100);   // 100 % 192
    EXPECT_EQ(static_cast<int>(e.police_stats[3]), 2);     // 0x3F <= 100 < 0x9F: shotgun
    EXPECT_EQ(static_cast<int>(e.police_stats[1]), 12);    // 7 % 26 + 5
    EXPECT_EQ(static_cast<int>(e.police_stats[2]), 13);    // 8 % 26 + 5
    EXPECT_EQ(static_cast<int>(e.anim_set), 2);            // +0x58 := +0x73
    const std::array<int, 4> h{44, 1, 255, 0}, f{5, 72, 127, 1};
    for (std::size_t k = 0; k < 4; ++k) {
        EXPECT_EQ(static_cast<int>(e.attitude_hostility[k]), h[k]);
        EXPECT_EQ(static_cast<int>(e.attitude_fear[k]), f[k]);
        EXPECT_EQ(static_cast<int>(e.attitude_crime[k]), (200 + h[k] - f[k]) & 0xFF);
    }
    // The sergeant's vt+0x78 0x74A900: hostility - fear - 6.
    at = 0;
    Entity s;
    s.raw_tag = 18;
    goc::core::roll_police_officer(s, 0, nullptr, true, next, next, goc::GangSlots{});
    for (std::size_t k = 0; k < 4; ++k)
        EXPECT_EQ(static_cast<int>(s.attitude_crime[k]), (h[k] - f[k] - 6) & 0xFF);
    // Difficulty 2: |rand| & 0xFF, then % 41 + 15; 1 and 3: % 220, % 36 + 5.
    at = 0;
    Entity d2;
    goc::core::roll_police_officer(d2, 2, nullptr, false, next, next, goc::GangSlots{});
    EXPECT_EQ(static_cast<int>(d2.police_stats[0]), 100);
    EXPECT_EQ(static_cast<int>(d2.police_stats[1]), 22);   // 7 % 41 + 15
    for (int d : {1, 3}) {
        const std::array<std::uint32_t, 3> hi{219, 40, 35};
        std::size_t j = 0;
        const auto n2 = [&]() { return j < 3 ? hi[j++] : 0u; };
        Entity x;
        goc::core::roll_police_officer(x, d, nullptr, false, n2, n2, goc::GangSlots{});
        EXPECT_EQ(static_cast<int>(x.police_stats[0]), 219);
        EXPECT_EQ(static_cast<int>(x.police_stats[3]), 1);   // >= 0x9F: rifle
        EXPECT_EQ(static_cast<int>(x.police_stats[1]), 9);   // 40 % 36 + 5
        EXPECT_EQ(static_cast<int>(x.police_stats[2]), 40);  // 35 % 36 + 5
    }
}

// The distribution over many draws per difficulty: the weapon shares are retail's exact
// fractions of the +0x70 range (difficulty 0: 63 / 96 / 33 of 192; 1 and 3: 63 / 96 / 61 of
// 220; 2: 63 / 96 / 97 of 256), on the retail LCG clone (sub_712500) and on the engine stream.
GOC_TEST(pt10_roll_distribution_per_difficulty) {
    const auto* c = pt10_constants();
    constexpr int kN = 60000;
    for (int engine = 0; engine < 2; ++engine) {
        for (int d = 0; d <= 3; ++d) {
            goc::core::Msvc1998Rng lcg(20261129u + static_cast<std::uint32_t>(d));
            goc::core::DefaultRng xs(20261129u + static_cast<std::uint32_t>(d));
            goc::core::IRng& rng = engine == 0 ? static_cast<goc::core::IRng&>(lcg) : xs;
            const auto next = [&rng]() { return rng.next_u32(); };
            std::map<int, int> weapons;
            int bad = 0;
            for (int i = 0; i < kN; ++i) {
                Entity e;
                e.raw_tag = static_cast<std::uint8_t>(i % 50 == 0 ? 18 : 17);
                goc::core::roll_police_officer(e, d, c, e.raw_tag == 18, next, next, goc::GangSlots{});
                ++weapons[e.police_stats[3]];
                bad += pt10_bad_man(e, d, true);
            }
            const double m = pt10_band(d).melee_mod;
            const double want[3] = {63.0 / m, 96.0 / m, (m - 159.0) / m};   // pistol shotgun rifle
            const double got[3] = {weapons[9] / double(kN), weapons[2] / double(kN),
                                   weapons[1] / double(kN)};
            std::printf("  %s difficulty %d: pistol %.3f (%.3f) shotgun %.3f (%.3f) rifle %.3f "
                        "(%.3f); off-shape %d\n",
                        engine == 0 ? "lcg" : "xs ", d, got[0], want[0], got[1], want[1], got[2],
                        want[2], bad);
            EXPECT_EQ(bad, 0);
            EXPECT_EQ(static_cast<int>(weapons.size()), 3);
            for (int k = 0; k < 3; ++k) EXPECT(std::fabs(got[k] - want[k]) < 0.01);
        }
    }
}

namespace {

std::optional<goc::core::CityGenResult> pt10_gen(std::uint32_t seed, int ai_difficulty) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    static std::vector<std::string> ver, hor;
    if (ver.empty()) goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.ai_difficulty = ai_difficulty;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, pt10_constants());
}

}  // namespace

// A generated city's force: every constable carries the roll's weapon, stat
// band, attitudes and set, by the city's AI difficulty; all three guns appear. The civilians
// after the roster are printed for each difficulty (the quartet keeps its three decor draws and
// the attitudes ride a private stream, so the roll itself moves no civilian).
GOC_TEST(pt10_generated_force_rolls_by_difficulty) {
    if (!pt10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::vector<std::uint32_t> civ_sig;
    for (int d = 0; d <= 3; ++d) {
        auto r = pt10_gen(20261129u, d);
        EXPECT(r.has_value());
        if (!r) return;
        std::map<int, int> weapons;
        int police = 0, sergeants = 0, bad = 0;
        std::uint32_t sig = 2166136261u;
        for (const Entity& e : r->entities) {
            if (e.kind == EntityKind::Person && e.raw_tag == 16) {
                for (std::uint32_t v : {std::uint32_t(e.fine_col), std::uint32_t(e.fine_row),
                                        std::uint32_t(e.sprite_row), std::uint32_t(e.gender)})
                    sig = (sig ^ v) * 16777619u;
            }
            if (!pt10_police(e)) continue;
            ++police;
            if (e.raw_tag == 18) ++sergeants;
            ++weapons[e.police_stats[3]];
            bad += pt10_bad_man(e, d, true);
        }
        civ_sig.push_back(sig);
        std::printf("  difficulty %d: police %d (sergeants %d) pistol %d shotgun %d rifle %d; "
                    "off-shape %d; civilians %08X\n",
                    d, police, sergeants, weapons[9], weapons[2], weapons[1], bad, sig);
        EXPECT(police >= 24);
        EXPECT_EQ(sergeants, 0);   // PT12 (GOCS v108): 0x56D040 builds no sergeant
        EXPECT_EQ(bad, 0);
        EXPECT(weapons[1] > 0);
        EXPECT(weapons[2] > 0);
        EXPECT(weapons[9] > 0);
    }
    // The AI difficulty moves other generator draws (0 and 2 place the civilians apart), so the
    // signatures are printed; the menu's 3 (Random) and 1 take the same arms here (the roll's
    // else arm included), so their civilians agree.
    EXPECT_EQ(civ_sig[3], civ_sig[1]);
}

namespace {

std::optional<World> pt10_scene(const char* scene) {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / scene, std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = pt10_assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_constants(pt10_constants());
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}

}  // namespace

// Scene1's weekly top-up (0x56D5E0 -> new(0x98) + 0x516240): the replacements minted at the
// week-1 rollover roll the quartet by the scene's AI difficulty (header +21, city+0x25BD), carry
// the weapon's set, and stand on that set's stand row (anim 16 for a long gun, 15 for a pistol).
GOC_TEST(pt10_scene1_replacements_roll_their_weapon) {
    if (!pt10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt10_scene("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const goc::data::ActionsTable* act = pt10_assets().actions ? &*pt10_assets().actions : nullptr;
    EXPECT(act != nullptr);
    if (!act) return;
    const int d = w->opponents_ai();
    int guard = 0;
    while (w->week() < 1 && ++guard < 200000) w->advance(0.25);
    EXPECT(w->week() >= 1);
    std::map<int, int> weapons;
    int minted = 0, bad = 0, off_row = 0;
    for (const Entity& e : w->entities().all()) {
        if (!pt10_police(e) || e.source_section != 0xFE) continue;
        ++minted;
        ++weapons[e.police_stats[3]];
        bad += pt10_bad_man(e, d, false);
        if (e.action == 2 && e.anim_id != act->anim_for(e.anim_set, 2)) ++off_row;
    }
    std::printf("  Scene1 difficulty %d, week %u: minted %d, pistol %d shotgun %d rifle %d; "
                "off-shape %d, off the stand row %d\n",
                d, static_cast<unsigned>(w->week()), minted, weapons[9], weapons[2], weapons[1],
                bad, off_row);
    EXPECT(minted > 0);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(off_row, 0);
    EXPECT(weapons[1] + weapons[2] > 0);   // all-pistol: 0.33^n
}

namespace {

bool pt10_env(const char* name, char* out, std::size_t cap) {
    std::size_t n = 0;
    if (getenv_s(&n, out, cap, name) != 0 || n == 0) { out[0] = '\0'; return false; }
    return true;
}

bool pt10_shot(World& w, const Entity& e, const fs::path& file, int fw, int fh) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    static auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return false;
    static auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    static auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    static auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    static auto people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    if (!atlas || !tpl || !bank || !people) return false;
    goc::present::IsoView view(*w.grid(), *atlas, *tpl);
    view.set_furniture(&*bank);
    view.set_people(&*people);
    view.set_entities(&w.entities());
    view.set_cutaway(true);
    goc::present::Camera cam;
    cam.set_zoom(2.0f);
    float vx = 0.0f, vy = 0.0f;
    goc::present::IsoView::cell_centre_view(e.fine_col, e.fine_row, vx, vy);
    cam.set_focus(vx, vy - 24.0f);
    goc::present::Framebuffer fb;
    fb.w = fw;
    fb.h = fh;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{10, 12, 18, 255});
    view.render(fb, cam);
    std::vector<std::uint8_t> rgba(fb.px.size() * 4);
    for (std::size_t i = 0; i < fb.px.size(); ++i) {
        rgba[i * 4 + 0] = fb.px[i].r;
        rgba[i * 4 + 1] = fb.px[i].g;
        rgba[i * 4 + 2] = fb.px[i].b;
        rgba[i * 4 + 3] = 255;
    }
    return goc::util::write_png_rgba(file.string(), fb.w, fb.h, rgba);
}

}  // namespace

// Evidence frames (not a gate): with GOC_PT10_FRAMES=<dir>, a generated city (seed 20261129,
// AI difficulty 1) runs until one of its rifle constables walks on a street cell, then the
// street renderer (IsoView, cut-away on, zoom 2) draws him over 24 consecutive ticks
// ("gen_rifle_tNN_aAA_fFF.png", centred on his cell).
GOC_TEST(pt10_generated_rifle_constable_frames) {
    char dir[512] = {};
    if (!pt10_env("GOC_PT10_FRAMES", dir, sizeof dir)) {
        goctest::skip("  (skipped: GOC_PT10_FRAMES unset)");
        return;
    }
    if (!pt10_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = pt10_gen(20261129u, 1);
    EXPECT(r.has_value());
    if (!r) return;
    World w;
    const auto& a = pt10_assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_constants(pt10_constants());
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    w.set_opponents_ai(1);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto street = [&](int col, int row) {
        const auto* c = w.grid()->at(col, row);
        return c && c->type == 0;
    };
    std::size_t pick = SIZE_MAX;
    for (int guard = 0; pick == SIZE_MAX && guard < 120000; ++guard) {
        w.debug_run_ticks(1);
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || e.raw_tag != 17 || !e.alive) continue;
            if (e.police_stats[3] != 1 || e.action != 0 || !e.on_map()) continue;
            if (street(e.fine_col, e.fine_row)) { pick = i; break; }
        }
    }
    EXPECT(pick != SIZE_MAX);
    if (pick == SIZE_MAX) return;
    {
        const Entity& e = w.entities().all()[pick];
        std::printf("  rifle constable index %zu id %u row %u set %d anim %d at (%u,%u), week %u\n",
                    pick, e.id, e.sprite_row, e.anim_set, e.anim_id, e.fine_col, e.fine_row,
                    static_cast<unsigned>(w.week()));
    }
    for (int t = 0; t < 24; ++t) {
        const Entity& e = w.entities().all()[pick];
        char name[96];
        std::snprintf(name, sizeof name, "gen_rifle_t%02d_a%03d_f%02d.png", t, e.anim_id, e.frame);
        EXPECT(pt10_shot(w, e, fs::path(dir) / name, 640, 480));
        w.debug_run_ticks(1);
    }
}
