// (the first OpenGangsters playtest): WALK-RIFLE - which walk / stand /
// run anims the street persons play (Actions anim_for(+0x58 animSet, +0x11 action)).
#include <array>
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
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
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

bool pt7_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& pt7_assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> pt7_world(const char* scene) {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / scene, std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = pt7_assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.set_close_combat(true);
    w.scheduler().set_speed_level(0);
    return w;
}

const char* pt7_class(const Entity& e) {
    switch (e.raw_tag) {
        case 12: return "civ12";
        case 17: case 18: return "police";
        case 19: case 20: return "fbi";
        case 28: case 29: case 31: return e.gang >= 0 ? "hood" : "freehood";
        default: return "other";
    }
}

}  // namespace

// WALK-RIFLE: retail's hood walks, runs and stands in anim set 0 (7 wounded) whatever he
// carries - the only writers of a hood's +0x58 are the shoot goal (0x6F63F0 / 0x6F22D0, and
// 0x6F65C0's put-back) and the bout (0x5D7110 case 0xD); Hood_SetWeapon 0x6F9970 writes +0xC4 /
// +0x60 only (PT7.1). So outside a bout no Scene1 hood (tags 28 / 29 / 31, gang or free)
// is ever in another set or plays a weapon walk / run / stand row (Actions sets 1-5: anims 1-4,
// 8-11, 16-20) over two weeks, sampled every 10 sim seconds. The census (the classes' set /
// action / anim counts and the hoods' carried-case poses at the end) is printed for the record.
GOC_TEST(pt7_hoods_walk_in_set_0_outside_a_bout) {
    if (!pt7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = pt7_world("Scene1.dat");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(pt7_assets().actions.has_value());
    std::map<std::tuple<std::string, int, int, int>, int> hist;
    int guard = 0, samples = 0, hood_samples = 0, bad_set = 0, bad_anim = 0;
    const auto weapon_row = [](int a) {
        return (a >= 1 && a <= 4) || (a >= 8 && a <= 11) || (a >= 16 && a <= 20 && a != 18);
    };
    while (w->week() < 2 && ++guard < 200000) {
        w->advance(0.25);
        if ((guard % 40) != 0) continue;
        ++samples;
        const auto& bouts = w->orders().bouts();
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive) continue;
            ++hist[{pt7_class(e), e.anim_set, e.action, e.anim_id}];
            if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
            bool fighting = false;
            for (const auto& b : bouts)
                if (b.self == i) fighting = true;
            if (fighting) continue;
            ++hood_samples;
            // A Shoot executor (goal 3, the shadow of 3.A) plays his weapon set's draw / aim /
            // fire rows (0x5D7110 case 3, 0x6F65C0 L25 restores 0 / 7 only when the goal pops): the rule is
            // for a hood who is neither in a bout nor shooting.
            if (e.anim_set != 0 && e.anim_set != 7 && w->debug_look_goal(i) != 3) ++bad_set;
            // The same exemption for the rows: a Shoot executor (goal 3) walks / stands in his weapon set
            // (0x5D7110 case 3) until 0x6F65C0 L25 restores 0 / 7 when the goal pops.
            if (e.action <= 2 && weapon_row(e.anim_id) && w->debug_look_goal(i) != 3) ++bad_anim;
        }
    }
    std::printf("  samples %d (hood samples outside a bout %d)\n", samples, hood_samples);
    for (const auto& [k, n] : hist)
        std::printf("  %-8s set %2d action %2d anim %3d : %d\n", std::get<0>(k).c_str(),
                    std::get<1>(k), std::get<2>(k), std::get<3>(k), n);
    int pose[2][4] = {}, lg_case = 0, lg_none = 0, case_no_lg[2] = {0, 0}, unarmed_gang = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        const int g = e.gang >= 0 ? 0 : 1;
        ++pose[g][e.sprite_row & 3u];
        const bool lg = e.weapon >= 1 && e.weapon <= 3;
        const bool cs = (e.sprite_row & 3u) != 0;
        if (lg && cs) ++lg_case;
        if (lg && !cs) ++lg_none;
        if (!lg && cs) ++case_no_lg[g];
        if (g == 0 && e.weapon == 0) ++unarmed_gang;
    }
    std::printf("  week %u gang hood poses v0..3 %d %d %d %d, free hood poses %d %d %d %d; long gun "
                "+ case %d, long gun no case %d, case without long gun: gang %d (unarmed gang men "
                "%d) free %d\n",
                static_cast<unsigned>(w->week()), pose[0][0], pose[0][1], pose[0][2], pose[0][3],
                pose[1][0], pose[1][1], pose[1][2], pose[1][3], lg_case, lg_none, case_no_lg[0],
                unarmed_gang, case_no_lg[1]);
    std::printf("  hood samples outside a bout in a set other than 0 / 7: %d; on a weapon row: %d\n",
                bad_set, bad_anim);
    EXPECT(hood_samples > 1000);
    EXPECT_EQ(bad_set, 0);
    EXPECT_EQ(bad_anim, 0);
    EXPECT_EQ(lg_none, 0);
}

