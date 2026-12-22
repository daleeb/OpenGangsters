// (SHOOT-ANIM): armed men draw, aim and fire on screen. The shoot goal's
// anim phases (0x6F22D0 / 0x516A70 / 0x425A90 case 3; OrderSystem::shoot_goal): the hood
// draws (action 6), aims (8) and fires (7); the roll 0x6F7490 runs once per fire cycle, on
// the frame the cycle wraps to 0; a goal ending from a stand phase puts the gun away (10)
// and stands him with animSet 0. The constable aims without a draw and keeps his set.
// Scene1 with the real Actions table, animation bank and hit tables.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/tyl/tyl.h"
#include "core/combat/combat.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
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
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> shoot_world() {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());
    w.scheduler().set_speed_level(0);
    return w;
}

auto& mutable_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::size_t find_person(World& w, int tag_lo, int tag_hi, int gang_not, int skip = -1) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (static_cast<int>(i) == skip) continue;
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag >= tag_lo &&
            e.raw_tag <= tag_hi && (gang_not == -2 || e.gang != gang_not) &&
            (tag_lo >= 17 && tag_hi <= 20 ? true : e.gang >= 0))
            return i;
    }
    return all.size();
}

// Two open street cells side by side: the shooter on the west one, the man on the east.
void stage_adjacent(World& w, std::size_t att, std::size_t tgt) {
    auto& all = mutable_all(w);
    Entity& a = all[att];
    Entity& t = all[tgt];
    const auto* grid = w.grid();
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = grid->at(static_cast<std::uint32_t>(a.fine_col + c),
                                      static_cast<std::uint32_t>(a.fine_row + r));
            const auto* c1 = grid->at(static_cast<std::uint32_t>(a.fine_col + c + 1),
                                      static_cast<std::uint32_t>(a.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                a.fine_col = static_cast<std::uint16_t>(a.fine_col + c);
                a.fine_row = static_cast<std::uint16_t>(a.fine_row + r);
                t.fine_col = static_cast<std::uint16_t>(a.fine_col + 1);
                t.fine_row = a.fine_row;
                a.sub_x = a.sub_y = t.sub_x = t.sub_y = 48;
                return;
            }
        }
}

void one_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

struct Frame {
    int tick;
    int action, anim_id, anim_set, frame, facing;
    bool pinned;
    int shots;   // rolls this tick (the feed: one row per release_shot)
};

}  // namespace

// The rows the machine stands in for when no table is loaded match Actions.xtx and the bank.
GOC_TEST(pt5_shoot_rows_match_actions_and_bank) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = assets();
    EXPECT(a.actions.has_value());
    EXPECT(!a.anim_shapes.empty());
    if (!a.actions || a.anim_shapes.empty()) return;
    for (int set : {1, 2, 3, 9, 10})
        for (int action : {6, 7, 8, 10}) {
            const int row = goc::core::shoot_anim_row(set, action);
            EXPECT_EQ(static_cast<int>(a.actions->anim_for(set, action)), row);
            int facings = 0, frames = 0;
            EXPECT(goc::core::shoot_anim_shape(row, facings, frames));
            EXPECT_EQ(static_cast<int>(a.anim_shapes[static_cast<std::size_t>(row)].size()),
                      facings);
            for (const auto& f : a.anim_shapes[static_cast<std::size_t>(row)])
                EXPECT_EQ(static_cast<int>(f.n_frames), frames);
        }
    // Fire rows as combat.h names them: 60 / 59 rifle / shotgun, 58 tommy, 68 pistol,
    // 71 twin pistols; aim 64 / 64 / 63 / 65 / 66; draw 57 / 57 / 56 / 67 / 70.
    EXPECT_EQ(goc::core::shoot_anim_row(1, 7), 60);
    EXPECT_EQ(goc::core::shoot_anim_row(2, 7), 59);
    EXPECT_EQ(goc::core::shoot_anim_row(3, 7), 58);
    EXPECT_EQ(goc::core::shoot_anim_row(9, 7), 68);
    EXPECT_EQ(goc::core::shoot_anim_row(10, 7), 71);
}

