// (render_audio): pins.
//
// City Plan 0x40 event icons (0x4EE5B0) + 540b the
//          Rooftop badge adds the frame hotspot (0x6A0820).
// block+0x73 / +0x72 security / hostility (0x555F30, 0x555C10,
//          0x558C70, 0x4EB070) and the draw's stored-byte arms.
// A gang-run lot's record is the gang command (0x5A4400).
// The off-map ring is the stock 40 x 32 (0x4EE5B0).
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "core/map/territory_planes.h"
#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/spr_font.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/msg_reader.h"
#include "core/sim/block_overlays.h"
#include "core/sim/gang.h"
#include "game/ui/plan_overlays.h"
#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"
#include "test_framework.h"

namespace {

using goc::assets::Rgba;
using goc::core::Cell;
using goc::core::CityGrid;

goc::assets::Palette make_pal() {
    std::array<Rgba, 256> e{};
    for (int i = 0; i < 256; ++i)
        e[static_cast<std::size_t>(i)] = Rgba{static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(255 - i),
                                              static_cast<std::uint8_t>(i ^ 0x55), 255};
    return goc::assets::Palette::from_entries(e, true);
}

struct FrameSpec {
    std::uint16_t w, h;
    std::int16_t hx, hy;
    std::uint8_t colour;
};

// A .spr with solid frames (palette index `colour`).
goc::assets::SpriteBank make_bank(const std::vector<FrameSpec>& fr, const goc::assets::Palette& pal) {
    std::size_t px = 0;
    for (const auto& f : fr) px += static_cast<std::size_t>(f.w) * f.h;
    std::vector<std::uint8_t> b(4 + fr.size() * 16 + px, 0);
    const std::uint32_t count = static_cast<std::uint32_t>(fr.size());
    std::memcpy(b.data(), &count, 4);
    std::uint32_t off = static_cast<std::uint32_t>(4 + fr.size() * 16);
    for (std::size_t i = 0; i < fr.size(); ++i) {
        std::uint8_t* e = b.data() + 4 + i * 16;
        std::memcpy(e + 0, &fr[i].w, 2);
        std::memcpy(e + 2, &fr[i].h, 2);
        std::memcpy(e + 4, &fr[i].hx, 2);
        std::memcpy(e + 6, &fr[i].hy, 2);
        std::memcpy(e + 12, &off, 4);
        const std::size_t n = static_cast<std::size_t>(fr[i].w) * fr[i].h;
        std::memset(b.data() + off, fr[i].colour, n);
        off += static_cast<std::uint32_t>(n);
    }
    return *goc::assets::SpriteBank::decode(b, pal);
}

// A w x h-block city of empty cells (block-major, sub row-major).
std::vector<Cell> make_cells(std::uint32_t w, std::uint32_t h) {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < w * h; ++blk) {
        const std::uint32_t bc = blk % w, br = blk / w;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.cls = goc::core::CellClass::EmptyLot;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return cells;
}

Cell& cell_at(std::vector<Cell>& cells, std::uint32_t w, std::uint32_t fc, std::uint32_t fr) {
    const std::uint32_t blk = (fr / 5) * w + fc / 5;
    return cells[blk * 25 + (fr % 5) * 5 + fc % 5];
}

goc::present::Framebuffer make_fb(int w, int h) {
    goc::present::Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.assign(static_cast<std::size_t>(w) * h, Rgba{1, 2, 3, 255});
    return fb;
}

bool is_pal(const goc::present::Framebuffer& fb, int x, int y, const goc::assets::Palette& pal, int idx) {
    const Rgba p = fb.px[static_cast<std::size_t>(y) * fb.w + x];
    return p.r == pal[static_cast<std::uint8_t>(idx)].r && p.g == pal[static_cast<std::uint8_t>(idx)].g &&
           p.b == pal[static_cast<std::uint8_t>(idx)].b;
}

}  // namespace

