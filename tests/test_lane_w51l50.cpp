// L50 (ui_book-17 / ui_book-18) pins: (0x411F90 / 0x411FF0 order)
// (the City Plan child's per-block band 0x4ED4F0), (the Go To plane gate)
// (the mode-3 footprint pass), (the Intelligence pips, the Save / Load busy plate).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "game/setup_cover.h"
#include "game/target_gate.h"
#include "game/ui/area_band.h"
#include "game/ui/book/book_state.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/int_pips.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/verb_picker.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::press;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

struct Shot {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Shot(int w, int h) : fc{fb, cam, 1, sel} {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{1, 2, 3, 255});
    }
};

bool stage_crew(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == h &&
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

bool cell_point(const BookRig& r, const PageSpace& ps, int fc, int fr, float& x, float& y) {
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    x = static_cast<float>(wr.x) + pj.px_x(ui::book_cell_world(fc));
    y = static_cast<float>(wr.y) + pj.px_y(ui::book_cell_world(fr));
    return x > static_cast<float>(wr.x) + 1 && y > static_cast<float>(wr.y) + 1 &&
           x < static_cast<float>(wr.x + wr.w) - 1 && y < static_cast<float>(wr.y + wr.h) - 1;
}

// Scroll onto (fc, fr) at `level`, press there and release through the book's click chain.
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

bool invalid_cue(const BookRig& r) {
    return std::find(r.cues.rows.begin(), r.cues.rows.end(), ui::UiCue::Invalid) !=
           r.cues.rows.end();
}

}  // namespace

// --- 0x411F90 / 0x411FF0 ------------------------------------------------------

GOC_TEST(w51_326_first_selected_is_the_low_bit_of_the_first_byte) {
    const int fw = 16;
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * 2, 0);
    int c = -1, r = -1;
    sel[2] = sel[5] = 1;   // (2,0) and (5,0): the byte's lowest-order set bit is cell 5
    EXPECT(ui::sel_first_0x411f90(sel, fw, c, r));
    EXPECT_EQ(c, 5);
    EXPECT_EQ(r, 0);
    std::fill(sel.begin(), sel.end(), std::uint8_t{0});
    sel[7] = sel[8] = 1;   // (7,0) is the first byte's, (8,0) the second's
    EXPECT(ui::sel_first_0x411f90(sel, fw, c, r));
    EXPECT_EQ(c, 7);
    EXPECT_EQ(r, 0);
    std::fill(sel.begin(), sel.end(), std::uint8_t{0});
    sel[static_cast<std::size_t>(fw)] = 1;   // (0,1) only
    EXPECT(ui::sel_first_0x411f90(sel, fw, c, r));
    EXPECT_EQ(c, 0);
    EXPECT_EQ(r, 1);
    std::fill(sel.begin(), sel.end(), std::uint8_t{0});
    EXPECT(!ui::sel_first_0x411f90(sel, fw, c, r));
}

GOC_TEST(w51_326_centroid_is_the_integer_mean) {
    const int fw = 16;
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * 16, 0);
    sel[static_cast<std::size_t>(4 * fw + 3)] = 1;   // (3,4)
    sel[static_cast<std::size_t>(9 * fw + 6)] = 1;   // (6,9)
    int c = -1, r = -1;
    EXPECT(ui::sel_centroid_0x411ff0(sel, fw, c, r));
    EXPECT_EQ(c, 4);
    EXPECT_EQ(r, 6);
    std::fill(sel.begin(), sel.end(), std::uint8_t{0});
    c = r = 77;
    EXPECT(!ui::sel_centroid_0x411ff0(sel, fw, c, r));
    EXPECT_EQ(c, 77);   // writes nothing on an empty plane (L47)
}

// --- 0x4ED4F0 -----------------------------------------------------------------