// A rifleman's Shoot: draw (57, 10 frames), aim (64) until he faces the man, fire (60);
// the roll on the wrap to frame 0, then aim -> fire again: 9 person updates (18 ticks)
// a shot in reach. The target gone, the put-away (62, 10 frames), then stand, animSet 0,
// the order over and the walk given back.
GOC_TEST(pt5_hood_draws_aims_fires_and_puts_away) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ow = shoot_world();
    EXPECT(ow.has_value());
    if (!ow) return;
    World& w = *ow;
    // WK1: the opening window's week planners run first (0x7669D0: the human turn
    // 0x6D6860 arms every crew through 0x48FF60 -> 0x494410 @0x491581, the AI think
    // books its orders), then the shooter is staged.
    w.advance(0.0);
    // Every shot lands and none kills (damage 0): the roll is retail's, so on some RNG
    // streams a weak hand still kills at the first shot and the goal ends before the
    // second (the merged lanes moved the stream). This pin measures the phases and
    // the cadence, not the dice (user-approved 2026-11-29).
    static const std::optional<goc::data::HitDamageTables> kNoKill = [] {
        const auto counted = [](int rows, int len, int v) {
            std::string t = std::to_string(rows) + "\n";
            for (int r = 0; r < rows; ++r) {
                t += std::to_string(len) + "\n";
                for (int k = 0; k < len; ++k) t += std::to_string(v) + " ";
                t += "\n";
            }
            return t;
        };
        return goc::data::HitDamageTables::parse(counted(9, 8, 100), counted(8, 56, 0));
    }();
    EXPECT(kNoKill.has_value());
    if (kNoKill) w.set_combat_tables(&*kNoKill);
    auto& all = mutable_all(w);
    const std::size_t att = find_person(w, 29, 31, -2);
    EXPECT(att < all.size());
    if (att >= all.size()) return;
    const std::size_t tgt = find_person(w, 29, 31, all[att].gang);
    EXPECT(tgt < all.size());
    if (tgt >= all.size()) return;
    stage_adjacent(w, att, tgt);
    w.orders().clear(att);
    w.orders().clear(tgt);
    Entity& A = all[att];
    A.weapon = 1;          // rifle (+0xC4)
    A.anim_set = 0;
    A.action = 2;
    A.facing = 0;
    A.firearms = 8;        // a weak hand and a hard dodge keep the man alive to measure
    all[tgt].stealth = 255;
    all[tgt].firearms = 0;
    A.stealth = 255;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = all[tgt].id;
    w.orders().set_order(att, o);
    (void)w.orders().take_released_shots();

    std::vector<Frame> log;
    int rolls = 0;
    for (int t = 0; t < 400 && rolls < 2; ++t) {
        one_tick(w);
        const int n = static_cast<int>(w.orders().take_released_shots().size());
        rolls += n;
        const Entity& e = w.entities().all()[att];
        log.push_back({t, e.action, e.anim_id, e.anim_set, e.frame, e.facing,
                       w.movement().pinned(att), n});
        if (!e.alive) break;
    }
    EXPECT_EQ(rolls, 2);
    // Phase order: the first stand phase is the draw, then aim, then fire.
    std::vector<int> order;
    for (const Frame& f : log)
        if (order.empty() || order.back() != f.action) order.push_back(f.action);
    std::printf("  actions:");
    for (int a : order) std::printf(" %d", a);
    std::printf("\n");
    EXPECT(order.size() >= 4);
    if (order.size() < 4) return;
    std::size_t k = 0;
    while (k < order.size() && order[k] != 6) ++k;
    EXPECT(k + 3 < order.size());
    if (k + 3 >= order.size()) return;
    EXPECT_EQ(order[k + 1], 8);
    EXPECT_EQ(order[k + 2], 7);
    EXPECT_EQ(order[k + 3], 8);   // the wrap's roll: back to aim, the man in reach
    int draw_updates = 0, first_roll = -1, second_roll = -1;
    for (const Frame& f : log) {
        if (f.action == 6) {
            EXPECT_EQ(f.anim_id, 57);
            EXPECT_EQ(f.anim_set, 1);
            EXPECT(f.pinned);
        }
        if (f.action == 8) EXPECT_EQ(f.anim_id, 64);
        if (f.action == 7) {
            EXPECT_EQ(f.anim_id, 60);
            EXPECT(f.facing < 16);
            EXPECT(f.pinned);
        }
        if (f.shots > 0) (first_roll < 0 ? first_roll : second_roll) = f.tick;
    }
    // The draw holds 10 frames at speed 1: 10 person updates (20 ticks; frames 0..9).
    for (std::size_t i = 1; i < log.size(); ++i)
        if (log[i].action == 6 && log[i].frame != log[i - 1].frame) ++draw_updates;
    EXPECT_EQ(draw_updates, 9);   // frames 1..9 after the set's frame 0
    // The release: the roll's tick shows the aim row at frame 0 (fire wrapped, SetPhase 2).
    for (const Frame& f : log)
        if (f.shots > 0) {
            EXPECT_EQ(f.action, 8);
            EXPECT_EQ(f.frame, 0);
        }
    // In reach: 8 fire frames + 1 aim update = 9 person updates = 18 ticks a shot.
    EXPECT_EQ(second_roll - first_roll, 18);
    // Aimed: the fire facing is the 16-facing quantizer at the man (0x5D7BE0 / 0x5D7FA0).
    {
        const Entity& e = w.entities().all()[att];
        const Entity& t = w.entities().all()[tgt];
        std::uint8_t want = 0, flip = 0;
        goc::core::MovementSystem::face_toward(
            96 * (t.fine_col - e.fine_col) + t.sub_x - e.sub_x,
            96 * (t.fine_row - e.fine_row) + t.sub_y - e.sub_y, 16, want, flip);
        EXPECT_EQ(static_cast<int>(e.facing), static_cast<int>(want));
    }

    // The man goes down: the goal ends from a stand phase -> put away, then stand.
    if (!all[tgt].alive) return;
    all[tgt].alive = false;
    all[tgt].action = 13;
    std::vector<int> after;
    int holster_frames = 0, last_holster_frame = -1;
    bool order_gone = false;
    for (int t = 0; t < 60; ++t) {
        one_tick(w);
        const Entity& e = w.entities().all()[att];
        if (e.action == 10) {
            EXPECT_EQ(e.anim_id, 62);
            EXPECT(e.facing < 8);
            if (e.frame != last_holster_frame) ++holster_frames;
            last_holster_frame = e.frame;
        }
        if (after.empty() || after.back() != e.action) after.push_back(e.action);
        const auto* q = w.orders().queue(att);
        if (!q || !q->has_current() || q->current()->kind != OrderKind::Shoot) {
            order_gone = true;
            break;
        }
    }
    EXPECT(order_gone);
    // The aim row of the roll's update may show one more tick; then the put-away, then stand.
    std::size_t k10 = 0;
    while (k10 < after.size() && after[k10] == 8) ++k10;
    EXPECT(k10 + 1 < after.size() && after[k10] == 10 && after[k10 + 1] == 2);
    EXPECT_EQ(holster_frames, 10);   // frames 0..9 of row 62, one a person update
    const Entity& e = w.entities().all()[att];
    EXPECT_EQ(static_cast<int>(e.action), 2);
    EXPECT_EQ(static_cast<int>(e.anim_set), 0);
    EXPECT_EQ(static_cast<int>(e.anim_id), static_cast<int>(assets().actions->anim_for(0, 2)));
    EXPECT(!w.movement().pinned(att));
    std::printf("  put-away frames %d\n", holster_frames);
}