GOC_TEST(w51_540_city_plan_event_icons_stack_in_slot_order) {
    const auto pal = make_pal();
    auto cells = make_cells(1, 1);
    // slot = subRow + 5 * subCol (column-major): sub (col 0,row 1) = slot 1,
    // sub (col 1,row 0) = slot 5.
    cell_at(cells, 1, 0, 1).event_flags = 2;   // fr 7
    cell_at(cells, 1, 1, 0).event_flags = 1;   // fr 6, drawn later = on top
    const CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    const auto tiles = goc::assets::TileBank::decode_fixed(std::vector<std::uint8_t>(1024, 9), 32, 32, pal);
    const auto hq = make_bank({{1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20},
                               {4, 4, 0, 0, 30}, {4, 4, 0, 0, 40}, {4, 4, 0, 1, 50}, {4, 4, 0, 0, 60}},
                              pal);
    goc::present::CityPlanArt art;
    art.tiles = &tiles;
    art.hq = &hq;
    art.pal = &pal;
    goc::present::CityPlanFrame f;
    f.layers = goc::present::CityPlanView::kLayerEvents;
    auto fb = make_fb(32, 32);
    goc::present::CityPlanView(grid, art).render(fb, 0, 0, 32, 32, f);
    // Both icons at (6, 6); fr 6 has hotspot (0,1) so it starts one row lower
    // and is on top where it overlaps: (6,6) is fr 7's, (6,7) fr 6's.
    EXPECT(is_pal(fb, 6, 6, pal, 60));
    EXPECT(is_pal(fb, 6, 7, pal, 50));
    EXPECT(is_pal(fb, 9, 10, pal, 50));
    // Layer off: no icon.
    f.layers = 0;
    auto fb2 = make_fb(32, 32);
    goc::present::CityPlanView(grid, art).render(fb2, 0, 0, 32, 32, f);
    EXPECT(!is_pal(fb2, 6, 6, pal, 60));
    EXPECT(!is_pal(fb2, 6, 7, pal, 50));
}

GOC_TEST(w51_540_city_plan_event_priority_and_hotspot) {
    const auto pal = make_pal();
    auto cells = make_cells(1, 1);
    cell_at(cells, 1, 2, 2).event_flags = 0x40 | 4;   // bit 4 beats 0x40: fr 5
    const CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    const auto tiles = goc::assets::TileBank::decode_fixed(std::vector<std::uint8_t>(1024, 9), 32, 32, pal);
    const auto hq = make_bank({{1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20},
                               {3, 3, 0, 0, 30}, {3, 3, 2, 1, 40}, {3, 3, 0, 0, 50}, {3, 3, 0, 0, 60}},
                              pal);
    goc::present::CityPlanArt art;
    art.tiles = &tiles;
    art.hq = &hq;
    art.pal = &pal;
    goc::present::CityPlanFrame f;
    f.layers = 0x40;
    auto fb = make_fb(32, 32);
    goc::present::CityPlanView(grid, art).render(fb, 0, 0, 32, 32, f);
    // Top-left = (6 + hot_x, 6 + hot_y) = (8, 7).
    EXPECT(is_pal(fb, 8, 7, pal, 40));
    EXPECT(is_pal(fb, 10, 9, pal, 40));
    EXPECT(!is_pal(fb, 7, 7, pal, 40));
    EXPECT(!is_pal(fb, 8, 6, pal, 40));
}