GOC_TEST(w51_327_city_plan_block_rule) {
    const int fw = 10, fh = 10;
    const auto at = [&](int c, int r) { return static_cast<std::size_t>(r * fw + c); };
    std::vector<std::uint8_t> elig(100, 0), sel(100, 0);
    elig[at(1, 1)] = elig[at(2, 2)] = 1;       // block (0,0): two eligible cells
    elig[at(6, 6)] = 1;                         // block (1,1)
    sel[at(3, 3)] = 1;                          // block (0,0): a selected cell that is NOT eligible
    ui::city_plan_band_apply(elig, sel, fw, fh, 0, 0, 0, 0);   // empty of eligible+selected: sets
    EXPECT(sel[at(1, 1)] && sel[at(2, 2)]);
    EXPECT(sel[at(3, 3)]);
    ui::city_plan_band_apply(elig, sel, fw, fh, 0, 0, 0, 0);   // any eligible+selected: clears
    EXPECT(!sel[at(1, 1)] && !sel[at(2, 2)]);
    EXPECT(sel[at(3, 3)]);                      // a selected non-eligible cell stays
    // A block with no eligible cell does nothing (block (0,1): cols 0-4, rows 5-9).
    {
        const auto before = sel;
        ui::city_plan_band_apply(elig, sel, fw, fh, 0, 1, 0, 1);
        EXPECT(sel == before);
    }
    // The rect is blocks, inclusive: two blocks at once.
    std::fill(sel.begin(), sel.end(), std::uint8_t{0});
    ui::city_plan_band_apply(elig, sel, fw, fh, 0, 0, 1, 1);
    EXPECT(sel[at(1, 1)] && sel[at(2, 2)] && sel[at(6, 6)]);
}

GOC_TEST(w51_329_band_toggle_cells_records_post_state_in_row_order) {
    const int fw = 8, fh = 2;
    std::vector<std::uint8_t> elig(16, 0), sel(16, 0);
    elig[0] = elig[1] = elig[2] = elig[9] = 1;
    sel[1] = 1;
    const auto rec = ui::band_toggle_cells(elig, sel, fw, fh, 0, 0, 2, 1);
    EXPECT_EQ(rec.size(), static_cast<std::size_t>(4));   // (0,0) (1,0) (2,0) then row 1: (1,1)
    if (rec.size() == 4) {
        EXPECT(rec[0].c == 0 && rec[0].r == 0 && rec[0].on);
        EXPECT(rec[1].c == 1 && rec[1].r == 0 && !rec[1].on);   // was selected: now off
        EXPECT(rec[2].c == 2 && rec[2].r == 0 && rec[2].on);
        EXPECT(rec[3].c == 1 && rec[3].r == 1 && rec[3].on);
    }
    EXPECT(sel[0] && !sel[1] && sel[2] && sel[9]);
}

// --- the footprint (0x528660 / 0x528930) ---------------------------------------

GOC_TEST(w51_329_footprint_is_the_master_and_its_parts_or_the_compound) {
    BookRig r("w51l50fp");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkip);
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::data::EconState* econ =
        r.world.economy() ? &r.world.economy()->state() : nullptr;
    const int fw = static_cast<int>(g.fine_width()), fh = static_cast<int>(g.fine_height());
    int parts_checked = 0, compound_checked = 0;
    for (int y = 0; y < fh && (parts_checked < 3 || compound_checked < 3); ++y)
        for (int x = 0; x < fw; ++x) {
            const goc::core::Cell* c =
                g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c) continue;
            std::vector<std::uint8_t> plane(static_cast<std::size_t>(fw) * fh, 0);
            if ((c->type == 3 || c->type == 5 || c->type == 9) && parts_checked < 3) {
                const int mc = c->master_col != 0xFFFF ? c->master_col : x;
                const int mr = c->master_row != 0xFFFF ? c->master_row : y;
                goc::game::footprint_paint(g, econ, x, y, true, plane);
                int expect_n = 0, got_n = 0;
                for (int yy = y - y % 5; yy < y - y % 5 + 5; ++yy)
                    for (int xx = x - x % 5; xx < x - x % 5 + 5; ++xx) {
                        const goc::core::Cell* b = g.at(static_cast<std::uint32_t>(xx),
                                                        static_cast<std::uint32_t>(yy));
                        if (!b || !(b->type == 3 || b->type == 5 || b->type == 9)) continue;
                        const int bm = b->master_col != 0xFFFF ? b->master_col : xx;
                        const int br = b->master_row != 0xFFFF ? b->master_row : yy;
                        if (bm == mc && br == mr) ++expect_n;
                    }
                for (const std::uint8_t v : plane) got_n += v ? 1 : 0;
                EXPECT(got_n >= expect_n && got_n <= expect_n + 1);   // + the master's own cell
                goc::game::footprint_paint(g, econ, x, y, false, plane);
                EXPECT(std::none_of(plane.begin(), plane.end(), [](auto v) { return v != 0; }));
                ++parts_checked;
            } else if (c->type == 6 && compound_checked < 3) {
                goc::game::footprint_paint(g, econ, x, y, true, plane);
                for (int yy = y - y % 5; yy < y - y % 5 + 5; ++yy)
                    for (int xx = x - x % 5; xx < x - x % 5 + 5; ++xx) {
                        const goc::core::Cell* b = g.at(static_cast<std::uint32_t>(xx),
                                                        static_cast<std::uint32_t>(yy));
                        const bool want = b && b->type == 6;
                        EXPECT_EQ(plane[static_cast<std::size_t>(yy) * fw + xx] != 0, want);
                    }
                ++compound_checked;
            } else if ((c->type == 1 || c->type == 2 || c->type == 4) && parts_checked < 3) {
                goc::game::footprint_paint(g, econ, x, y, true, plane);   // 1 / 2 / 4: nothing
                EXPECT(std::none_of(plane.begin(), plane.end(), [](auto v) { return v != 0; }));
            }
        }
    std::printf("  footprints checked: %d part buildings, %d compounds\n", parts_checked,
                compound_checked);
    EXPECT(parts_checked > 0);
}

