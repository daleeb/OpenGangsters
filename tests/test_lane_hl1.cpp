// (the 2026-11-30 tester report "Recruitment. Hard
// to see the blue squares"): the armed order's map highlight drawn as retail.
// Retail does not wash the map: the City Plan draw 0x4EE5B0 and the
// Rooftop draw 0x756FE0 put a tinted cell through a COLORFILL of
// its palette index and then the keyed overlay (EcoOverlay[zone] / mediumroofs
// B) over it. The job card installs three grids by 0x759DA0: bit 1 eligibility
// -> 0xE3 (107,156,211), bit 2 the book's site mask
// -> 0xB7, bit 4 the selection -> 0xBC (215,37,77); while bit 1 is on every
// layer tint is shown only on eligible cells. Retail reference frames:
// and
// sweep17_extort_cellpick_release.png (the City Plan in the book: the blue is
// exactly pal 0xE3, the picked block pal 0xBC).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "core/orders/orders.h"
#include "game/setup_cover.h"
#include "game/ui/area_band.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/verb_picker.h"
#include "present/camera/camera.h"
#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::assets::Rgba;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using goc::present::CityPlanView;
using goc::present::RooftopView;
using rev3::BookRig;
using rev3::press;

namespace {

constexpr const char* kSkipHl1 = "  (no install - skip)\n";

bool same(Rgba a, Rgba b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

struct Shot {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Shot(int w, int h) : fc{fb, cam, 1, sel} {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, Rgba{1, 2, 3, 255});
    }
};

goc::present::Framebuffer blank(int w, int h) {
    goc::present::Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.assign(static_cast<std::size_t>(w) * h, Rgba{0, 0, 0, 255});
    return fb;
}

goc::present::RooftopArt roof_art(const BookRig& r) {
    goc::present::RooftopArt a;
    a.roofs = r.assets.roof_tiles ? &*r.assets.roof_tiles : nullptr;
    a.templates = r.assets.templates ? &*r.assets.templates : nullptr;
    a.pal = r.assets.pal ? &*r.assets.pal : nullptr;
    return a;
}

// The mediumroofs B tile a Rooftop cell draws keyed when tinted.
const goc::assets::Tile* roof_b(const BookRig& r, const goc::core::Cell& c) {
    if (c.levels.empty() || !r.assets.templates || !r.assets.roof_tiles) return nullptr;
    const int tpl = c.levels.back();
    if (!r.assets.templates->valid(tpl)) return nullptr;
    const int roof = (*r.assets.templates)[static_cast<std::size_t>(tpl)].roof;
    const std::size_t ib = static_cast<std::size_t>(2 * roof + 1);
    if (roof < 0 || ib >= r.assets.roof_tiles->size()) return nullptr;
    return &(*r.assets.roof_tiles)[ib];
}

// A content cell (type 1..10) whose B roof has key and art pixels, away from
// the city edge.
bool find_roof_cell(const BookRig& r, int& fc, int& fr) {
    const goc::core::CityGrid& g = *r.world.grid();
    for (int y = 6; y < static_cast<int>(g.fine_height()) - 6; ++y)
        for (int x = 6; x < static_cast<int>(g.fine_width()) - 6; ++x) {
            const goc::core::Cell* c =
                g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type < 1 || c->type > 10) continue;
            const goc::assets::Tile* b = roof_b(r, *c);
            if (!b || b->w != 20 || b->h != 20) continue;
            int key = 0;
            for (const Rgba& p : b->pixels) key += p.a == 0 ? 1 : 0;
            if (key > 20 && key < 380) {
                fc = x;
                fr = y;
                return true;
            }
        }
    return false;
}

// The cell (fc, fr)'s tile in a Rooftop render whose camera puts that cell at
// (100, 100) of a 240x240 framebuffer.
void roof_render(const BookRig& r, const goc::present::RooftopFrame& f0, int fc, int fr,
                 goc::present::Framebuffer& fb) {
    goc::present::RooftopFrame f = f0;
    f.cam_x = RooftopView::kCell * fc - 100;
    f.cam_y = RooftopView::kCell * fr - 100;
    fb = blank(240, 240);
    RooftopView(*r.world.grid(), roof_art(r)).render(fb, 0, 0, fb.w, fb.h, f, nullptr);
}

Rgba at(const goc::present::Framebuffer& fb, int x, int y) {
    return fb.px[static_cast<std::size_t>(y) * fb.w + x];
}

// Every pixel of the 20x20 cell tile at (ox, oy): the B roof where it is art,
// `fill` where it is key (COLORFILL + BltFast 17).
bool cell_is_tinted(const goc::present::Framebuffer& fb, int ox, int oy,
                    const goc::assets::Tile& b, Rgba fill) {
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) {
            const Rgba s = b.pixels[static_cast<std::size_t>(y) * 20 + x];
            if (!same(at(fb, ox + x, oy + y), s.a == 0 ? fill : s)) return false;
        }
    return true;
}

bool tiles_equal(const goc::present::Framebuffer& a, const goc::present::Framebuffer& b,
                 int ox, int oy, int n) {
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            if (!same(at(a, ox + x, oy + y), at(b, ox + x, oy + y))) return false;
    return true;
}