GOC_TEST(w51_544_city_plan_ring_is_stock_40x32) {
    using goc::present::CityPlanView;
    EXPECT_EQ(CityPlanView::border_frame(40, 3), 1);
    EXPECT_EQ(CityPlanView::border_frame(39, -1), 2);
    EXPECT_EQ(CityPlanView::border_frame(10, 32), 3);
    EXPECT_EQ(CityPlanView::border_frame(40, 32), 7);
    EXPECT_EQ(CityPlanView::border_frame(41, 3), -1);
    EXPECT_EQ(CityPlanView::border_frame(-1, -1), 4);
    // A 4x3 city: the top edge tile is at row -1 for columns 0..39 (past the
    // city's own width), the right tile only at column 40.
    const auto pal = make_pal();
    const CityGrid grid = CityGrid::from_generated(4, 3, make_cells(4, 3), {}, {});
    const auto tiles = goc::assets::TileBank::decode_fixed(std::vector<std::uint8_t>(1024, 9), 32, 32, pal);
    std::vector<std::uint8_t> bt;
    for (int k = 0; k < 8; ++k) bt.insert(bt.end(), 1024, static_cast<std::uint8_t>(100 + k));
    const auto borders = goc::assets::TileBank::decode_fixed(bt, 32, 32, pal);
    goc::present::CityPlanArt art;
    art.tiles = &tiles;
    art.borders = &borders;
    art.pal = &pal;
    goc::present::CityPlanFrame f;
    f.cam_x = 0;
    f.cam_y = -32;   // block row -1 on screen row 0
    auto fb = make_fb(32 * 8, 32 * 4);
    goc::present::CityPlanView(grid, art).render(fb, 0, 0, fb.w, fb.h, f);
    // Block (6, -1) is past the 4-wide city but inside the 40-wide ring: the
    // top tile (fr 2). Block (4, 1) (off-map right of W) is black: the right
    // tile belongs to column 40.
    EXPECT(is_pal(fb, 32 * 6 + 5, 5, pal, 102));
    EXPECT(is_pal(fb, 32 * 4 + 5, 32 * 2 + 5, pal, 0));
}

GOC_TEST(w51_542_gang_run_lot_reads_the_command) {
    using goc::present::RooftopView;
    std::vector<goc::core::GangDef> gangs(4);
    gangs[2].hostility = {128, 200, 128, 128};
    Cell m;
    m.runner_gang = 2;
    m.runner_entity = 0;
    m.occupied = false;
    EXPECT_EQ(RooftopView::hostility(m, 1, nullptr, &gangs), (200 + 256) >> 1);
    gangs[2].hostility[1] = 106;
    EXPECT_EQ(RooftopView::hostility(m, 1, nullptr, &gangs), 181);
    // Without the command table: still no record (the old 3-argument form).
    EXPECT_EQ(RooftopView::hostility(m, 1, nullptr), -1);
    // A keeper-run lot reads the keeper bytes (runner_gang -1).
    Cell k;
    k.occupied = true;
    k.occ_hostility[1] = 200;
    k.occ_fear[1] = 40;
    EXPECT_EQ(RooftopView::hostility(k, 1, nullptr, &gangs), 208);
    // The gang command beats the keeper bytes (cell_owner_of order).
    m.occupied = true;
    m.occ_hostility[1] = 10;
    EXPECT_EQ(RooftopView::hostility(m, 1, nullptr, &gangs), 181);
}

namespace {

// A 1x1 city whose inner lots are given as (col,row) in 1..3.
struct Lot {
    std::uint32_t c, r;
    std::uint8_t type;
};

}  // namespace

GOC_TEST(w51_541_block_security_is_ceil_avg_of_local_lots) {
    auto cells = make_cells(1, 1);
    const int local = 1;
    auto set = [&](std::uint32_t c, std::uint32_t r, std::uint8_t type, int run, int racket) {
        Cell& x = cell_at(cells, 1, c, r);
        x.type = type;
        x.runner_gang = static_cast<std::int8_t>(run);
        x.racket_gang = static_cast<std::int8_t>(racket);
    };
    set(1, 1, 2, local, -1);    // owned
    set(2, 2, 4, -1, local);    // racket-held
    set(3, 3, 2, 3, -1);        // a rival's: does not count
    set(1, 3, 10, local, -1);   // type 10: never counted
    // Men standing: 3 gang-1 men on (1,1), 4 on (2,2).
    std::vector<goc::core::Entity> ents;
    auto man = [&](std::uint16_t fc, std::uint16_t fr, int gang) {
        goc::core::Entity e;
        e.kind = goc::core::EntityKind::Person;
        e.raw_tag = 0x1D;
        e.gang = gang;
        e.fine_col = fc;
        e.fine_row = fr;
        ents.push_back(e);
    };
    for (int i = 0; i < 3; ++i) man(1, 1, local);
    for (int i = 0; i < 4; ++i) man(2, 2, local);
    CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    // (3 + 4 + 1) / 2 = 4: the ceiling average of 3 and 4.
    EXPECT_EQ(goc::core::block_security_value(grid, 0, local, &ents), 4);
    // No local lot at all: 0xFF.
    EXPECT_EQ(goc::core::block_security_value(grid, 0, 0, &ents), 0xFF);
}