// --- Go To -------------------------------------------------------------------

namespace {
bool goto_cells(const BookRig& r, int& lc, int& lr, int& uc, int& ur) {
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::game::SiteMask* plane =
        goc::game::ground_page_plane(r.st.strip_cover.sites, static_cast<int>(OrderKind::GoTo));
    if (!plane) return false;
    lc = lr = uc = ur = -1;
    for (int y = 6; y < static_cast<int>(g.fine_height()) - 6; ++y)
        for (int x = 6; x < static_cast<int>(g.fine_width()) - 6; ++x) {
            if (plane->test(x, y)) {
                if (lc < 0) { lc = x; lr = y; }
            } else if (uc < 0) {
                uc = x;
                ur = y;
            }
        }
    return lc >= 0 && uc >= 0;
}
}  // namespace

GOC_TEST(w51_328_goto_rooftop_unlit_does_nothing_lit_toggles) {
    BookRig r("w51l50gt");
    if (!r.load() || !r.assets.pal || !r.world.grid()) {
        std::printf(kSkip);
        return;
    }
    EXPECT(stage_crew(r));
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(arm_verb(r, ps, OrderKind::GoTo));
    r.st.strip_cover.refresh(r.world);
    int lc, lr, uc, ur;
    if (!goto_cells(r, lc, lr, uc, ur)) {
        std::printf("  no lit + unlit Go To cells - skip\n");
        return;
    }
    r.cues.rows.clear();
    const std::string status0 = r.st.order_status;
    click_cell(r, s, ps, ui::kBookMapRoofLevel, uc, ur);   // an unlit cell: nothing at all
    EXPECT(!r.st.target_staged);
    EXPECT(!invalid_cue(r));
    EXPECT(r.cues.rows.empty());
    EXPECT(r.st.order_status == status0);
    click_cell(r, s, ps, ui::kBookMapRoofLevel, lc, lr);   // a lit cell: the selection
    EXPECT(r.st.target_staged);
    EXPECT_EQ(r.st.target_fc, lc);
    EXPECT_EQ(r.st.target_fr, lr);
    click_cell(r, s, ps, ui::kBookMapRoofLevel, lc, lr);   // the selected cell: deselected
    EXPECT(!r.st.target_staged);
}

GOC_TEST(w51_328_goto_city_plan_press_centres_the_block_and_keeps_the_card) {
    BookRig r("w51l50gc");
    if (!r.load() || !r.assets.pal || !r.world.grid()) {
        std::printf(kSkip);
        return;
    }
    EXPECT(stage_crew(r));
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(arm_verb(r, ps, OrderKind::GoTo));
    r.st.strip_cover.refresh(r.world);
    int lc, lr, uc, ur;
    if (!goto_cells(r, lc, lr, uc, ur)) {
        std::printf("  no lit + unlit Go To cells - skip\n");
        return;
    }
    click_cell(r, s, ps, ui::kBookMapRoofLevel, lc, lr);   // stage a target first
    EXPECT(r.st.target_staged);
    // A City Plan press on a block with a lit unselected cell: message 22.
    const goc::game::SiteMask* plane = goc::game::ground_page_plane(
        r.st.strip_cover.sites, static_cast<int>(OrderKind::GoTo));
    int pc = -1, pr = -1;
    for (int y = 6; y < static_cast<int>(r.world.grid()->fine_height()) - 6 && pc < 0; ++y)
        for (int x = 6; x < static_cast<int>(r.world.grid()->fine_width()) - 6; ++x)
            if (plane && plane->test(x, y) && (x / 5 != lc / 5 || y / 5 != lr / 5)) {
                pc = x;
                pr = y;
                break;
            }
    if (pc < 0) return;
    r.st.target_staged = true;
    r.st.target_fc = lc;
    r.st.target_fr = lr;
    r.st.sel_cleared = false;
    click_cell(r, s, ps, ui::kBookMapPlanLevel, pc, pr);
    EXPECT_EQ(r.st.map_zoom, ui::kBookMapRoofLevel);
    EXPECT(r.st.map_cx == ui::book_cell_world(pc - pc % 5 + 2));
    EXPECT(r.st.map_cy == ui::book_cell_world(pr - pr % 5 + 2));
    EXPECT(r.st.sel_cleared);          // the plane is empty ...
    EXPECT(r.st.target_staged);        // ... the card keeps its target
    EXPECT_EQ(r.st.target_fc, lc);
}

