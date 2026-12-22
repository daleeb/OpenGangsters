// A generated city fields retail's police force. The new-game
// builder 0x654C50 makes the department (new(0xEFC), ctor 0x402FCC, city+0x29C, @0x655C5A..
// @0x655C8A) and calls its chief's vt+0x0C, 0x56D040 (@0x655C92). 0x56D040 builds Constants[8]
// (dword_902804, 400) men in one loop: each new(0x98) + ctor 0x404075 (-> 0x5160D0, tag 17),
// vt+0x0C (0x516240, PT10's roll), vt+4 placed on the department's HQ cell +0xEE8, home bytes
// := the HQ's low bytes, appended to the constable pool +0x1B8, +0x8C := the department. No
// tag-18 man is built there. PT12.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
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
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/xtx/constants.h"
#include "data/xtx/xtx_tables.h"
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

bool pt12_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::data::GameConstants* pt12_constants() {
    static const auto c =
        goc::data::GameConstants::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    return c ? &*c : nullptr;
}

bool pt12_police(const Entity& e) {
    return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20;
}

std::optional<goc::core::CityGenResult> pt12_gen(std::uint32_t seed, int ai_difficulty,
                                                 bool pre_v108 = false) {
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
    p.generator_pre_v108 = pre_v108;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, pt12_constants());
}

struct Pt12Census {
    int police = 0, tag17 = 0, tag18 = 0, minted = 0, alive = 0;
    int reserve = 0, patrol = 0, guard = 0, post = 0, other = 0;
};

Pt12Census pt12_census(const World& w) {
    Pt12Census c;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!pt12_police(e)) continue;
        ++c.police;
        if (e.alive) ++c.alive;
        if (e.raw_tag == 17) ++c.tag17;
        if (e.raw_tag == 18) ++c.tag18;
        if (e.source_section == 0xFE) ++c.minted;
        const auto v = w.police_duty_view(i);
        switch (v.role) {
            case 0: ++c.reserve; break;
            case 1: ++c.patrol; break;
            case 2: ++c.guard; break;
            case 3: ++c.post; break;
            default: ++c.other; break;
        }
    }
    return c;
}

void pt12_print(const char* when, const Pt12Census& c) {
    std::printf("  %-22s police %d (alive %d; tag17 %d tag18 %d; minted 0xFE %d) roles: reserve %d "
                "patrol %d guard %d post %d other %d\n",
                when, c.police, c.alive, c.tag17, c.tag18, c.minted, c.reserve, c.patrol, c.guard,
                c.post, c.other);
}

}  // namespace