GOC_TEST(w51_541_block_hostility_avg_zero_and_gate) {
    auto cells = make_cells(1, 1);
    const int local = 0;
    {
        Cell& k = cell_at(cells, 1, 1, 1);   // a keeper lot, known
        k.type = 2;
        k.occupied = true;
        k.occ_hostility[0] = 200;
        k.occ_fear[0] = 40;                  // (200-40+256)>>1 = 208
        k.known_mask = 1;
        Cell& g = cell_at(cells, 1, 2, 2);   // a gang-run lot, known
        g.type = 2;
        g.runner_gang = 3;
        g.known_mask = 1;
        Cell& t = cell_at(cells, 1, 3, 3);   // known type 10: gate yes, never summed
        t.type = 10;
        t.known_mask = 1;
    }
    std::vector<goc::core::GangDef> gangs(4);
    gangs[3].hostility = {106, 128, 128, 128};   // (106+256)>>1 = 181
    CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    // (208 + 181 + 1) / 2 = 195: the ceiling average.
    EXPECT_EQ(goc::core::block_hostility_value(grid, 0, local, nullptr, &gangs), 195);
    EXPECT(goc::core::block_any_known_lot(grid, 0, local));
    EXPECT(!goc::core::block_any_known_lot(grid, 0, 2));
    // Known lots but no record: byte 0.
    auto c2 = make_cells(1, 1);
    cell_at(c2, 1, 1, 1).type = 2;
    cell_at(c2, 1, 1, 1).known_mask = 1;
    CityGrid g2 = CityGrid::from_generated(1, 1, std::move(c2), {}, {});
    EXPECT_EQ(goc::core::block_hostility_value(g2, 0, local, nullptr, &gangs), 0);
    EXPECT(goc::core::block_any_known_lot(g2, 0, local));
}

GOC_TEST(w51_541_draw_reads_stored_bytes_and_refreshes_on_the_row) {
    namespace ui = goc::game::ui;
    const auto pal = make_pal();
    auto cells = make_cells(1, 1);
    const int local = 0;
    Cell& k = cell_at(cells, 1, 1, 1);
    k.type = 2;
    k.occupied = true;
    k.occ_hostility[0] = 255;
    k.occ_fear[0] = 0;   // 255 -> (255+256)>>1 = 255 -> ramp[7]
    k.known_mask = 1;
    CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    // A eco overlay so a tint paints (COLORFILL under a keyed overlay tile).
    const auto tiles = goc::assets::TileBank::decode_fixed(std::vector<std::uint8_t>(1024, 9), 32, 32, pal);
    std::vector<std::uint8_t> eco(1024, 0);
    eco[0] = 77;   // one opaque pixel; the rest transparent (index 0)
    const auto ecob = goc::assets::TileBank::decode_fixed(eco, 32, 32, pal);
    // eco is indexed by block zone 58 by default, so give a 59-tile bank.
    std::vector<std::uint8_t> eco59;
    for (int i = 0; i < 59; ++i) eco59.insert(eco59.end(), eco.begin(), eco.end());
    const auto eco_bank = goc::assets::TileBank::decode_fixed(eco59, 32, 32, pal);
    (void)ecob;
    goc::present::CityPlanArt art;
    art.tiles = &tiles;
    art.eco = &eco_bank;
    art.pal = &pal;
    goc::present::CityPlanFrame f;
    f.local_gang = local;
    f.layers = goc::present::RooftopView::kLayerHostility;
    const std::vector<goc::core::GangDef> gangs(4);
    ui::WorldPlanHook hook(grid, local, nullptr, &gangs);
    const goc::present::CityPlanView view(grid, art);
    // Stored byte still 0 (the block ctor): ramp[0] = 0x7C.
    auto fb = make_fb(32, 32);
    view.render(fb, 0, 0, 32, 32, f);
    EXPECT(is_pal(fb, 10, 10, pal, goc::present::RooftopView::kRamp[0]));
    // A draw whose rotating row is the block's screen row refreshes it first.
    f.hook = &hook;
    f.refresh_row = 0;
    auto fb2 = make_fb(32, 32);
    view.render(fb2, 0, 0, 32, 32, f);
    EXPECT_EQ(grid.block_hostility(0), 255);
    EXPECT(is_pal(fb2, 10, 10, pal, goc::present::RooftopView::kRamp[7]));
    // A different row leaves the stored byte alone (stale on purpose).
    grid.set_block_hostility(0, 0);
    f.refresh_row = 3;
    auto fb3 = make_fb(32, 32);
    view.render(fb3, 0, 0, 32, 32, f);
    EXPECT_EQ(grid.block_hostility(0), 0);
    // The create-time refresh-all runs both bytes over every block.
    goc::core::refresh_all_block_overlays(grid, local, nullptr, &gangs);
    EXPECT_EQ(grid.block_hostility(0), 255);
    EXPECT_EQ(grid.block_security(0), 0xFF);   // no local-owned lot
}