std::vector<std::uint8_t> one_cell(const goc::core::CityGrid& g, int fc, int fr) {
    std::vector<std::uint8_t> m(static_cast<std::size_t>(g.fine_width()) * g.fine_height(), 0);
    m[static_cast<std::size_t>(fr) * g.fine_width() + static_cast<std::size_t>(fc)] = 1;
    return m;
}

// --- the book rig (the U8 recipe) -------------------------------------------

bool stage_crew(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != lead)
            hood = i;
    if (hood == SIZE_MAX) return false;
    r.ent(hood).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    return true;
}

bool arm_verb(BookRig& r, const PageSpace& ps, OrderKind kind) {
    for (int cat = 0; cat < 4; ++cat)
        for (int i = 0; i < ui::kVerbCats[cat].count; ++i)
            if (ui::kVerbCats[cat].verbs[i].kind == static_cast<std::uint8_t>(kind)) {
                r.st.book_open = true;
                r.st.book_cat = cat;
                press(r.screen->gang, ps, book::kVerbSlotId0 + i);
                return r.st.order_pending == static_cast<int>(kind);
            }
    return false;
}

bool recruit_site(const goc::core::CityGrid& g, int x, int y) {
    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (!c) return false;
    if (c->type == 8) return c->civic_kind == 2;
    if (c->master_col != 0xFFFF) c = g.at(c->master_col, c->master_row);
    return c && c->type == 3 && (c->biz_kind == 91 || c->biz_kind == 57 || c->biz_kind == 124);
}

int count_px(const BookRig& r, Rgba c) {
    int n = 0;
    for (const Rgba& p : r.st.map.px) n += (p.a != 0 && same(p, c)) ? 1 : 0;
    return n;
}

}  // namespace

// The Rooftop (0x756FE0): an eligible cell is the COLORFILL of 0xE3
// under the B roof, keyed; its neighbours draw as they would unarmed.
GOC_TEST(hl1_rooftop_eligible_cell_is_e3_fill_under_the_b_roof) {
    BookRig r("hl1rf");
    if (!r.load() || !r.world.grid() || !r.assets.pal || !r.assets.roof_tiles) {
        std::printf(kSkipHl1);
        return;
    }
    int fc = 0, fr = 0;
    EXPECT(find_roof_cell(r, fc, fr));
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::core::Cell& c = *g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    const goc::assets::Tile& b = *roof_b(r, c);
    const auto& pal = *r.assets.pal;
    EXPECT(same(pal[RooftopView::kTintEligible], Rgba{107, 156, 211, 255}));
    const auto elig = one_cell(g, fc, fr);
    goc::present::RooftopFrame plain, armed;
    armed.layers = RooftopView::kLayerEligible | RooftopView::kLayerSelection;
    armed.elig = &elig;
    goc::present::Framebuffer f0, f1;
    roof_render(r, plain, fc, fr, f0);
    roof_render(r, armed, fc, fr, f1);
    EXPECT(cell_is_tinted(f1, 100, 100, b, pal[RooftopView::kTintEligible]));
    // The cells around it are not eligible: drawn as unarmed (per cell, not
    // per block - 0x411D30 tests the fine cell).
    EXPECT(tiles_equal(f0, f1, 80, 80, 20));
    EXPECT(tiles_equal(f0, f1, 120, 100, 20));
    EXPECT(tiles_equal(f0, f1, 100, 120, 20));
}

// the selection (bit 4, +0x1F0) is tested first and overrides; a
// selected eligible cell is the 0xBC fill ("turns red").
GOC_TEST(hl1_rooftop_selected_cell_is_bc_fill) {
    BookRig r("hl1sel");
    if (!r.load() || !r.world.grid() || !r.assets.pal || !r.assets.roof_tiles) {
        std::printf(kSkipHl1);
        return;
    }
    int fc = 0, fr = 0;
    EXPECT(find_roof_cell(r, fc, fr));
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::assets::Tile& b =
        *roof_b(r, *g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr)));
    const auto& pal = *r.assets.pal;
    EXPECT(same(pal[RooftopView::kTintSelection], Rgba{215, 37, 77, 255}));
    const auto m = one_cell(g, fc, fr);
    goc::present::RooftopFrame f;
    f.layers = RooftopView::kLayerEligible | RooftopView::kLayerSelection;
    f.elig = &m;
    f.sel = &m;
    goc::present::Framebuffer fb;
    roof_render(r, f, fc, fr, fb);
    EXPECT(cell_is_tinted(fb, 100, 100, b, pal[RooftopView::kTintSelection]));
}