// The generator's force: Constants[8] (400) tag-17 constables, all on the Police HQ's cell, no
// tag-18 man (0x56D040's one loop). Every man carries PT10's roll (weapon == f(+0x70), set ==
// weapon).
GOC_TEST(pt12_generated_department_builds_constants8_constables) {
    if (!pt12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const int want = goc::data::constant_or(pt12_constants(),
                                            goc::data::GameConstants::kPoliceInCity, 400);
    for (std::uint32_t seed : {7u, 20261129u}) {
        auto r = pt12_gen(seed, 1);
        EXPECT(r.has_value());
        if (!r) return;
        int police = 0, tag17 = 0, cells = 0, off_shape = 0;
        std::map<std::uint32_t, int> stack;
        std::map<int, int> weapons;
        for (const Entity& e : r->entities) {
            if (!pt12_police(e)) continue;
            ++police;
            if (e.raw_tag == 17) ++tag17;
            ++stack[(static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col];
            ++weapons[e.police_stats[3]];
            if (e.anim_set != e.police_stats[3]) ++off_shape;
        }
        cells = static_cast<int>(stack.size());
        std::printf("  seed %u: police %d (tag17 %d) on %d cell(s); pistol %d shotgun %d rifle %d; "
                    "off-shape %d\n",
                    seed, police, tag17, cells, weapons[9], weapons[2], weapons[1], off_shape);
        EXPECT_EQ(police, want);
        EXPECT_EQ(tag17, want);
        EXPECT_EQ(cells, 1);
        EXPECT_EQ(off_shape, 0);
    }
}

namespace {

// A generated city's World, wired as the app's session does (the Economics and Constants
// tables), with the generator of either model.
bool pt12_install(World& w, std::uint32_t seed, bool pre_v108) {
    auto r = pt12_gen(seed, 1, pre_v108);
    if (!r) return false;
    wire_app_combat_tables(w);
    wire_app_chargen_table(w);
    wire_app_crime_table(w);
    wire_app_economics_table(w);
    w.set_constants(pt12_constants());
    if (!w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                          std::move(r->entities), r->victory))
        return false;
    w.set_opponents_ai(1);
    return true;
}

}  // namespace

// The census at the load, after the scene build (the first running ticks) and at the week-1
// rollover, for the pre-v108 generator (printed: its 200 men were topped up to 400 by the
// World's build top-up, the 0x56D5E0 step-7 port, at the HQ on the sim stream) and for the
// v108 one: retail's department already holds 400 after 0x56D040, so the build's top-up
// (need = 400 - CountPolice) mints nobody and no tag-18 man stands in the city.
GOC_TEST(pt12_generated_world_force_census) {
    if (!pt12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const int want = goc::data::constant_or(pt12_constants(),
                                            goc::data::GameConstants::kPoliceInCity, 400);
    for (const bool pre : {true, false}) {
        World w;
        EXPECT(pt12_install(w, 7u, pre));
        w.set_ticks_per_week(2000);
        std::printf("  %s generator:\n", pre ? "pre-v108" : "v108");
        const Pt12Census at_load = pt12_census(w);
        pt12_print("at load:", at_load);
        w.advance(0.001);   // the first running tick: World::police_scene_build
        const Pt12Census built = pt12_census(w);
        pt12_print("after the scene build:", built);
        int guard = 0;
        while (w.week() < 1 && ++guard < 200000) w.advance(0.25);
        const Pt12Census wk1 = pt12_census(w);
        pt12_print("week 1:", wk1);
        if (pre) continue;
        EXPECT_EQ(at_load.police, want);
        EXPECT_EQ(built.minted, 0);
        EXPECT_EQ(built.police, want);
        // Re-pin: the six formers run at the scene build (0x56E725-0x56E74D) and make every
        // squad head a class-18 record (0x748A60), so tag-18 men stand from the build on.
        EXPECT(built.tag18 > 0);
        EXPECT(wk1.alive <= want);
    }
}

// GOCS v108: the pre-v108 generator keeps the old department (max(24, Constants[8] / 2) men,
// two tag-18 sergeants), so a "New City" save it wrote regenerates its own city
// (regen_pre_v108) and loads; the same image refuses the v108 city (the store is positional).
// A v108 save reads as the v108 generator's. Red before: no pre-v108 arm.
GOC_TEST(pt12_v107_generated_city_save_loads) {
    if (!pt12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const int want = goc::data::constant_or(pt12_constants(),
                                            goc::data::GameConstants::kPoliceInCity, 400);
    {
        auto old = pt12_gen(4244u, 1, true);
        EXPECT(old.has_value());
        if (!old) return;
        int police = 0, tag18 = 0;
        for (const Entity& e : old->entities) {
            if (!pt12_police(e)) continue;
            ++police;
            if (e.raw_tag == 18) ++tag18;
        }
        EXPECT_EQ(police, std::max(24, want / 2));
        EXPECT_EQ(tag18, 2);
    }
    World w;
    EXPECT(pt12_install(w, 4244u, true));
    w.set_ticks_per_week(400);
    w.advance(0.001);   // the scene build: the World's top-up mints the other half
    const Pt12Census saved = pt12_census(w);
    const std::string tmp = goctest::temp_fixture("goc_pt12_v107_city");
    EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
    std::error_code ec;
    const auto old_size = fs::file_size(tmp, ec);
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(b, 107u));
        std::ofstream(tmp, std::ios::binary | std::ios::trunc)
            .write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT_EQ(gi.version, 107u);
    EXPECT(goc::core::regen_pre_v108(gi));
    EXPECT(!goc::core::regen_pre_v105(gi));
    {
        World w2;
        EXPECT(pt12_install(w2, 4244u, goc::core::regen_pre_v108(gi)));
        w2.set_ticks_per_week(400);
        EXPECT(goc::core::load_world_state(w2, "New City #4244", tmp));
        const Pt12Census back = pt12_census(w2);
        pt12_print("v107 image, reloaded:", back);
        EXPECT_EQ(back.police, saved.police);
        EXPECT_EQ(back.tag18, saved.tag18);
        EXPECT_EQ(back.minted, saved.minted);
        EXPECT_EQ(back.police, want - 1);   // 200 generated (2 sergeants) + 199 the build top-up minted (CountPolice 0x573720 counts the chief)
    }
    {
        World w3;   // the v108 city under the old image: refused, not mis-bound
        EXPECT(pt12_install(w3, 4244u, false));
        w3.set_ticks_per_week(400);
        EXPECT(!goc::core::load_world_state(w3, "New City #4244", tmp));
    }
    World w4;
    EXPECT(pt12_install(w4, 4244u, false));
    w4.set_ticks_per_week(400);
    w4.advance(0.001);
    EXPECT(goc::core::save_world_state(w4, "New City #4244", tmp));
    std::printf("  save size: pre-v108 city %llu bytes, v108 city %llu bytes\n",
                static_cast<unsigned long long>(old_size),
                static_cast<unsigned long long>(fs::file_size(tmp, ec)));
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT_EQ(gi.version, goc::core::current_save_version());
    EXPECT(!goc::core::regen_pre_v108(gi));
    World w5;
    EXPECT(pt12_install(w5, 4244u, false));
    w5.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w5, "New City #4244", tmp));
    const Pt12Census v108 = pt12_census(w5);
    pt12_print("v108 save, reloaded:", v108);
    EXPECT_EQ(v108.police, want);
    EXPECT_EQ(v108.minted, 0);
    fs::remove(tmp, ec);
}

