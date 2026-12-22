// Lane gapmisc round 8: (" round 8").
// The FireVisual (0x51CC80 / 0x51D1A0) spawns 0x30 decal particles (subtype 4, vtable 0x77F670) from the
// Damage.dat section-A record of its track, one row per update; the map's tick 0x663EF0 steps
// each with 0x51DAB0 (frame +0xF += 1, gone at the bank's frame count) before the visuals update; 0x5C8F80's
// subtype-4 arm draws them (anchor 5.1, 2/3/4 bias +0x19 / -0x67), the exterior ones through
// populate 0x5C2C30 (gated on +0x20 == flip), the interior ones in 0x5C7430's post pass.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::FireVisualTimer;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec);
}

struct Banks {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    bool ok = false;
    void load() {
        const fs::path root = fs::path(GOC_GAME_ROOT);
        if (!install_present()) return;
        pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
        if (!pal) return;
        atlas = goc::assets::TileBank::load_locations(
            (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
        tpl = goc::assets::LocationsDat::load(
            (root / "Graphics" / "Map Graphics" / "locations.dat").string());
        ok = atlas && tpl;
    }
};

// A synthetic Damage.dat (reader 0x7282D0 / 0x728400 / 0x728580 layout): record 0 (track 0) has three rows,
// the second one particle; record 1 (track 1) the same. One frameset of 16 8 x 8 frames, frame k all palette
// index 10 + k; header words w 8, h 8, xoff 3, yoff 2, wsel 0 (-> w), ybase 10.
std::vector<std::uint8_t> synthetic_damage_bytes() {
    std::vector<std::uint8_t> b;
    const auto u8 = [&](unsigned v) { b.push_back(static_cast<std::uint8_t>(v)); };
    const auto u16 = [&](unsigned v) { u8(v & 0xFF); u8((v >> 8) & 0xFF); };
    const auto u32 = [&](unsigned v) { u16(v & 0xFFFF); u16((v >> 16) & 0xFFFF); };
    u32(2);
    for (int rec = 0; rec < 2; ++rec) {
        u16(3);
        u8(0); u8(0);                      // row 0: no particles, flag 0
        u8(1); u32(0); u16(7); u16(52); u8(0);   // row 1: sprite 0, x 7, y 52 (-> 4 after the -48)
        u8(0); u8(0);                      // row 2
        u16(0);
    }
    u8(1);
    u8(16);
    for (int k = 0; k < 16; ++k) {
        u16(8); u16(8); u16(3); u16(2); u16(0); u16(10);
        u32(64);
        for (int p = 0; p < 64; ++p) u8(10 + k);
    }
    return b;
}

goc::core::CityGrid flat_grid() {
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t blk = 0; blk < 4; ++blk) {
        const std::uint32_t bc = blk % 2, br = blk / 2;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            goc::core::Cell c;
            c.type = 0;
            c.cls = goc::core::CellClass::EmptyLot;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return goc::core::CityGrid::from_generated(2, 2, std::move(cells), {}, {});
}

constexpr int kW = 256, kH = 256;
constexpr goc::assets::Rgba kBg{10, 12, 18, 255};

goc::present::Framebuffer render_at(goc::present::IsoView& view, int fc, int fr, bool flipped) {
    goc::present::Camera cam;
    float fx = 0.0f, fy = 0.0f;
    goc::present::IsoView::cell_centre_view(fc, fr, fx, fy);
    cam.set_focus(fx, fy);
    cam.set_flipped(flipped);
    goc::present::Framebuffer fb;
    fb.w = kW;
    fb.h = kH;
    fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
    view.render(fb, cam);
    return fb;
}

struct Diff {
    int n = 0, x0 = kW, y0 = kH, x1 = -1, y1 = -1;
    bool all_colour = true;   // every differing pixel is `want`
};

Diff diff_of(const goc::present::Framebuffer& a, const goc::present::Framebuffer& b,
             goc::assets::Rgba want) {
    Diff d;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const auto& p = a.px[static_cast<std::size_t>(y) * kW + x];
            const auto& q = b.px[static_cast<std::size_t>(y) * kW + x];
            if (p.r == q.r && p.g == q.g && p.b == q.b) continue;
            ++d.n;
            d.x0 = std::min(d.x0, x);
            d.y0 = std::min(d.y0, y);
            d.x1 = std::max(d.x1, x);
            d.y1 = std::max(d.y1, y);
            if (q.r != want.r || q.g != want.g || q.b != want.b) d.all_colour = false;
        }
    return d;
}

FireVisualTimer visual(std::uint16_t col, std::uint16_t row, int frame, std::uint8_t track,
                       std::uint8_t blocks) {
    FireVisualTimer t;
    t.col = col;
    t.row = row;
    t.frame = static_cast<std::uint8_t>(frame);
    t.flag_frame = track == 0 ? 1 : 15;
    t.calls = static_cast<std::uint8_t>((blocks & 1) + ((blocks >> 1) & 1));
    t.track = track;
    t.blocks = blocks;
    return t;
}

}  // namespace