// --- the City Plan press on an area page ---------------------------------------

GOC_TEST(w51_327_city_plan_recruit_press_neither_navigates_nor_beeps) {
    BookRig r("w51l50rc");
    if (!r.load() || !r.assets.pal || !r.world.grid()) {
        std::printf(kSkip);
        return;
    }
    EXPECT(stage_crew(r));
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    if (!arm_verb(r, ps, OrderKind::Recruit)) {
        std::printf("  Recruit not in the picker - skip\n");
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    const int human = r.human();
    // A street cell in a block that holds a recruitment site (block has an eligible cell).
    int pc = -1, pr = -1;
    for (int y = 6; y < static_cast<int>(g.fine_height()) - 6 && pc < 0; ++y)
        for (int x = 6; x < static_cast<int>(g.fine_width()) - 6 && pc < 0; ++x) {
            if (goc::game::pick_cell_ok(g, x, y, human, OrderKind::Recruit, r.st.recruit_class))
                continue;
            for (int yy = y - y % 5; yy < y - y % 5 + 5; ++yy)
                for (int xx = x - x % 5; xx < x - x % 5 + 5; ++xx)
                    if (goc::game::pick_cell_ok(g, xx, yy, human, OrderKind::Recruit,
                                                r.st.recruit_class)) {
                        pc = x;
                        pr = y;
                    }
        }
    if (pc < 0) {
        std::printf("  no recruitment site block - skip\n");
        return;
    }
    r.cues.rows.clear();
    click_cell(r, s, ps, ui::kBookMapPlanLevel, pc, pr);
    EXPECT_EQ(r.st.map_zoom, ui::kBookMapPlanLevel);   // no "Rooftop view" navigation
    EXPECT(!invalid_cue(r));
    EXPECT(r.st.target_staged);                        // the block's eligible cells are selected
    EXPECT(!r.st.area_sel.empty());
    const auto before = r.st.area_sel;
    click_cell(r, s, ps, ui::kBookMapPlanLevel, pc, pr);   // a second press clears the block
    EXPECT(!r.st.target_staged || r.st.area_sel != before);
}

// --- ----------------------------------------------------------------------------

GOC_TEST(w51_333_options_reset_clears_busy) {
    book::BookState st;
    st.opt.busy = true;
    st.opt.step = 5;
    st.opt.run = [] {};
    book::options_reset(st);
    EXPECT(!st.opt.busy);
    EXPECT_EQ(st.opt.step, 0);
    EXPECT(!st.opt.run);
}

// --- the corner curls ------------------------------------------------------------

GOC_TEST(w51_332_top_curl_toggles_help_everywhere_and_never_closes_the_book) {
    BookRig r("w51l50cu");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    for (const bool vault : {false, true}) {
        r.st.open = true;
        r.st.saveload = vault;
        r.help_mode = false;
        r.help_popup.clear();
        // 0x5E4500 (widget 438): the press flips help mode on any page.
        EXPECT(r.screen->chrome.help_click(ps, 620.0f, 30.0f) == book::HelpClick::Toggled);
        EXPECT(r.help_mode);
        EXPECT(r.st.open);
        // In help mode the press shows the window's help id, here Help.dat row 1, and leaves it.
        EXPECT(r.screen->chrome.help_click(ps, 620.0f, 30.0f) == book::HelpClick::Done);
        EXPECT(!r.help_mode);
        EXPECT(!r.help_popup.empty());
        EXPECT(r.st.open);
        if (r.assets.help_topics.size() > 108) {
            EXPECT(r.help_popup == r.assets.help_topics[1]);
            // The bottom curl's topic is row 108 ("HIT THE STREETS!") whatever the page.
            r.help_popup.clear();
            r.help_mode = true;
            EXPECT(r.screen->chrome.help_click(ps, 610.0f, 440.0f) == book::HelpClick::Done);
            EXPECT(r.help_popup == r.assets.help_topics[108]);
        }
        r.help_popup.clear();
        r.help_mode = false;
    }
    r.st.saveload = false;
}