// The constable aims without a draw (his vt+0x80 holds animSet := +0x73) and, the man
// gone, stands at once in his weapon's set (0x516A70 case 5 plays no put-away).
GOC_TEST(pt5_constable_aims_without_a_draw) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ow = shoot_world();
    EXPECT(ow.has_value());
    if (!ow) return;
    World& w = *ow;
    auto& all = mutable_all(w);
    const std::size_t cop = find_person(w, 17, 17, -2);
    const std::size_t tgt = find_person(w, 29, 31, -2);
    EXPECT(cop < all.size() && tgt < all.size());
    if (cop >= all.size() || tgt >= all.size()) return;
    stage_adjacent(w, cop, tgt);
    w.orders().clear(cop);
    w.orders().clear(tgt);
    Entity& C = all[cop];
    C.police_stats[3] = 9;   // pistol (+0x73)
    C.police_stats[1] = 8;
    C.anim_set = 0;
    C.action = 2;
    all[tgt].stealth = 255;
    all[tgt].firearms = 0;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = all[tgt].id;
    w.orders().set_order(cop, o);
    bool drew = false, aimed = false, fired = false;
    for (int t = 0; t < 80 && !fired; ++t) {
        one_tick(w);
        const Entity& e = w.entities().all()[cop];
        if (e.action == 6) drew = true;
        if (e.action == 8) {
            aimed = true;
            EXPECT_EQ(e.anim_set, 9);
            EXPECT_EQ(e.anim_id, 65);
        }
        if (e.action == 7) {
            fired = true;
            EXPECT_EQ(e.anim_id, 68);
        }
    }
    EXPECT(!drew);
    EXPECT(aimed);
    EXPECT(fired);
    if (!all[tgt].alive) return;
    all[tgt].alive = false;
    all[tgt].action = 13;
    int seen10 = 0;
    for (int t = 0; t < 10; ++t) {
        one_tick(w);
        const Entity& e = w.entities().all()[cop];
        if (e.action == 10) ++seen10;
    }
    const Entity& e = w.entities().all()[cop];
    EXPECT(seen10 <= 2);   // one person update of the put-away row, then stand
    EXPECT_EQ(static_cast<int>(e.action), 2);
    EXPECT_EQ(static_cast<int>(e.anim_set), 9);
    EXPECT(!w.movement().pinned(cop));
}