// while bit 1 is on, a layer tint (here 0x10 Land Value) shows only
// on eligible cells, and an eligible cell takes the layer's tint, not 0xE3.
GOC_TEST(hl1_rooftop_bit1_gates_the_layer_tints) {
    BookRig r("hl1gate");
    if (!r.load() || !r.world.grid() || !r.assets.pal || !r.assets.roof_tiles) {
        std::printf(kSkipHl1);
        return;
    }
    int fc = 0, fr = 0;
    EXPECT(find_roof_cell(r, fc, fr));
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::core::Cell& c = *g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    const goc::assets::Tile& b = *roof_b(r, c);
    const auto& pal = *r.assets.pal;
    const auto elig = one_cell(g, fc, fr);
    goc::present::RooftopFrame plain, lv, lv_armed;
    lv.layers = RooftopView::kLayerLandValue;
    lv_armed.layers = RooftopView::kLayerLandValue | RooftopView::kLayerEligible;
    lv_armed.elig = &elig;
    goc::present::Framebuffer f0, f1, f2;
    roof_render(r, plain, fc, fr, f0);
    roof_render(r, lv, fc, fr, f1);
    roof_render(r, lv_armed, fc, fr, f2);
    const Rgba ramp = pal[RooftopView::kRamp[c.land_value >> 5]];
    EXPECT(cell_is_tinted(f1, 100, 100, b, ramp));
    EXPECT(cell_is_tinted(f2, 100, 100, b, ramp));
    // A content neighbour, tinted by the layer alone, is plain once bit 1 is on.
    for (int d = 1; d <= 3; ++d) {
        const goc::core::Cell* n =
            g.at(static_cast<std::uint32_t>(fc + d), static_cast<std::uint32_t>(fr));
        if (!n || n->type == 0) continue;
        EXPECT(!tiles_equal(f0, f1, 100 + 20 * d, 100, 20) || roof_b(r, *n) == nullptr);
        EXPECT(tiles_equal(f0, f2, 100 + 20 * d, 100, 20));
        break;
    }
}

// Bit 2 (+0x1F4, the Clipboard's site mask 0x50ED00 {5, 2, book+11644}) is
// the orange 0xB7; with bit 1 on it shows only where the eligibility holds.
GOC_TEST(hl1_rooftop_site_mask_is_b7_and_gated_by_eligibility) {
    BookRig r("hl1site");
    if (!r.load() || !r.world.grid() || !r.assets.pal || !r.assets.roof_tiles) {
        std::printf(kSkipHl1);
        return;
    }
    int fc = 0, fr = 0;
    EXPECT(find_roof_cell(r, fc, fr));
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::assets::Tile& b =
        *roof_b(r, *g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr)));
    const auto& pal = *r.assets.pal;
    const auto m = one_cell(g, fc, fr);
    const std::vector<std::uint8_t> none(m.size(), 0);
    goc::present::RooftopFrame sites, gated, plain;
    sites.layers = RooftopView::kLayerSites;
    sites.sites = &m;
    gated.layers = RooftopView::kLayerSites | RooftopView::kLayerEligible;
    gated.sites = &m;
    gated.elig = &none;
    goc::present::Framebuffer f0, f1, f2;
    roof_render(r, plain, fc, fr, f0);
    roof_render(r, sites, fc, fr, f1);
    roof_render(r, gated, fc, fr, f2);
    EXPECT(cell_is_tinted(f1, 100, 100, b, pal[RooftopView::kTintSites]));
    EXPECT(tiles_equal(f0, f2, 100, 100, 20));
}

// Mode 7 (Adjust Protection, 0x40000009): an eligible cell shades the block's
// protection level for the local gang, ramp[block+0x79+g + 1], not 0xE3.
GOC_TEST(hl1_rooftop_protection_mode_shades_the_block_level) {
    BookRig r("hl1prot");
    if (!r.load() || !r.world.grid() || !r.assets.pal || !r.assets.roof_tiles) {
        std::printf(kSkipHl1);
        return;
    }
    int fc = 0, fr = 0;
    EXPECT(find_roof_cell(r, fc, fr));
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::assets::Tile& b =
        *roof_b(r, *g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr)));
    const auto& pal = *r.assets.pal;
    const auto m = one_cell(g, fc, fr);
    const int lg = r.human();
    EXPECT(lg >= 0 && lg < 4);
    const auto* lv = g.block_prot_levels(static_cast<std::uint32_t>(fc / 5),
                                         static_cast<std::uint32_t>(fr / 5));
    EXPECT(lv != nullptr);
    if (!lv || lg < 0 || lg >= 4) return;
    goc::present::RooftopFrame f;
    f.layers = RooftopView::kLayerEligible | RooftopView::kLayerSelection;
    f.elig = &m;
    f.pick_mode = RooftopView::kPickModeProtection;
    f.local_gang = lg;
    goc::present::Framebuffer fb;
    roof_render(r, f, fc, fr, fb);
    EXPECT(cell_is_tinted(fb, 100, 100, b, pal[RooftopView::kRamp[(*lv)[static_cast<std::size_t>(lg)] + 1]]));
    // Without bit 4 the mode-7 arm does not fire and nothing else does either
    // (the 0xE3 fallback skips mode 7): the cell is plain.
    goc::present::RooftopFrame plain, no4 = f;
    no4.layers = RooftopView::kLayerEligible;
    goc::present::Framebuffer f0, f1;
    roof_render(r, plain, fc, fr, f0);
    roof_render(r, no4, fc, fr, f1);
    EXPECT(tiles_equal(f0, f1, 100, 100, 20));
}