GOC_TEST(w51_541_row_clock_wraps_at_block_rows) {
    namespace ui = goc::game::ui;
    ui::PlanRowClock::row() = 0;
    for (int i = 0; i < 31; ++i) ui::PlanRowClock::advance(32);
    EXPECT_EQ(ui::PlanRowClock::row(), 31);
    ui::PlanRowClock::advance(32);
    EXPECT_EQ(ui::PlanRowClock::row(), 0);
}

GOC_TEST(w51_540b_rooftop_event_badge_adds_the_hotspot) {
    namespace fs = std::filesystem;
    const fs::path root = GOC_GAME_ROOT;
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    if (!tpl) {
        std::printf("  [skip] no locations.dat\n");
        return;
    }
    const auto pal = make_pal();
    auto cells = make_cells(1, 1);
    cell_at(cells, 1, 0, 0).event_flags = 2;   // fr 7, hot (3,0)
    const CityGrid grid = CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    const auto roofs = goc::assets::TileBank::decode_fixed(std::vector<std::uint8_t>(20 * 20 * 4, 9), 20, 20, pal);
    const auto hq = make_bank({{1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20},
                               {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {1, 1, 0, 0, 20}, {6, 6, 3, 0, 60}},
                              pal);
    goc::present::RooftopArt art;
    art.roofs = &roofs;
    art.templates = &*tpl;
    art.hq = &hq;
    art.pal = &pal;
    goc::present::RooftopFrame f;
    f.layers = goc::present::RooftopView::kLayerEvents;
    auto fb = make_fb(100, 100);
    goc::present::RooftopView(grid, art).render(fb, 0, 0, 100, 100, f, nullptr);
    EXPECT(is_pal(fb, 3, 0, pal, 60));
    EXPECT(!is_pal(fb, 2, 0, pal, 60));
}

// ---- -------------------------------------------------------------

namespace {

// A w x h city with gang `g` claiming (claimed blocks) and a known g-run lot
// in the inner 3x3 of every block in `shown`.
CityGrid territory_grid(std::uint32_t w, std::uint32_t h, const std::vector<std::pair<int, int>>& claimed,
                        const std::vector<std::pair<int, int>>& shown, int g, int local) {
    auto cells = make_cells(w, h);
    for (const auto& b : shown) {
        Cell& c = cell_at(cells, w, 5 * b.first + 2, 5 * b.second + 2);
        c.type = 2;
        c.runner_gang = static_cast<std::int8_t>(g);
        c.known_mask = static_cast<std::uint8_t>(1u << local);
    }
    CityGrid grid = CityGrid::from_generated(w, h, std::move(cells), {}, {});
    for (const auto& b : claimed)
        (*grid.block_claims_mutable(static_cast<std::uint32_t>(b.first), static_cast<std::uint32_t>(b.second)))
            [static_cast<std::size_t>(g)] = 1;
    return grid;
}

}  // namespace

GOC_TEST(w51_543_planes_frozen_between_rebuilds) {
    CityGrid grid = territory_grid(6, 6, {{3, 3}}, {{3, 3}}, 2, 0);
    goc::core::rebuild_territory_planes(grid, 0);
    EXPECT_EQ(grid.zone_plane_at(2, 3, 3), 15);
    // A new claim + shown lot at (4,3): the stored plane is unchanged...
    (*grid.block_claims_mutable(4, 3))[2] = 1;
    {
        Cell* c = grid.at_mutable(5 * 4 + 2, 5 * 3 + 2);
        c->type = 2;
        c->runner_gang = 2;
        c->known_mask = 1;
    }
    EXPECT_EQ(grid.zone_plane_at(2, 3, 3), 15);
    EXPECT_EQ(grid.zone_plane_at(2, 4, 3), 0);
    // ...until the next rebuild: (3,3) loses bit 8 (right), (4,3) bit 4 (left).
    goc::core::rebuild_territory_planes(grid, 0);
    EXPECT_EQ(grid.zone_plane_at(2, 3, 3), 15 & ~8);
    EXPECT_EQ(grid.zone_plane_at(2, 4, 3), 15 & ~4);
}

GOC_TEST(w51_543_neighbour_needs_visibility) {
    // (4,3) is claimed but shows no known cell: it is not "held", so (3,3)
    // keeps its right edge.
    CityGrid grid = territory_grid(6, 6, {{3, 3}, {4, 3}}, {{3, 3}}, 2, 0);
    goc::core::rebuild_territory_planes(grid, 0);
    EXPECT_EQ(grid.zone_plane_at(2, 3, 3), 15);
    EXPECT_EQ(grid.zone_plane_at(2, 4, 3), 0);
}

GOC_TEST(w51_543_diagonal_corner_ticks_and_shows_gang_veto) {
    // (3,3) held with up (3,2) and left (2,3) held: the up-left corner tick
    // 0x10 needs the diagonal (2,2) neither claimed nor shown.
    const std::vector<std::pair<int, int>> core3 = {{3, 3}, {3, 2}, {2, 3}};
    CityGrid a = territory_grid(6, 6, core3, core3, 1, 0);
    goc::core::rebuild_territory_planes(a, 0);
    EXPECT_EQ(a.zone_plane_at(1, 3, 3) & 0x10, 0x10);
    // The diagonal shows the gang (a known g-run cell) with NO claim byte:
    // retail's test needs both false, so the tick is gone.
    auto shown = core3;
    CityGrid b = territory_grid(6, 6, core3, core3, 1, 0);
    {
        Cell* c = b.at_mutable(5 * 2 + 2, 5 * 2 + 2);
        c->type = 2;
        c->runner_gang = 1;
        c->known_mask = 1;
    }
    goc::core::rebuild_territory_planes(b, 0);
    EXPECT_EQ(b.zone_plane_at(1, 3, 3) & 0x10, 0);
    (void)shown;
}

GOC_TEST(w51_543_views_draw_the_stored_plane_bits) {
    const auto pal = make_pal();
    CityGrid grid = territory_grid(2, 2, {{0, 0}}, {{0, 0}}, 0, 0);
    const auto tiles = goc::assets::TileBank::decode_fixed(std::vector<std::uint8_t>(1024, 9), 32, 32, pal);
    goc::present::CityPlanArt art;
    art.tiles = &tiles;
    art.pal = &pal;
    goc::present::CityPlanFrame f;
    f.layers = goc::present::CityPlanView::kLayerTerritory;
    f.local_gang = 0;
    const auto edge_px = [&]() {
        auto fb = make_fb(64, 64);
        goc::present::CityPlanView(grid, art).render(fb, 0, 0, 64, 64, f);
        return fb.px[0];   // block (0,0)'s top-left: the top edge
    };
    // Before any rebuild nothing is stored: no edge, whatever the claims say.
    EXPECT(edge_px().r == pal[0].r && edge_px().g == pal[0].g);
    goc::core::rebuild_territory_planes(grid, 0);
    const Rgba after = edge_px();
    EXPECT(!(after.r == pal[0].r && after.g == pal[0].g));
}

// ---- (lieutenant arm gate) --------------------------------------

GOC_TEST(w51_545_lieutenant_gate_is_the_block_control_byte_source) {
    // 0x4ED4F0 L101 / 0x755FF0 L112 gate on block+0x6A+local. The recode's
    // store is CityGrid::block_claims; the gate in World::toggle_lieutenant_area
    // reads exactly it (source check: a block with no claim byte never toggles).
    CityGrid grid = CityGrid::from_generated(2, 2, make_cells(2, 2), {}, {});
    EXPECT((*grid.block_claims(1, 1))[0] == 0);
}

// ---- -------------------------------------------------------------

GOC_TEST(w51_546_street_plan_label_follows_the_held_press) {
    using goc::game::ui::CityPlanWindow;
    goc::game::AppAssets assets;
    CityPlanWindow w(assets);
    std::vector<std::uint32_t> zones(12, 0x35);
    zones[1 * 4 + 2] = 0x36;
    CityGrid grid = CityGrid::from_generated(4, 3, make_cells(4, 3), std::move(zones), {});
    w.open(grid, 96 * 20, 96 * 15, 640, 480, 1, 4);
    const auto at_block = [&](int bc, int br, float& mx, float& my) {
        mx = static_cast<float>(CityPlanWindow::kOriginX + bc * 32 + 5 - w.cam_x());
        my = static_cast<float>(CityPlanWindow::kOriginY + CityPlanWindow::kStripH + br * 32 + 5 - w.cam_y());
    };
    float mx = 0, my = 0;
    at_block(1, 1, mx, my);
    // The button up: nothing labelled.
    w.tick(grid, 0.016, mx, my, false, 640, 480, 1, false);
    EXPECT(w.label().empty());
    // Held over block (1,1): the label runs every held frame.
    w.tick(grid, 0.016, mx, my, false, 640, 480, 1, true);
    EXPECT(w.label() == goc::present::CityPlanView::zone_label(0x35));
    // Held and moved to block (2,1): the label follows.
    at_block(2, 1, mx, my);
    w.tick(grid, 0.016, mx, my, false, 640, 480, 1, true);
    EXPECT(w.label() == goc::present::CityPlanView::zone_label(0x36));
    // Each held frame restarts the 4-s life.
    w.tick(grid, 3.9, mx, my, false, 640, 480, 1, true);
    w.tick(grid, 3.9, mx, my, false, 640, 480, 1, true);
    EXPECT(!w.label().empty());
}

// ---- -------------------------------------------------------------

GOC_TEST(w51_547_tab_codes_advance_the_pen) {
    using namespace goc::game::ui;
    EXPECT_EQ(reader_tab_advance(0), 15);
    EXPECT_EQ(reader_tab_advance(15), 16);
    EXPECT_EQ(reader_tab_advance(16), 15);
    EXPECT_EQ(reader_tab_advance(20), 11);
    // A 256-frame font whose glyphs are 3 px wide.
    const auto pal = make_pal();
    std::vector<FrameSpec> fr(256, FrameSpec{3, 3, 0, 0, 20});
    auto font = goc::game::SprFont::from_bank(make_bank(fr, pal));
    if (!font) {
        std::printf("  [skip] synthetic font refused\n");
        return;
    }
    const int adv = font->text_width("A", 1);
    EXPECT_EQ(reader_run_width1(*font, "\t"), 15);
    EXPECT_EQ(reader_run_width1(*font, "A\tB"), [&] {
        int x = adv;
        x += reader_tab_advance(x);
        return x + adv;
    }());
    // 0x01: the k-th code moves the pen to column 16k unless already past it.
    EXPECT_EQ(reader_run_width1(*font, std::string("A\x01") + "B"), 16 + adv);
    std::string wide(8, 'A');   // wider than 16 px
    EXPECT_EQ(reader_run_width1(*font, wide + "\x01" + "B"), 8 * adv + adv);
}