// The constants the sim keeps for the object's life are the stock file's: 166 / 94 rows, the flag on
// row 1 / row 15 only, every decal sprite word 0 (the one bank), 16 frames (0x51D1A0, 0x51DAB0).
GOC_TEST(gapmisc8_the_flame_tracks_are_the_stock_damage_sections) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const fs::path root = fs::path(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto dmg = goc::assets::DamageBank::load((root / "Graphics" / "Damage.dat").string(), *pal);
    EXPECT(dmg.has_value());
    if (!dmg) return;
    EXPECT_EQ(dmg->states().size(), std::size_t{2});
    for (std::size_t t = 0; t < 2; ++t) {
        const auto& subs = dmg->states()[t].subs;
        EXPECT_EQ(subs.size(), static_cast<std::size_t>(FireVisualTimer::kTrackRows[t]));
        for (std::size_t r = 0; r < subs.size(); ++r) {
            const bool flag_row = r == (t == 0 ? 1u : 15u);
            EXPECT_EQ(subs[r].tail != 0, flag_row);
            for (std::uint32_t a : subs[r].arr_a) EXPECT_EQ(a & 0xFFFFu, 0u);
        }
    }
    EXPECT_EQ(dmg->framesets().size(), std::size_t{1});
    EXPECT_EQ(dmg->framesets()[0].size(), static_cast<std::size_t>(FireVisualTimer::kBankFrames));
}

// 0x51CC80: a state-2 object is track 0 on the struck cell; a state-3 object is track 1 with the x - 1 /
// x + 1 cells (this[4] / this[6]), the one that is off the map left out (0x402851 gives 0, L48 / L51).
GOC_TEST(gapmisc8_a_new_flame_takes_its_track_and_blocks_from_the_state) {
    if (!install_present() || !fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios")) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    EXPECT(static_cast<bool>(f));
    if (!f) return;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    EXPECT(w.load(secs));
    auto* g = const_cast<goc::core::CityGrid*>(w.grid());
    const auto prep = [&](std::uint16_t x, std::uint16_t y) -> goc::core::Cell& {
        goc::core::Cell& c = *g->at_mutable(x, y);
        c.type = 8;
        c.master_col = 0xFFFF;
        c.master_row = 0xFFFF;
        c.works_state = 0;
        c.civic_kind = 0xFF;
        c.levels = {111, 422};
        c.level_lifts = {0, 2};
        c.props.clear();
        return c;
    };
    struct Rng : goc::core::IRng {
        std::uint32_t next_u32() override { return 0; }
        void seed(std::uint32_t) override {}
    } rng;
    goc::core::FireContext fc;
    fc.grid = g;
    {
        goc::core::FireSystem fire;
        prep(32, 21);
        fire.cell_violence_event(fc, 32, 21, 2, 0, rng);   // the molotov: state 2
        EXPECT_EQ(fire.fire_visuals().size(), std::size_t{1});
        if (fire.fire_visuals().size() == 1) {
            EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].track), 0);
            EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].blocks), 1);
            EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].calls), 1);
        }
    }
    {
        goc::core::FireSystem fire;
        prep(0, 21);   // west edge: no x - 1 cell
        fire.cell_violence_event(fc, 0, 21, 1, 0, rng);   // the blaze: state 3
        EXPECT_EQ(fire.fire_visuals().size(), std::size_t{1});
        if (fire.fire_visuals().size() == 1) {
            EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].track), 1);
            EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].blocks), 2);
            EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].calls), 1);
        }
    }
}