// The City Plan (0x4EE5B0): 0x411D80 tests the block's 5x5 cells, so
// one eligible cell lights the whole 32-px block: COLORFILL 0xE3 under
// EcoOverlay[zone] keyed; an all-zero overlay page keeps maptiles.
GOC_TEST(hl1_city_plan_block_with_an_eligible_cell_is_e3_under_ecooverlay) {
    BookRig r("hl1cp");
    if (!r.load() || !r.world.grid() || !r.assets.pal || !r.assets.plan_tiles ||
        !r.assets.eco_tiles) {
        std::printf(kSkipHl1);
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    const auto& pal = *r.assets.pal;
    // A block whose zone has an overlay page with key and art pixels.
    int bc = -1, br = -1;
    for (int y = 2; y < static_cast<int>(g.height()) - 2 && bc < 0; ++y)
        for (int x = 2; x < static_cast<int>(g.width()) - 2; ++x) {
            const std::uint32_t z = g.block_zone(static_cast<std::size_t>(y) * g.width() +
                                                 static_cast<std::size_t>(x));
            if (z >= r.assets.eco_tiles->size()) continue;
            int key = 0;
            for (const Rgba& p : (*r.assets.eco_tiles)[z].pixels) key += p.a == 0 ? 1 : 0;
            if (key > 50 && key < 1000) {
                bc = x;
                br = y;
                break;
            }
        }
    EXPECT(bc >= 0);
    if (bc < 0) return;
    const goc::assets::Tile& eco =
        (*r.assets.eco_tiles)[g.block_zone(static_cast<std::size_t>(br) * g.width() +
                                           static_cast<std::size_t>(bc))];
    // One eligible cell, off the block centre.
    const auto m = one_cell(g, 5 * bc + 4, 5 * br + 1);
    goc::present::CityPlanArt art;
    art.tiles = &*r.assets.plan_tiles;
    art.eco = &*r.assets.eco_tiles;
    art.pal = &pal;
    goc::present::CityPlanFrame f;
    f.cam_x = CityPlanView::kBlock * bc - 96;
    f.cam_y = CityPlanView::kBlock * br - 96;
    f.layers = CityPlanView::kLayerEligible | CityPlanView::kLayerSelection;
    f.elig = &m;
    auto fb = blank(224, 224);
    CityPlanView(g, art).render(fb, 0, 0, fb.w, fb.h, f);
    bool ok = true;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            const Rgba s = eco.pixels[static_cast<std::size_t>(y) * 32 + x];
            ok = ok && same(at(fb, 96 + x, 96 + y), s.a == 0 ? pal[0xE3] : s);
        }
    EXPECT(ok);
    // The selection of the same cell turns the block 0xBC.
    f.sel = &m;
    CityPlanView(g, art).render(fb, 0, 0, fb.w, fb.h, f);
    int red = 0;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) red += same(at(fb, 96 + x, 96 + y), pal[0xBC]) ? 1 : 0;
    EXPECT(red > 0);
}