// Evidence frames (not a gate): with GOC_PT5_FRAMES=<dir>, the rifleman's Shoot through the
// street renderer (IsoView, the view the game draws; cut-away on), one PNG per person
// update, zoom 2 on his cell: frame_<tick>_a<action>_f<frame>.png.
GOC_TEST(pt5_shoot_frames_dump) {
    char dir[512] = {};
#ifdef _MSC_VER
    std::size_t dir_n = 0;
    if (getenv_s(&dir_n, dir, sizeof(dir), "GOC_PT5_FRAMES") != 0) dir_n = 0;
    if (dir_n == 0) dir[0] = '\0';
#else
    if (const char* d = std::getenv("GOC_PT5_FRAMES")) std::snprintf(dir, sizeof dir, "%s", d);
#endif
    if (!*dir) { std::printf("  (skipped: GOC_PT5_FRAMES unset)\n"); return; }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ow = shoot_world();
    EXPECT(ow.has_value());
    if (!ow) return;
    World& w = *ow;
    auto& all = mutable_all(w);
    const std::size_t att = find_person(w, 29, 31, -2);
    const std::size_t tgt = att < all.size() ? find_person(w, 29, 31, all[att].gang) : 0;
    EXPECT(att < all.size() && tgt < all.size());
    if (att >= all.size() || tgt >= all.size()) return;
    stage_adjacent(w, att, tgt);
    // A second cell of street between them reads better on screen (rifle reach is 4).
    {
        const auto* c2 = w.grid()->at(all[tgt].fine_col + 1u, all[tgt].fine_row);
        if (c2 && c2->type == 0) all[tgt].fine_col = static_cast<std::uint16_t>(all[tgt].fine_col + 1);
    }
    w.orders().clear(att);
    w.orders().clear(tgt);
    all[att].weapon = 1;
    all[att].firearms = 8;
    all[att].stealth = 255;
    all[tgt].stealth = 255;
    all[tgt].firearms = 0;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = all[tgt].id;
    w.orders().set_order(att, o);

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
    const int fc = all[att].fine_col, fr = all[att].fine_row;
    bool down = false;
    int after_down = 0;
    for (int t = 0; t < 200; ++t) {
        one_tick(w);
        if (t % 2 == 0) continue;   // person updates run on every other tick
        const Entity& e = w.entities().all()[att];
        goc::present::IsoView view(*w.grid(), *atlas, *tpl);
        view.set_furniture(&*bank);
        view.set_people(&*people);
        view.set_entities(&w.entities());
        view.set_anim_time(w.sim_ticks());
        view.set_cutaway(true);   // the walls in front of the street come down
        goc::present::Camera cam;
        cam.set_zoom(2.0f);
        float vx = 0.0f, vy = 0.0f;
        goc::present::IsoView::cell_centre_view(fc, fr, vx, vy);
        cam.set_focus(vx + 48.0f, vy - 24.0f);
        goc::present::Framebuffer fb;
        fb.w = 480;
        fb.h = 360;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{10, 12, 18, 255});
        view.render(fb, cam);
        std::vector<std::uint8_t> rgba(fb.px.size() * 4);
        for (std::size_t i = 0; i < fb.px.size(); ++i) {
            rgba[i * 4 + 0] = fb.px[i].r;
            rgba[i * 4 + 1] = fb.px[i].g;
            rgba[i * 4 + 2] = fb.px[i].b;
            rgba[i * 4 + 3] = 255;
        }
        char name[96];
        std::snprintf(name, sizeof name, "frame_%03d_a%02d_f%02d_r%02d.png", t, e.action,
                      e.frame, e.anim_id);
        EXPECT(goc::util::write_png_rgba((fs::path(dir) / name).string(), fb.w, fb.h, rgba));
        // After two rolls the man goes down, so the put-away shows too.
        if (!down && t > 70 && e.action == 8) {
            all[tgt].alive = false;
            all[tgt].action = 13;
            down = true;
        }
        if (down && ++after_down > 16) break;
    }
}