namespace {

auto& pt7_mutable_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

bool pt7_env(const char* name, char* out, std::size_t cap) {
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

}  // namespace

// Evidence frames (not a gate): with GOC_PT7_FRAMES=<dir>, a Scene1 hood through the street
// renderer (IsoView, cut-away on, zoom 2): his walk frames 0..11 in each pose variant 0..3
// with his anim set 0 (what an unarmed or armed man walks in), then set 1 (the rifle walk,
// anim 1) for comparison. One PNG per (variant, set, frame).
GOC_TEST(pt7_walk_frames_dump) {
    char dir[512] = {};
    if (!pt7_env("GOC_PT7_FRAMES", dir, sizeof dir)) {
        std::printf("  (skipped: GOC_PT7_FRAMES unset)\n");
        return;
    }
    if (!pt7_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ow = pt7_world("Scene1.dat");
    EXPECT(ow.has_value());
    if (!ow) return;
    World& w = *ow;
    auto& all = pt7_mutable_all(w);
    // The first gang hood (tag 28) standing on a street cell (cell type 0).
    std::size_t h = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 28 || e.gang < 0) continue;
        const auto* c = w.grid()->at(e.fine_col, e.fine_row);
        if (c && c->type == 0) { h = i; break; }
    }
    if (h >= all.size()) {
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].raw_tag == 28 && all[i].gang >= 0) {
                h = i;
                break;
            }
    }
    EXPECT(h < all.size());
    if (h >= all.size()) return;
    const fs::path root = fs::path(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    auto people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    EXPECT(pal && atlas && tpl && bank && people);
    if (!pal || !atlas || !tpl || !bank || !people) return;
    std::error_code ec;
    fs::create_directories(dir, ec);
    const goc::data::ActionsTable* act = pt7_assets().actions ? &*pt7_assets().actions : nullptr;
    EXPECT(act != nullptr);
    if (!act) return;
    Entity& e = all[h];
    std::printf("  hood index %zu id %u row %u at (%u,%u)\n", h, e.id, e.sprite_row, e.fine_col,
                e.fine_row);
    const std::uint16_t group_row = static_cast<std::uint16_t>(e.sprite_row & ~3u);
    for (int variant = 0; variant < 4; ++variant) {
        for (int set : {0, 1}) {
            for (int frame = 0; frame < 12; ++frame) {
                e.sprite_row = static_cast<std::uint16_t>(group_row + variant);
                e.anim_set = static_cast<std::uint8_t>(set);
                e.action = 0;
                e.anim_id = act->anim_for(e.anim_set, e.action);
                e.facing = 2;
                e.frame = static_cast<std::uint8_t>(frame);
                goc::present::IsoView view(*w.grid(), *atlas, *tpl);
                view.set_furniture(&*bank);
                view.set_people(&*people);
                view.set_entities(&w.entities());
                view.set_cutaway(true);
                goc::present::Camera cam;
                cam.set_zoom(2.0f);
                float vx = 0.0f, vy = 0.0f;
                goc::present::IsoView::cell_centre_view(e.fine_col, e.fine_row, vx, vy);
                cam.set_focus(vx + 48.0f, vy - 24.0f);
                goc::present::Framebuffer fb;
                fb.w = 480;
                fb.h = 360;
                fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                             goc::assets::Rgba{10, 12, 18, 255});
                view.render(fb, cam);
                std::vector<std::uint8_t> rgba(fb.px.size() * 4);
                for (std::size_t i = 0; i < fb.px.size(); ++i) {
                    rgba[i * 4 + 0] = fb.px[i].r;
                    rgba[i * 4 + 1] = fb.px[i].g;
                    rgba[i * 4 + 2] = fb.px[i].b;
                    rgba[i * 4 + 3] = 255;
                }
                char name[96];
                std::snprintf(name, sizeof name, "v%d_set%d_a%02d_f%02d.png", variant, set,
                              e.anim_id, frame);
                EXPECT(goc::util::write_png_rgba((fs::path(dir) / name).string(), fb.w, fb.h,
                                                 rgba));
            }
        }
    }
}