// End to end on the book map (Scene1, the City Plan rung then the Rooftop):
// Recruit armed lights pal 0xE3 (the stand-in wash blended the art toward
// {70,110,220} and drew no palette colour), a picked site turns pal 0xBC.
GOC_TEST(hl1_book_map_recruit_is_retail_blue_and_the_pick_red) {
    BookRig r("hl1book");
    if (!r.load() || !r.assets.pal) {
        std::printf(kSkipHl1);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    const auto& pal = *r.assets.pal;
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    int fc = -1, fr = -1;
    for (int y = 2; y < static_cast<int>(g.fine_height()) - 2 && fc < 0; ++y)
        for (int x = 2; x < static_cast<int>(g.fine_width()) - 2; ++x)
            if (recruit_site(g, x, y)) {
                fc = x;
                fr = y;
                break;
            }
    EXPECT(fc >= 0);
    if (fc < 0) return;
    std::printf("  recruit site %d,%d (HQ %d,%d)\n", fc, fr,
                r.world.gangs()[static_cast<std::size_t>(r.human())].hq_col,
                r.world.gangs()[static_cast<std::size_t>(r.human())].hq_row);
    for (const int level : {ui::kBookMapPlanLevel, ui::kBookMapRoofLevel}) {
        r.st.map_zoom = level;
        r.st.map_cx = ui::book_cell_world(fc);
        r.st.map_cy = ui::book_cell_world(fr);
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const int blue0 = count_px(r, pal[0xE3]);
        const int red0 = count_px(r, pal[0xBC]);
        EXPECT(arm_verb(r, ps, OrderKind::Recruit));
        r.st.map_zoom = level;
        r.st.map_cx = ui::book_cell_world(fc);
        r.st.map_cy = ui::book_cell_world(fr);
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const int blue1 = count_px(r, pal[0xE3]);
        std::printf("  level %d: pal E3 px %d -> %d\n", level, blue0, blue1);
        EXPECT(blue1 > blue0 + 100);
        // Pick the site: the selection plane (bit 4) reads back 0xBC.
        r.st.area_sel.assign(static_cast<std::size_t>(g.fine_width()) * g.fine_height(), 0);
        r.st.area_sel[static_cast<std::size_t>(fr) * g.fine_width() + static_cast<std::size_t>(fc)] = 1;
        r.st.area_sel_kind = r.st.order_pending;
        r.st.target_fc = fc;
        r.st.target_fr = fr;
        r.st.target_staged = true;
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const int red1 = count_px(r, pal[0xBC]);
        std::printf("  level %d: pal BC px %d -> %d\n", level, red0, red1);
        EXPECT(red1 > red0);
        press(r.screen->gang, ps, book::kTrayCancelId);
        r.st.area_sel.clear();
        r.st.target_staged = false;
    }
}

// The Clipboard's highlight plane is retail's bit-2 grid (0x50ED00
// {5, 2, book+11644}), drawn in pal 0xB7 ("the single 0xB7
// orange"); with an order armed it is narrowed by the eligibility (0x50F050)
// and the eligible rest stays 0xE3.
GOC_TEST(hl1_book_map_clipboard_plane_is_b7) {
    BookRig r("hl1cb");
    if (!r.load() || !r.assets.pal || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    EXPECT(stage_crew(r));
    const auto& pal = *r.assets.pal;
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    const auto& gd = r.world.gangs()[static_cast<std::size_t>(r.human())];
    const int hc = gd.hq_col, hr = gd.hq_row;
    r.st.map_zoom = ui::kBookMapPlanLevel;
    r.st.map_cx = ui::book_cell_world(hc);
    r.st.map_cy = ui::book_cell_world(hr);
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const int orange0 = count_px(r, pal[0xB7]);
    // The HQ's own block plus its east neighbour, lit by the plane.
    r.st.cb.highlight.assign(static_cast<std::size_t>(g.fine_width()) * g.fine_height(), 0);
    for (int dc = 0; dc < 10; ++dc)
        r.st.cb.highlight[static_cast<std::size_t>(hr) * g.fine_width() +
                          static_cast<std::size_t>(hc - hc % 5 + dc)] = 1;
    r.st.cb.open = true;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const int orange1 = count_px(r, pal[0xB7]);
    std::printf("  pal B7 px %d -> %d\n", orange0, orange1);
    EXPECT(orange1 > orange0 + 100);
    r.st.cb.open = false;
    r.st.cb.highlight.clear();
}

// --- Person picks (the 2026-11-30 follow-up: "Intimidate/kidnap. Shows square blue boxes")
// Retail's person pages light their 0x5AB500 planes like every other page (0x5B1D70 ->
// 0x5AB150 copies the page bitmap into the eligibility plane; the person list only fills the
// row table): Bribe +0x2AC (page 13), Intimidate +0x1CC (14), Kidnap +0x30C (17), Assault
// +0x1BC (19), Kill +0x31C (22). The recode's 6-cell diamond around each person is retired.

namespace {

// The map cache's pal-0xE3 pixels in block (bc, br)'s 32-px City Plan tile, or -1 when the
// tile is not wholly inside the map client.
int block_blue(const BookRig& r, const PageSpace& ps, int bc, int br, Rgba blue) {
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    const int x0 = static_cast<int>(pj.px_x(480.0f * static_cast<float>(bc)) + 0.5f);
    const int y0 = static_cast<int>(pj.px_y(480.0f * static_cast<float>(br)) + 0.5f);
    const int w = r.st.map.w, h = r.st.map.h;
    if (x0 < 0 || y0 < 0 || x0 + 32 > w || y0 + 32 > h) return -1;
    int n = 0;
    for (int y = 1; y < 31; ++y)
        for (int x = 1; x < 31; ++x)
            n += same(r.st.map.px[static_cast<std::size_t>(y0 + y) * w + x0 + x], blue) ? 1 : 0;
    return n;
}

}  // namespace

// Kidnap's +0x30C arm (0x5AB500): only known type 1..10 buildings holding a
// known rival gang man (tags 26..29 / 31, another gang, not 15). target_page_plane maps
// the five person kinds to their pages' planes.
GOC_TEST(hl1_kidnap_plane_is_known_buildings_with_known_rival_men) {
    BookRig r("hl1kid");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    const int h = r.human();
    r.st.strip_cover.refresh(r.world);
    const goc::game::SetupSites& s = r.st.strip_cover.sites;
    EXPECT(goc::game::target_page_plane(s, 0x11) == &s.bribe);
    EXPECT(goc::game::target_page_plane(s, 0x13) == &s.intimidate);
    EXPECT(goc::game::target_page_plane(s, 0x14) == &s.kidnap);
    EXPECT(goc::game::target_page_plane(s, 0x18) == &s.assault);
    EXPECT(goc::game::target_page_plane(s, 0x1A) == &s.kill);
    int n0 = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) n0 += s.kidnap.test(x, y);
    // Make one rival man known, inside a building the human knows: his building lights.
    auto& ents = r.world.entities_mutable().all_mutable();
    std::size_t pick = SIZE_MAX;
    const goc::core::Cell* pm = nullptr;
    for (std::size_t i = 0; i < ents.size() && pick == SIZE_MAX; ++i) {
        const goc::core::Entity& e = ents[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29 ||
            e.gang < 0 || e.gang == h || e.gang == 15)
            continue;
        const goc::core::Cell* c = g.at(e.fine_col, e.fine_row);
        if (c && c->master_col != 0xFFFF) c = g.at(c->master_col, c->master_row);
        if (c && c->type >= 1 && c->type <= 10) {
            pick = i;
            pm = c;
        }
    }
    std::printf("  kidnap plane at the start: %d cells\n", n0);
    EXPECT(pick != SIZE_MAX);
    if (pick == SIZE_MAX) return;
    goc::core::Cell* mm = goc::core::reveal_cell_to_gang(
        *const_cast<goc::core::CityGrid*>(r.world.grid()), pm->fine_col, pm->fine_row, h);
    EXPECT(mm != nullptr);
    if (!mm) return;
    ents[pick].identity_known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(h));
    r.st.strip_cover.invalidate();
    r.st.strip_cover.refresh(r.world);
    const goc::game::SetupSites& s2 = r.st.strip_cover.sites;
    EXPECT(s2.kidnap.test(pm->fine_col, pm->fine_row));
    // Every lit cell is a building cell (no street, no diamond).
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x)
            if (s2.kidnap.test(x, y)) {
                const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                EXPECT(c && c->type >= 1 && c->type <= 10);
            }
}

