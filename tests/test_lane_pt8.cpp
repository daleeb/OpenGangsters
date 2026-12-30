// (the first OpenGangsters playtest): retail's constables
// and F.B.I. agents carry their weapon's anim set (+0x58 = +0x73) on the street, so the rifle and
// shotgun men (and the shotgun / tommy-gun agents) walk, run and stand with the gun out (Actions
// sets 1 / 2 / 3: anims 1 / 8 / 16 and 2 / 9 / 17); the pistol men's set 9 has no walk / run /
// stand cells and takes set 0's (anims 0 / 7 / 15). PT8.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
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

bool pt8_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& pt8_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> pt8_world(const char* scene) {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / scene, std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = pt8_assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}

bool pt8_police(const Entity& e) {
    return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20;
}

// The shoot goal's phases (PT5: the action byte 6 draw / 8 aim / 7 fire / 10 put away).
bool pt8_shooting(const Entity& e) {
    return e.action == 6 || e.action == 7 || e.action == 8 || e.action == 10;
}

}  // namespace

// The load: the CO loader takes the stream's +88 byte into +0x58 for every record (the recode
// reads it for the police and F.B.I. walks, tags 17-20). Every stock scene authors each
// constable's set as his weapon +0x73 (rifle 1 / shotgun 2 / pistol 9), so after the load his
// anim set equals police_stats[3] (Scene1's 378: 144 rifle with the sergeant, 153 shotgun, 81
// pistol).
GOC_TEST(pt8_police_load_their_authored_weapon_set) {
    if (!pt8_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int scenes = 0;
    for (int n = 1; n <= 10; ++n) {
        char scene[32];
        std::snprintf(scene, sizeof scene, "Scene%d.dat", n);
        auto w = pt8_world(scene);
        if (!w) continue;
        ++scenes;
        std::map<int, int> by_set;
        int police = 0, mismatch = 0;
        for (const Entity& e : w->entities().all()) {
            if (!pt8_police(e)) continue;
            ++police;
            ++by_set[e.anim_set];
            if (e.anim_set != e.police_stats[3]) ++mismatch;
        }
        std::printf("  %-11s police %3d:", scene, police);
        for (const auto& [s, c] : by_set) std::printf(" set %d x%d", s, c);
        std::printf("; set != weapon %d\n", mismatch);
        EXPECT(police > 0);
        EXPECT_EQ(mismatch, 0);
        // Every stock scene arms its force with all three guns.
        EXPECT(by_set[1] > 0);
        EXPECT(by_set[2] > 0);
        EXPECT(by_set[9] > 0);
        if (n == 1) {
            EXPECT_EQ(by_set[1], 144);   // 143 constables + the tag-18 sergeant
            EXPECT_EQ(by_set[2], 153);
            EXPECT_EQ(by_set[9], 81);
        }
    }
    EXPECT_EQ(scenes, 10);
}

// The walk: outside a bout and a shoot goal no writer moves a constable's set off his weapon
// (0x519470 writes +0x73 with the shoot goal on top and nothing else; the shoot's ends put +0x73
// back, 0x516A70 L823 / L840), so Scene1's long-gun constables walk anim 1, run anim 8 and stand
// anim 16 (the shotgun's set 2 shares the rifle's cells), and the pistol men 0 / 7 / 15. The
// first rollover's replenish (0x56D5E0's top-up; 0x516240 ends +0x58 := +0x73) mints men in their
// rolled weapon's set. Sampled every 10 sim seconds to just past the
// week-1 rollover: a walking / running policeman is always on his set's walk / run row, a
// standing one never on another set's row.
GOC_TEST(pt8_constables_walk_with_the_gun_out) {
    if (!pt8_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt8_world("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    const goc::data::ActionsTable* act = pt8_assets().actions ? &*pt8_assets().actions : nullptr;
    EXPECT(act != nullptr);
    if (!act) return;
    std::map<std::tuple<int, int, int>, int> hist;   // (set, action, anim)
    int guard = 0, samples = 0, police_samples = 0, bad_set = 0, bad_anim = 0;
    int longgun_walk = 0, longgun_stand = 0, pistol_walk = 0, after_rollover = 0;
    int stale_authored = 0, stand_on_walk = 0;
    // No load-time patrols (retail 0x44D4F0): street duty comes from the 0x56D5E0 formers, and they take the
    // pool from its head, where Scene1 has the men with long guns. Who walks is luck, and waiting for a pistol
    // man took up to 30 weeks. So every second long-gun man has a pistol here, and both kinds walk in week 1.
    bool pistol = false;
    for (Entity& e : w->entities_mutable().all_mutable()) {
        if (!pt8_police(e) || (e.police_stats[3] != 1 && e.police_stats[3] != 2)) continue;
        pistol = !pistol;
        if (!pistol) continue;
        e.police_stats[3] = 9;
        e.anim_set = 9;
        if (e.anim_id != 0) e.anim_id = act->anim_for(9, e.action);
    }
    while ((w->week() < 1 || after_rollover < 20) && ++guard < 20000) {
        w->advance(0.25);
        if ((guard % 40) != 0) continue;
        ++samples;
        if (w->week() >= 1) ++after_rollover;
        const auto& bouts = w->orders().bouts();
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (!pt8_police(e) || !e.alive) continue;
            bool fighting = false;
            for (const auto& b : bouts)
                if (b.self == i) fighting = true;
            if (fighting || pt8_shooting(e)) continue;
            ++police_samples;
            ++hist[{e.anim_set, e.action, e.anim_id}];
            if (e.anim_set != e.police_stats[3]) ++bad_set;
            if (e.action <= 2) {
                const int walk = act->anim_for(e.anim_set, 0), run = act->anim_for(e.anim_set, 1),
                          stand = act->anim_for(e.anim_set, 2);
                if (e.action == 2 && e.anim_id != stand) {
                    // Not the set's stand row: a man loaded standing keeps the scene's +89 until
                    // his first movement write (PT7.3 (b); Scene1 authors 0 on 301 constables),
                    // and a Stand written without a refresh leaves the walk row (both as before
                    // this lane). Any other row is another set's.
                    if (e.anim_id == 0) ++stale_authored;
                    else if (e.anim_id == walk) ++stand_on_walk;
                    else ++bad_anim;
                } else if (e.action != 2 && e.anim_id != (e.action == 0 ? walk : run)) {
                    ++bad_anim;
                }
                const bool longgun = e.police_stats[3] == 1 || e.police_stats[3] == 2;
                if (longgun && e.action == 0 && e.anim_id == 1) ++longgun_walk;
                if (longgun && e.action == 2 && e.anim_id == 16) ++longgun_stand;
                if (e.police_stats[3] == 9 && e.action == 0 && e.anim_id == 0) ++pistol_walk;
            }
        }
    }
    int minted = 0, minted_bad = 0;
    for (const Entity& e : w->entities().all()) {
        if (!pt8_police(e) || e.source_section != 0xFE) continue;
        ++minted;
        if (e.anim_set != e.police_stats[3]) ++minted_bad;   // PT10: the rolled weapon
    }
    std::printf("  samples %d, police samples outside a bout / shoot %d, week %u\n", samples,
                police_samples, static_cast<unsigned>(w->week()));
    for (const auto& [k, n] : hist)
        std::printf("  set %2d action %2d anim %3d : %d\n", std::get<0>(k), std::get<1>(k),
                    std::get<2>(k), n);
    std::printf("  long-gun walk (anim 1) %d, long-gun stand (anim 16) %d, pistol walk (anim 0) "
                "%d; set != weapon %d, off the set's rows %d (stand on the authored anim 0 %d, "
                "stand on the walk row %d); minted %d (bad %d)\n",
                longgun_walk, longgun_stand, pistol_walk, bad_set, bad_anim, stale_authored,
                stand_on_walk, minted, minted_bad);
    EXPECT(police_samples > 1000);
    EXPECT_EQ(bad_set, 0);
    EXPECT_EQ(bad_anim, 0);
    EXPECT(longgun_walk > 0);
    EXPECT(longgun_stand > 0);
    EXPECT(pistol_walk > 0);
    EXPECT(minted > 0);
    EXPECT_EQ(minted_bad, 0);
}

namespace {

std::optional<goc::core::CityGenResult> pt8_gen(std::uint32_t seed) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
}

}  // namespace

// A generated city's force: 0x516240's roll arms each man by the AI
// difficulty, and the roll's last line puts the weapon's set on him.
GOC_TEST(pt8_generated_police_carry_their_weapon_set) {
    if (!pt8_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = pt8_gen(20261129);
    EXPECT(r.has_value());
    if (!r) return;
    int police = 0, bad = 0;
    for (const Entity& e : r->entities) {
        if (!pt8_police(e)) continue;
        ++police;
        if (e.anim_set != e.police_stats[3]) ++bad;   // PT10: the rolled weapon
    }
    std::printf("  generated police %d, set != weapon: %d\n", police, bad);
    EXPECT(police > 0);
    EXPECT_EQ(bad, 0);
}

namespace {

auto& pt8_mutable_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

bool pt8_env(const char* name, char* out, std::size_t cap) {
#ifdef _MSC_VER
    std::size_t n = 0;
    if (getenv_s(&n, out, cap, name) != 0 || n == 0) { out[0] = '\0'; return false; }
    return true;
#else
    const char* d = std::getenv(name);
    if (!d) { out[0] = '\0'; return false; }
    std::snprintf(out, cap, "%s", d);
    return true;
#endif
}

struct Pt8Render {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::FurnitureBank> bank;
    std::optional<goc::assets::PeopleBank> people;
    bool ok() const { return pal && atlas && tpl && bank && people; }
};

Pt8Render pt8_render_assets() {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    Pt8Render r;
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return r;
    r.atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    r.tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    r.bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    r.people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    r.pal = std::move(pal);
    return r;
}

bool pt8_shot(World& w, const Pt8Render& ra, const Entity& e, const fs::path& file,
              float ox = 48.0f, int fw = 320, int fh = 240) {
    goc::present::IsoView view(*w.grid(), *ra.atlas, *ra.tpl);
    view.set_furniture(&*ra.bank);
    view.set_people(&*ra.people);
    view.set_entities(&w.entities());
    view.set_cutaway(true);
    goc::present::Camera cam;
    cam.set_zoom(2.0f);
    float vx = 0.0f, vy = 0.0f;
    goc::present::IsoView::cell_centre_view(e.fine_col, e.fine_row, vx, vy);
    cam.set_focus(vx + ox, vy - 24.0f);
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

// Evidence frames (not a gate): with GOC_PT8_FRAMES=<dir>, Scene1 runs until a rifle constable
// and a pistol constable are each walking on an open street cell (it and its 8 neighbours street),
// then the street renderer (IsoView, cut-away on, zoom 2) draws each of them over 24 consecutive
// ticks as the sim moves them ("live_<weapon>_tNN_aAA_fFF.png", centred on his cell). Then the
// two men are staged side by side on the rifle man's open cell, facing 2, walk frames 0..11: in
// the sets the sim gave them ("pair_now_fFF.png") and both in set 0, what the recode drew before
// this lane ("pair_before_fFF.png").
GOC_TEST(pt8_police_walk_frames_dump) {
    char dir[512] = {};
    if (!pt8_env("GOC_PT8_FRAMES", dir, sizeof dir)) {
        goctest::skip("  (skipped: GOC_PT8_FRAMES unset)");
        return;
    }
    if (!pt8_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ow = pt8_world("Scene1.dat");
    EXPECT(ow.has_value());
    if (!ow) return;
    World& w = *ow;
    const Pt8Render ra = pt8_render_assets();
    EXPECT(ra.ok());
    if (!ra.ok()) return;
    const goc::data::ActionsTable* act = pt8_assets().actions ? &*pt8_assets().actions : nullptr;
    EXPECT(act != nullptr);
    if (!act) return;
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto open_street = [&](int col, int row) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const auto* c = w.grid()->at(col + dx, row + dy);
                if (!c || c->type != 0) return false;
            }
        return true;
    };
    std::size_t picks[2] = {SIZE_MAX, SIZE_MAX};
    for (int k = 0; k < 2; ++k) {
        const int weapon = k == 0 ? 1 : 9;
        const char* wname = k == 0 ? "rifle" : "pistol";
        std::size_t pick = SIZE_MAX;
        for (int guard = 0; pick == SIZE_MAX && guard < 60000; ++guard) {
            w.debug_run_ticks(1);
            const auto& all = w.entities().all();
            for (std::size_t i = 0; i < all.size(); ++i) {
                const Entity& e = all[i];
                if (!pt8_police(e) || !e.alive || e.raw_tag != 17) continue;
                if (e.police_stats[3] != weapon || e.action != 0 || !e.on_map()) continue;
                if (open_street(e.fine_col, e.fine_row)) { pick = i; break; }
            }
        }
        EXPECT(pick != SIZE_MAX);
        if (pick == SIZE_MAX) return;
        picks[k] = pick;
        {
            const Entity& e = w.entities().all()[pick];
            std::printf("  %s constable index %zu id %u row %u set %d at (%u,%u)\n", wname, pick,
                        e.id, e.sprite_row, e.anim_set, e.fine_col, e.fine_row);
        }
        for (int t = 0; t < 24; ++t) {
            const Entity& e = w.entities().all()[pick];
            char name[96];
            std::snprintf(name, sizeof name, "live_%s_t%02d_a%03d_f%02d.png", wname, t, e.anim_id,
                          e.frame);
            EXPECT(pt8_shot(w, ra, e, fs::path(dir) / name, 0.0f, 640, 480));
            w.debug_run_ticks(1);
        }
    }
    // Staged pair on an open cell found near the rifle man's last one.
    auto& all = pt8_mutable_all(w);
    Entity& r = all[picks[0]];
    Entity& p = all[picks[1]];
    int sc = r.fine_col, sr = r.fine_row;
    for (int rad = 0; rad < 12 && !open_street(sc, sr); ++rad)
        for (int dy = -rad; dy <= rad && !open_street(sc, sr); ++dy)
            for (int dx = -rad; dx <= rad; ++dx)
                if (open_street(r.fine_col + dx, r.fine_row + dy)) {
                    sc = r.fine_col + dx;
                    sr = r.fine_row + dy;
                    break;
                }
    const Entity keep_r = r, keep_p = p;
    for (const bool now : {true, false}) {
        for (int frame = 0; frame < 12; ++frame) {
            int i = 0;
            for (Entity* e : {&r, &p}) {
                e->fine_col = static_cast<std::uint16_t>(sc);
                e->fine_row = static_cast<std::uint16_t>(sr);
                e->sub_x = static_cast<std::int8_t>(i == 0 ? 24 : 72);
                e->sub_y = 48;
                e->anim_set = now ? (i == 0 ? keep_r.anim_set : keep_p.anim_set) : 0;
                e->action = 0;
                e->anim_id = act->anim_for(e->anim_set, e->action);
                e->facing = 2;
                e->frame = static_cast<std::uint8_t>(frame);
                ++i;
            }
            char name[96];
            std::snprintf(name, sizeof name, "pair_%s_f%02d.png", now ? "now" : "before", frame);
            EXPECT(pt8_shot(w, ra, r, fs::path(dir) / name, 0.0f, 480, 300));
        }
    }
    r = keep_r;
    p = keep_p;
}