// The proposed re-pin of v2_shoot_keeps_a_target_who_rides (test_lane_v2.cpp:136), tried
// here on the same set-up (v2's tables-only Scene1, a tag-29 pistol hood two cells off a
// rider): the held target still ends the Shoot, after the put-away (row 69, 2 frames: the
// update that starts it and two that play it), after the 8th-update drop.
GOC_TEST(pt5_v2_held_rider_ends_the_shoot_after_the_put_away) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    EXPECT(static_cast<bool>(f));
    if (!f) return;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    auto combat = std::make_unique<std::optional<goc::data::HitDamageTables>>(
        goc::data::HitDamageTables::load_from_dir(dd));
    auto crime = std::make_unique<std::optional<goc::data::CrimeTable>>(
        goc::data::CrimeTable::load_from_dir(dd));
    auto wp = std::make_unique<World>();
    World& w = *wp;
    if (*combat) w.set_combat_tables(&**combat);
    if (*crime) w.set_crime_table(&**crime);
    EXPECT(w.load(secs));
    auto& all = mutable_all(w);
    const auto hood = [&](std::size_t skip, int not_gang) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (i == skip) continue;
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != 29) continue;
            if (e.gang < 0 || e.gang == not_gang) continue;
            return i;
        }
        return all.size();
    };
    const auto place = [&](std::size_t i, int c, int r) {
        for (int radius = 0; radius <= 4; ++radius)
            for (int dy = -radius; dy <= radius; ++dy)
                for (int dx = -radius; dx <= radius; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                    if (!w.movement().walkable(c + dx, r + dy)) continue;
                    all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                    all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                    all[i].sub_x = 48;
                    all[i].sub_y = 48;
                    return true;
                }
        return false;
    };
    const std::size_t atk = hood(all.size(), -2);
    EXPECT(atk < all.size());
    if (atk >= all.size()) return;
    const std::size_t vic = hood(atk, all[atk].gang);
    EXPECT(vic < all.size());
    if (vic >= all.size()) return;
    EXPECT(place(atk, 60, 60));
    EXPECT(place(vic, all[atk].fine_col + 2, all[atk].fine_row));
    all[atk].firearms = 8;
    all[atk].weapon = 9;
    all[vic].stealth = 255;
    w.orders().clear(atk);
    w.orders().clear(vic);
    all[vic].aboard = true;
    Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w.orders().assign(atk, o);
    w.debug_run_ticks(2);
    const auto* q = w.orders().queue(atk);
    const bool kept = q && q->has_current() && q->current()->kind == OrderKind::Shoot;
    EXPECT(kept || !all[vic].alive);
    if (!all[vic].alive) return;
    all[vic].custody = true;
    // (lane gaps1to1 r3): the held man is dropped at the next update whose
    // +0x44 is a multiple of 8 (0x6F22D0 L655, at most 8 person updates), then the put-away
    // (phase 5) plays and the goal pops: within 40 ticks the Shoot has ended standing.
    int ticks = 0;
    bool ended = false;
    for (; ticks < 40 && !ended; ++ticks) {
        w.debug_run_ticks(1);
        const auto* q2 = w.orders().queue(atk);
        ended = !(q2 && q2->has_current() && q2->current()->kind == OrderKind::Shoot);
    }
    std::printf("  the Shoot ended after %d ticks, action %d\n", ticks, all[atk].action);
    EXPECT(ended);
    EXPECT_EQ(static_cast<int>(all[atk].action), 2);
    all[vic].custody = false;
    all[vic].aboard = false;
}