// The book map, City Plan rung, each person verb armed: a block shows pal 0xE3 only when its
// page plane has a cell in it (0x411D80), never from a person standing near it.
GOC_TEST(hl1_book_map_person_verbs_light_only_their_planes) {
    BookRig r("hl1per");
    if (!r.load() || !r.assets.pal || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    EXPECT(stage_crew(r));
    const auto& pal = *r.assets.pal;
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    const auto& gd = r.world.gangs()[static_cast<std::size_t>(r.human())];
    // The unarmed picture's own pal-0xE3 pixels per block (the art carries a few).
    r.st.map_zoom = ui::kBookMapPlanLevel;
    r.st.map_cx = ui::book_cell_world(gd.hq_col);
    r.st.map_cy = ui::book_cell_world(gd.hq_row);
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    std::vector<int> base(static_cast<std::size_t>(g.width()) * g.height(), 0);
    for (int br = 0; br < static_cast<int>(g.height()); ++br)
        for (int bc = 0; bc < static_cast<int>(g.width()); ++bc)
            base[static_cast<std::size_t>(br) * g.width() + static_cast<std::size_t>(bc)] =
                block_blue(r, ps, bc, br, pal[0xE3]);
    for (const OrderKind k : {OrderKind::BribePerson, OrderKind::IntimidatePerson,
                              OrderKind::Kidnap, OrderKind::AssaultPerson,
                              OrderKind::KillPerson}) {
        EXPECT(arm_verb(r, ps, k));
        r.st.map_zoom = ui::kBookMapPlanLevel;
        r.st.map_cx = ui::book_cell_world(gd.hq_col);
        r.st.map_cy = ui::book_cell_world(gd.hq_row);
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const goc::game::SiteMask* plane =
            goc::game::target_page_plane(r.st.strip_cover.sites, static_cast<int>(k));
        EXPECT(plane != nullptr);
        if (!plane) continue;
        int lit_blocks = 0, checked = 0;
        for (int br = 0; br < static_cast<int>(g.height()); ++br)
            for (int bc = 0; bc < static_cast<int>(g.width()); ++bc) {
                const int n = block_blue(r, ps, bc, br, pal[0xE3]);
                if (n < 0) continue;
                ++checked;
                bool any = false;
                for (int y = 5 * br; y < 5 * br + 5; ++y)
                    for (int x = 5 * bc; x < 5 * bc + 5; ++x) any = any || plane->test(x, y);
                if (!any)
                    EXPECT_EQ(n, base[static_cast<std::size_t>(br) * g.width() +
                                      static_cast<std::size_t>(bc)]);
                lit_blocks += any ? 1 : 0;
            }
        int cells = 0;
        for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
            for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) cells += plane->test(x, y);
        std::printf("  kind 0x%02X: %d blocks in view, %d with plane cells; %d cells city-wide\n",
                    static_cast<unsigned>(k), checked, lit_blocks, cells);
        EXPECT(checked > 20);
        press(r.screen->gang, ps, book::kTrayCancelId);
    }
}

// --- Person click (the user's ruling 2026-11-30: port retail's person click) -------------
// 0x7564E0 (modes 1 / 5) acts only on a cell lit in the page plane; 0x5B7AD0's person branch
// reads the 0x5AB150 row table at the selected cell and 0x5B85F0 stages that person (his
// cell and footprint become the selection) or, with no entry, clears the pick ("Select
// person"). An unlit cell does nothing; the nearest-person-within-6 staging is gone.

namespace {

bool cell_point(const BookRig& r, const PageSpace& ps, int fc, int fr, float& x, float& y) {
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    x = static_cast<float>(wr.x) + pj.px_x(ui::book_cell_world(fc));
    y = static_cast<float>(wr.y) + pj.px_y(ui::book_cell_world(fr));
    return x > static_cast<float>(wr.x) + 1 && y > static_cast<float>(wr.y) + 1 &&
           x < static_cast<float>(wr.x + wr.w) - 1 && y < static_cast<float>(wr.y + wr.h) - 1;
}

// Scroll onto (fc, fr) at `level`, press there through the book's click chain and release.
void click_cell(BookRig& r, Shot& s, const PageSpace& ps, int level, int fc, int fr) {
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.map_zoom = level;
    r.st.map_cx = ui::book_cell_world(fc);
    r.st.map_cy = ui::book_cell_world(fr);
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    float x = 0, y = 0;
    EXPECT(cell_point(r, ps, fc, fr, x, y));
    EXPECT(r.screen->click(s.fc, x, y));
    r.screen->map.band_step(ps, x, y, x, y, false, false, false);
}

// The first lit cell of the kind's plane whose row-table entry is (or is not) a person.
bool find_lit(const BookRig& r, int kind, bool with_person, int& fc, int& fr) {
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::game::SetupSites& s = r.st.strip_cover.sites;
    const goc::game::SiteMask* plane = goc::game::target_page_plane(s, kind);
    if (!plane) return false;
    for (int y = 2; y < static_cast<int>(g.fine_height()) - 2; ++y)
        for (int x = 2; x < static_cast<int>(g.fine_width()) - 2; ++x) {
            if (!plane->test(x, y)) continue;
            // econ2 re-pin: Bribe's list also holds the tip-marked keepers
            // and the city+0x44 orgs (0x5AB500's +0x2AC arm), so "no row" means no entry at all.
            const goc::game::PageRow row =
                goc::game::page_row_entry(s, kind, g, r.world.entities().all(), x, y);
            const bool hit = with_person ? row.ent != SIZE_MAX
                                         : row.ent == SIZE_MAX && row.place.place == 0;
            if (hit) {
                fc = x;
                fr = y;
                return true;
            }
        }
    return false;
}

}  // namespace