// One particle, row 1 of track 1 (block 1 on the x - 1 cell): spawned by update 1 (frame 2 = two updates
// done), frame +0xF = updates since (F - 2), gone at the bank's 16 frames (0x51DAB0): drawn at F = 2
// (frame 0) .. 17 (frame 15), not at F = 1 (row 0 is empty) or F = 18 (frame 16).
GOC_TEST(gapmisc8_a_flame_particle_steps_a_frame_per_update_and_leaves_at_the_bank_count) {
    Banks banks;
    banks.load();
    if (!banks.ok) { std::printf("  (skipped: no install)\n"); return; }
    auto dmg = goc::assets::DamageBank::parse(synthetic_damage_bytes(), *banks.pal);
    EXPECT(dmg.has_value());
    if (!dmg) return;
    auto grid = flat_grid();
    goc::present::IsoView cold(grid, *banks.atlas, *banks.tpl);
    cold.set_damage(&*dmg);
    const auto fb_cold = render_at(cold, 5, 5, false);
    std::vector<FireVisualTimer> vis(1);
    goc::present::IsoView hot(grid, *banks.atlas, *banks.tpl);
    hot.set_damage(&*dmg);
    hot.set_fire_visuals(&vis);
    for (int F : {1, 2, 3, 9, 17, 18, 19}) {
        vis[0] = visual(6, 5, F, 1, 1);
        const int age = F - 2;
        const bool alive = F >= 2 && age < 16;
        const auto want = (*banks.pal)[static_cast<std::uint8_t>(10 + (alive ? age : 0))];
        const Diff e = diff_of(fb_cold, render_at(hot, 5, 5, false), want);
        std::printf("  F=%d age=%d alive=%d diff=%d colour_ok=%d\n", F, age, alive ? 1 : 0, e.n,
                    e.all_colour ? 1 : 0);
        if (alive) {
            EXPECT_EQ(e.n, 64);   // the whole 8 x 8 sprite shows (no other draw covers it)
            EXPECT(e.all_colour);
        } else {
            EXPECT_EQ(e.n, 0);
        }
    }
    // The frame number is the particle's age: the first and the last frame read different palette
    // entries, so the colour pin above tells them apart.
    EXPECT((*banks.pal)[10].r != (*banks.pal)[25].r || (*banks.pal)[10].g != (*banks.pal)[25].g ||
           (*banks.pal)[10].b != (*banks.pal)[25].b);
}

// The anchor: 5.1 (x = 32 * e5 + subX + subY + the particle's +0x18, y0 = 32 * (e6 - 2) + ((subY - subX) >> 1),
// bias +0x19 (+0x2D for the sprite word 31), y -= +0x1C = section-A y - 48) and 5.2 (left = X + xoff -
// (w >> 1), top = Y + yoff + h - ybase), block 1's sub point (0x34, 0x2C), on the cell (5, 5): a3 = 30, a4 = 0.
GOC_TEST(gapmisc8_the_particle_anchor_is_the_subtype_4_arm_of_0x5c8f80) {
    Banks banks;
    banks.load();
    if (!banks.ok) { std::printf("  (skipped: no install)\n"); return; }
    auto dmg = goc::assets::DamageBank::parse(synthetic_damage_bytes(), *banks.pal);
    EXPECT(dmg.has_value());
    if (!dmg) return;
    auto grid = flat_grid();
    goc::present::IsoView cold(grid, *banks.atlas, *banks.tpl);
    cold.set_damage(&*dmg);
    goc::present::IsoView hot(grid, *banks.atlas, *banks.tpl);
    hot.set_damage(&*dmg);
    std::vector<FireVisualTimer> vis(1);
    vis[0] = visual(6, 5, 2, 1, 1);
    hot.set_fire_visuals(&vis);
    const Diff d = diff_of(render_at(cold, 5, 5, false), render_at(hot, 5, 5, false),
                           (*banks.pal)[10]);
    EXPECT_EQ(d.n, 64);
    const int a3 = 30, a4 = 0;
    const int ax = 32 * a3 + 0x34 + 0x2C + 7;
    const int ay = 32 * (a4 - 2) + ((0x2C - 0x34) >> 1) + 0x19 - 16 * (a3 & 1) - (52 - 48);
    const int ix = ax + 3 - (8 >> 1);
    const int iy = ay + 2 + 8 - 10;
    goc::present::Camera cam;
    float cx = 0.0f, cy = 0.0f;
    goc::present::IsoView::cell_centre_view(5, 5, cx, cy);
    cam.set_focus(cx, cy);
    float sx = 0.0f, sy = 0.0f;
    cam.world_to_screen(static_cast<float>(ix), static_cast<float>(iy), static_cast<float>(kW),
                        static_cast<float>(kH), sx, sy);
    EXPECT_EQ(d.x0, static_cast<int>(std::floor(sx)));
    EXPECT_EQ(d.y0, static_cast<int>(std::floor(sy)));
}