namespace {

bool pt12_env(const char* name, char* out, std::size_t cap) {
    std::size_t n = 0;
    if (getenv_s(&n, out, cap, name) != 0 || n == 0) { out[0] = '\0'; return false; }
    return true;
}

// The street renderer (IsoView, cut-away on, zoom 1) centred on a cell, as the frames.
bool pt12_shot(World& w, int col, int row, const fs::path& file, int fw, int fh) {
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
    cam.set_zoom(1.0f);
    float vx = 0.0f, vy = 0.0f;
    goc::present::IsoView::cell_centre_view(col, row, vx, vy);
    cam.set_focus(vx, vy);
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

// Evidence frames (not a gate): with GOC_PT12_FRAMES=<dir>, generated city seed 7 (AI
// difficulty 1) under both generators runs to mid week 0 (the scene build's details on the
// street); the street renderer draws the window round the Police HQ ("seed7_<model>_hq.png")
// and round the street cell with the most constables within 6 cells ("seed7_<model>_busy.png").
// Prints the on-map police on street cells per model.
GOC_TEST(pt12_generated_street_police_frames) {
    char dir[512] = {};
    if (!pt12_env("GOC_PT12_FRAMES", dir, sizeof dir)) {
        std::printf("  (skipped: GOC_PT12_FRAMES unset)\n");
        return;
    }
    if (!pt12_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::error_code ec;
    fs::create_directories(dir, ec);
    for (const bool pre : {true, false}) {
        World w;
        EXPECT(pt12_install(w, 7u, pre));
        w.set_ticks_per_week(24000);
        w.advance(0.001);
        w.debug_run_ticks(3000);
        const auto& all = w.entities().all();
        int hq_c = -1, hq_r = -1, street = 0;
        std::map<std::uint32_t, int> on_street;
        for (const Entity& e : all) {
            if (!pt12_police(e) || !e.alive || !e.on_map()) continue;
            const auto* c = w.grid()->at(e.fine_col, e.fine_row);
            if (c && c->type == 0) {
                ++street;
                ++on_street[(static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col];
            } else if (hq_c < 0 && w.police_duty_view(
                                       static_cast<std::size_t>(&e - all.data())).role == 0) {
                hq_c = e.fine_col;
                hq_r = e.fine_row;
            }
        }
        int best = -1, bc = 0, br = 0;
        for (const auto& [k, n] : on_street) {
            const int c0 = static_cast<int>(k & 0xFFFF), r0 = static_cast<int>(k >> 16);
            int around = 0;
            for (const auto& [k2, n2] : on_street) {
                const int c1 = static_cast<int>(k2 & 0xFFFF), r1 = static_cast<int>(k2 >> 16);
                if (std::abs(c1 - c0) <= 6 && std::abs(r1 - r0) <= 6) around += n2;
            }
            if (around > best) { best = around; bc = c0; br = r0; }
        }
        const char* model = pre ? "prev108" : "v108";
        const Pt12Census c = pt12_census(w);
        std::printf("  %s: tick %u, police %d, on street cells %d; busiest window (%d,%d) %d; "
                    "roles reserve %d patrol %d guard %d post %d other %d\n",
                    model, static_cast<unsigned>(w.sim_ticks()), c.police, street, bc, br, best,
                    c.reserve, c.patrol, c.guard, c.post, c.other);
        char name[96];
        if (hq_c >= 0) {
            std::snprintf(name, sizeof name, "seed7_%s_hq.png", model);
            EXPECT(pt12_shot(w, hq_c, hq_r, fs::path(dir) / name, 1024, 768));
        }
        if (best > 0) {
            std::snprintf(name, sizeof name, "seed7_%s_busy.png", model);
            EXPECT(pt12_shot(w, bc, br, fs::path(dir) / name, 1024, 768));
        }
    }
}