// 0x5AB150 / 0x528C00: the row table holds only listed men standing on lit cells; a man
// standing on the cell itself wins (the last in the list), else the first whose building
// covers it; an unlit cell has no entry.
GOC_TEST(hl1_row_table_rules) {
    BookRig r("hl1row");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    const auto& ents = r.world.entities().all();
    r.st.strip_cover.refresh(r.world);
    const goc::game::SetupSites& s = r.st.strip_cover.sites;
    int checked = 0;
    for (const int kind : {0x11, 0x13, 0x14, 0x18, 0x1A}) {
        const goc::game::SiteMask* plane = goc::game::target_page_plane(s, kind);
        const std::vector<std::size_t>* list = goc::game::target_page_list(s, kind);
        EXPECT(plane != nullptr && list != nullptr);
        if (!plane || !list) continue;
        for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
            for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
                const std::size_t p = goc::game::page_row_person(s, kind, g, ents, x, y);
                if (!plane->test(x, y)) {
                    EXPECT(p == SIZE_MAX);
                    continue;
                }
                std::size_t last_on = SIZE_MAX;
                for (const std::size_t i : *list)
                    if (ents[i].fine_col == x && ents[i].fine_row == y) last_on = i;
                if (last_on != SIZE_MAX) EXPECT(p == last_on);
                if (p != SIZE_MAX) {
                    EXPECT(std::find(list->begin(), list->end(), p) != list->end());
                    EXPECT(plane->test(ents[p].fine_col, ents[p].fine_row));
                    EXPECT(ents[p].fine_col / 5 == x / 5 && ents[p].fine_row / 5 == y / 5);
                    ++checked;
                }
            }
    }
    std::printf("  lit cells with a row person: %d\n", checked);
    EXPECT(checked > 0);
}