// Populate 0x5C2C30: an exterior decal is a render entry only when its +0x20 equals the
// flip: block 1's (the x - 1 cell's) show unflipped, block 2's (the x + 1 cell's) mirrored.
GOC_TEST(gapmisc8_exterior_particles_follow_the_flip_by_block) {
    Banks banks;
    banks.load();
    if (!banks.ok) { std::printf("  (skipped: no install)\n"); return; }
    auto dmg = goc::assets::DamageBank::parse(synthetic_damage_bytes(), *banks.pal);
    EXPECT(dmg.has_value());
    if (!dmg) return;
    auto grid = flat_grid();
    goc::present::IsoView cold(grid, *banks.atlas, *banks.tpl);
    cold.set_damage(&*dmg);
    goc::present::IsoView hot(grid, *banks.atlas, *banks.tpl);
    hot.set_damage(&*dmg);
    std::vector<FireVisualTimer> vis(1);
    hot.set_fire_visuals(&vis);
    const auto want = (*banks.pal)[10];
    const auto cold_n = render_at(cold, 5, 5, false);
    const auto cold_f = render_at(cold, 5, 5, true);
    // Block 1 on cell (5, 5) (visual at x = 6).
    vis[0] = visual(6, 5, 2, 1, 1);
    EXPECT_EQ(diff_of(cold_n, render_at(hot, 5, 5, false), want).n, 64);
    EXPECT_EQ(diff_of(cold_f, render_at(hot, 5, 5, true), want).n, 0);
    // Block 2 on cell (5, 5) (visual at x = 4).
    vis[0] = visual(4, 5, 2, 1, 2);
    EXPECT_EQ(diff_of(cold_n, render_at(hot, 5, 5, false), want).n, 0);
    EXPECT_EQ(diff_of(cold_f, render_at(hot, 5, 5, true), want).n, 64);
    // A block bit that is clear spawns nothing there.
    vis[0] = visual(4, 5, 2, 1, 1);   // block 1 -> cell (3, 5): off this view's cell
    EXPECT_EQ(diff_of(cold_f, render_at(hot, 5, 5, true), want).n, 0);
}

// 0x5C7430: the interior decals (a state-2 object's, +0x28 == 0) are drawn after the layers of a
// built cell that is in works state 2 with its bit 14 (v156); a state 1 or a flat cell draws none.
GOC_TEST(gapmisc8_interior_particles_draw_on_a_state_2_built_cell_only) {
    Banks banks;
    banks.load();
    if (!banks.ok) { std::printf("  (skipped: no install)\n"); return; }
    auto dmg = goc::assets::DamageBank::parse(synthetic_damage_bytes(), *banks.pal);
    EXPECT(dmg.has_value());
    if (!dmg) return;
    const auto make = [&](std::uint8_t type, std::uint8_t state, bool bit14) {
        auto cells = flat_grid().cells();   // copy
        for (auto& c : cells)
            if (c.fine_col == 5 && c.fine_row == 5) {
                c.type = type;
                c.works_state = state;
                c.works_bit14 = bit14;
            }
        return goc::core::CityGrid::from_generated(2, 2, std::move(cells), {}, {});
    };
    std::vector<FireVisualTimer> vis(1);
    vis[0] = visual(5, 5, 2, 0, 1);
    const auto want = (*banks.pal)[10];
    int drawn = -1;
    for (int k = 0; k < 4; ++k) {
        const std::uint8_t type = k == 3 ? 0 : 3;
        const std::uint8_t state = k == 1 ? 1 : 2;
        const bool bit14 = k != 2;
        auto grid = make(type, state, bit14);
        goc::present::IsoView hot(grid, *banks.atlas, *banks.tpl);
        hot.set_damage(&*dmg);
        goc::present::IsoView cold(grid, *banks.atlas, *banks.tpl);
        cold.set_damage(&*dmg);
        hot.set_fire_visuals(&vis);
        const Diff d = diff_of(render_at(cold, 5, 5, false), render_at(hot, 5, 5, false), want);
        std::printf("  type %d state %d bit14 %d -> %d px\n", type, state, bit14 ? 1 : 0, d.n);
        if (k == 0) {
            drawn = d.n;
            EXPECT(d.n > 0);   // type 3, state 2, bit 14: drawn
        } else {
            EXPECT_EQ(d.n, 0);   // state 1 / no bit / a flat cell: nothing
        }
    }
    (void)drawn;
}