// Assault armed (the F.B.I. building is lit at Scene1's start): a press on a lit cell
// stages its row person, a press on an unlit cell does nothing, a press on the picked
// building clears the pick ("Select person"), at both rungs.
GOC_TEST(hl1_person_click_takes_the_row_person) {
    BookRig r("hl1pc");
    if (!r.load() || !r.assets.pal || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    EXPECT(stage_crew(r));
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    const auto& pal = *r.assets.pal;
    for (const int level : {ui::kBookMapPlanLevel, ui::kBookMapRoofLevel}) {
        EXPECT(arm_verb(r, ps, OrderKind::AssaultPerson));
        r.st.strip_cover.refresh(r.world);
        int fc = 0, fr = 0;
        EXPECT(find_lit(r, 0x18, true, fc, fr));
        const std::size_t want = goc::game::page_row_person(
            r.st.strip_cover.sites, 0x18, g, r.world.entities().all(), fc, fr);
        std::printf("  level %d: lit %d,%d row person %zu\n", level, fc, fr, want);
        if (level == ui::kBookMapPlanLevel) {
            // 0x4ED9B0: the block's first lit cell, row by row, picks when the block's
            // lit cells are that one building; otherwise the map goes to the Rooftop.
            int bc = -1, br = -1;
            for (int y = fr - fr % 5; y < fr - fr % 5 + 5 && bc < 0; ++y)
                for (int x = fc - fc % 5; x < fc - fc % 5 + 5; ++x)
                    if (r.st.strip_cover.sites.assault.test(x, y)) {
                        bc = x;
                        br = y;
                        break;
                    }
            click_cell(r, s, ps, level, fc, fr);
            std::printf("  city plan: first lit %d,%d -> staged %d zoom %d\n", bc, br,
                        r.st.target_staged ? 1 : 0, r.st.map_zoom);
            if (r.st.map_zoom != level) {
                EXPECT(!r.st.target_staged);
                press(r.screen->gang, ps, book::kTrayCancelId);
                continue;
            }
            EXPECT(r.st.target_victim == goc::game::page_row_person(
                                             r.st.strip_cover.sites, 0x18, g,
                                             r.world.entities().all(), bc, br));
            if (r.st.target_victim == SIZE_MAX) {
                press(r.screen->gang, ps, book::kTrayCancelId);
                continue;
            }
        } else {
            click_cell(r, s, ps, level, fc, fr);
            EXPECT(r.st.target_victim == want);
        }
        EXPECT(r.st.target_staged);
        EXPECT_EQ(r.st.map_zoom, level);
        const std::size_t got = r.st.target_victim;
        if (got != SIZE_MAX) {
            const goc::core::Entity& e = r.world.entities().all()[got];
            EXPECT_EQ(r.st.target_fc, static_cast<int>(e.fine_col));
            EXPECT_EQ(r.st.target_fr, static_cast<int>(e.fine_row));
        }
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        EXPECT(count_px(r, pal[0xBC]) > 0);   // the red pick
        // An unlit street cell: nothing moves, no cue.
        int uc = -1, ur = -1;
        for (int y = 2; y < static_cast<int>(g.fine_height()) - 2 && uc < 0; ++y)
            for (int x = 2; x < static_cast<int>(g.fine_width()) - 2; ++x) {
                const goc::core::Cell* c =
                    g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                bool block_lit = false;   // the City Plan's press reads the whole block
                for (int yy = y - y % 5; yy < y - y % 5 + 5; ++yy)
                    for (int xx = x - x % 5; xx < x - x % 5 + 5; ++xx)
                        block_lit = block_lit || r.st.strip_cover.sites.assault.test(xx, yy);
                if (c && c->type == 0 && !block_lit && std::abs(x - fc) < 12 &&
                    std::abs(y - fr) < 8) {
                    uc = x;
                    ur = y;
                    break;
                }
            }
        EXPECT(uc >= 0);
        const std::size_t cues0 = r.cues.rows.size();
        click_cell(r, s, ps, level, uc, ur);
        EXPECT(r.st.target_staged);
        EXPECT(r.st.target_victim == got);
        EXPECT_EQ(r.st.map_zoom, level);
        EXPECT_EQ(r.cues.rows.size(), cues0);
        // The picked building again: the pick is cleared.
        click_cell(r, s, ps, level, fc, fr);
        EXPECT(!r.st.target_staged);
        EXPECT(r.st.target_victim == SIZE_MAX);
        EXPECT(r.st.order_status == "Select person");
        press(r.screen->gang, ps, book::kTrayCancelId);
    }
}

// A lit cell whose row table is empty (lit by the building's own terms, no listed man on
// it): 0x5B85F0(0) leaves no selection and no target.
GOC_TEST(hl1_person_click_lit_cell_without_a_row_person) {
    BookRig r("hl1pn");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    EXPECT(stage_crew(r));
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    for (const OrderKind k : {OrderKind::AssaultPerson, OrderKind::KillPerson,
                              OrderKind::IntimidatePerson, OrderKind::BribePerson}) {
        EXPECT(arm_verb(r, ps, k));
        r.st.strip_cover.refresh(r.world);
        int fc = 0, fr = 0;
        if (!find_lit(r, static_cast<int>(k), false, fc, fr)) {
            std::printf("  kind 0x%02X: every lit cell has a row person\n",
                        static_cast<unsigned>(k));
            press(r.screen->gang, ps, book::kTrayCancelId);
            continue;
        }
        click_cell(r, s, ps, ui::kBookMapRoofLevel, fc, fr);
        EXPECT(!r.st.target_staged);
        EXPECT(r.st.target_victim == SIZE_MAX);
        EXPECT(r.st.area_sel.empty());
        EXPECT(r.st.order_status == "Select person");
        std::printf("  kind 0x%02X: lit %d,%d without a person -> no pick\n",
                    static_cast<unsigned>(k), fc, fr);
        press(r.screen->gang, ps, book::kTrayCancelId);
    }
}

// Intimidate (cell mode 3, +12648): one building with a row person is a person pick (his
// cell and footprint the selection, 0x5B85F0); two buildings are a territory (no person).
GOC_TEST(hl1_intimidate_person_or_territory) {
    BookRig r("hl1int");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipHl1);
        return;
    }
    EXPECT(stage_crew(r));
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(arm_verb(r, ps, OrderKind::IntimidatePerson));
    r.st.strip_cover.refresh(r.world);
    int fc = 0, fr = 0;
    if (!find_lit(r, 0x13, true, fc, fr)) {
        std::printf("  no Intimidate row person at the start - skip\n");
        return;
    }
    click_cell(r, s, ps, ui::kBookMapRoofLevel, fc, fr);
    // econ2 re-pin (squealers): the row table now also holds the lit shops' keepers (0x5AB500's
    // 0x407A13(vt+0xA8)); a keeper on his own cell beats a man covering it from a part cell, so
    // the pick is read against the row table at the cell the card reads (0x411F90: the first
    // selected cell of the pressed cell and its footprint).
    std::vector<std::uint8_t> sel;
    goc::game::footprint_paint(g, r.world.economy() ? &r.world.economy()->state() : nullptr, fc,
                               fr, true, sel);
    const int fw = static_cast<int>(g.fine_width());
    sel[static_cast<std::size_t>(fr) * fw + fc] = 1;
    int rc = fc, rr = fr;
    (void)ui::sel_first_0x411f90(sel, fw, rc, rr);
    const goc::game::PageRow want = goc::game::page_row_entry(
        r.st.strip_cover.sites, 0x13, g, r.world.entities().all(), rc, rr,
        r.world.economy() ? &r.world.economy()->state() : nullptr);
    EXPECT(r.st.target_staged);
    EXPECT(r.st.target_victim == want.ent);
    EXPECT_EQ(static_cast<int>(r.st.target_place), static_cast<int>(want.place.place));
    // A second lit building in another block: a territory.
    const goc::game::SiteMask& plane = r.st.strip_cover.sites.intimidate;
    int sc = -1, sr = -1;
    for (int y = 0; y < static_cast<int>(g.fine_height()) && sc < 0; ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x)
            if (plane.test(x, y) && (x / 5 != fc / 5 || y / 5 != fr / 5)) {
                sc = x;
                sr = y;
                break;
            }
    if (sc < 0) return;
    click_cell(r, s, ps, ui::kBookMapRoofLevel, sc, sr);
    EXPECT(r.st.target_staged);
    EXPECT(r.st.target_victim == SIZE_MAX);
    EXPECT(!r.st.area_sel.empty());
}
