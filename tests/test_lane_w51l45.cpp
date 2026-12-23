// L45 (book UI, 2026-12-02): the 1:1 ports... Each pin names the
// retail address it reads.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "core/map/city_grid.h"
#include "game/cell_info.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "platform/sdl/sdl_platform.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "present/camera/camera.h"
#include "game/setup_cover.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/map_page.h"
#include "game/ui/double_click.h"
#include "game/ui/press_label.h"
#include "game/ui/widget.h"
#include "platform/short_date.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using goc::assets::Rgba;

namespace {

goc::assets::Palette test_pal() {
    goc::assets::Palette p;
    for (int i = 0; i < 256; ++i)
        p[static_cast<std::uint8_t>(i)] =
            Rgba{static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(255 - i),
                 static_cast<std::uint8_t>(i / 2), 255};
    return p;
}

}  // namespace

// 0x4EC3D0 0x5CF7C0: plate 253, 2-px rule 213, one opaque rectangle cut
// per pixel at the clip; the text is drawn into the rectangle (no "whole label" rule).
GOC_TEST(w51l45_press_label_rule_is_2px_and_clip_is_per_pixel) {
    const goc::assets::Palette pal = test_pal();
    goc::present::Framebuffer fb;
    fb.w = 60;
    fb.h = 40;
    const Rgba bg{9, 9, 9, 255};
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, bg);
    goc::game::ui::draw_press_label(fb, nullptr, "", 10, 10, 30, 20, 0, 0, 60, 40, pal);
    const auto at = [&](int x, int y) { return fb.px[static_cast<std::size_t>(y) * fb.w + x]; };
    EXPECT(at(10, 10).r == pal[213].r && at(11, 11).r == pal[213].r);   // 2 rows / columns
    EXPECT(at(12, 12).r == pal[253].r);
    EXPECT(at(39, 29).r == pal[213].r && at(37, 27).r == pal[253].r);
    EXPECT(at(9, 9).r == bg.r && at(40, 30).r == bg.r);
    // Clipped at x = 25: the plate is cut there, nothing past it is touched.
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, bg);
    goc::game::ui::draw_press_label(fb, nullptr, "", 10, 10, 30, 20, 0, 0, 25, 40, pal);
    EXPECT(at(24, 15).r == pal[253].r);
    EXPECT(at(25, 15).r == bg.r && at(39, 29).r == bg.r);
}

// 1a: dword_7B3B78 is a ONE-frame pulse set by a press before the deadline.
GOC_TEST(w51l45_double_click_pulse_is_one_frame) {
    goc::game::ui::DoubleClick d;
    d.step(true, 0.0);
    EXPECT(!d.pulse());
    d.step(false, 0.05);
    d.step(true, 0.2);
    EXPECT(d.pulse());
    d.step(true, 0.22);
    EXPECT(!d.pulse());
}

// The platform date is the locale short date (non-empty for a real time).
GOC_TEST(w51l45_slot_date_is_platform_short_date) {
    const std::string s = goc::platform::short_date(std::time_t{86400 * 365});
    EXPECT(!s.empty());
}

// The file clock's epoch differs by platform (1601 / 2174 / 1970): a file written now is
// dated now, to within a minute.
GOC_TEST(w51l45_new_file_is_dated_now) {
    namespace fs = std::filesystem;
    const fs::path f = goctest::temp_fixture_dir("goc_file_time_now");
    std::error_code ec;
    fs::remove_all(f, ec);
    { std::ofstream(f) << "x"; }
    const auto ft = fs::last_write_time(f, ec);
    EXPECT(!ec);
    const std::time_t t = goc::platform::file_time_to_time_t(ft);
    const std::time_t now = std::time(nullptr);
    EXPECT(t > now - 60 && t < now + 60);
    fs::remove_all(f, ec);
}

// 1c / 1b: GetName 0x5268E0 and the chip text 0x754570, by GetType.
GOC_TEST(w51l45_rooftop_chip_text_and_getname_table) {
    rev3::BookRig r("w51l45_chip");
    if (!r.load() || !r.world.grid() || !r.assets.econ || !r.world.economy()) {
        std::puts("  (no install - skip)");
        return;
    }
    goc::core::Cell c{};
    c.fine_col = 7;   // off-centre
    c.fine_row = 3;
    c.kind_code = 12;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), std::string("Alley"));
    c.kind_code = 4;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), std::string("Unknown"));
    c.kind_code = 0;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), std::string("Unknown"));
    const auto& gs = r.world.economy()->state().group_starts;
    const auto& econ = *r.assets.econ;
    c.kind_code = 10;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), econ[static_cast<std::size_t>(gs[3])].name);
    c.kind_code = 9;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), econ[static_cast<std::size_t>(gs[7])].name);
    c.kind_code = 8;
    c.civic_kind = 1;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), econ[static_cast<std::size_t>(gs[6] + 1)].name);
    c.kind_code = 3;
    c.biz_kind = 5;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), econ[5].name);   // no knowledge test on type 3
    c.kind_code = 1;   // off-centre Lot: GetName (the Empty Land record)
    EXPECT_EQ(r.wq->rooftop_chip_text(c), econ[static_cast<std::size_t>(gs[2])].name);
    c.fine_col = 2;    // block centre, unknown to the human: "Unknown"
    c.fine_row = 2;
    c.known_mask = 0;
    EXPECT_EQ(r.wq->rooftop_chip_text(c), std::string("Unknown"));
}

// The building class is 0x61F870 (cell_category).
GOC_TEST(w51l45_clipboard_building_class_is_0x61F870) {
    goc::core::Cell c{};
    c.fine_col = 7;
    c.fine_row = 3;
    const int h = 0;
    c.kind_code = 10;
    EXPECT_EQ(goc::game::cell_category(c, h), 3);
    c.kind_code = 9;
    EXPECT_EQ(goc::game::cell_category(c, h), 7);
    c.kind_code = 3;
    c.vacant = true;
    EXPECT_EQ(goc::game::cell_category(c, h), 2);
    c.vacant = false;
    c.biz_kind = 0x74;
    EXPECT_EQ(goc::game::cell_category(c, h), 0);
    c.biz_kind = 0x75;
    EXPECT_EQ(goc::game::cell_category(c, h), 1);
    c.biz_kind = 0x80;
    EXPECT_EQ(goc::game::cell_category(c, h), 1);
    c.kind_code = 6;
    EXPECT_EQ(goc::game::cell_category(c, h), 1);
    c.vacant = true;
    EXPECT_EQ(goc::game::cell_category(c, h), 2);
    c.kind_code = 7;
    EXPECT_EQ(goc::game::cell_category(c, h), 2);
    c.vacant = false;
    EXPECT_EQ(goc::game::cell_category(c, h), 5);
    c.kind_code = 8;
    EXPECT_EQ(goc::game::cell_category(c, h), 6);
    c.kind_code = 12;
    EXPECT_EQ(goc::game::cell_category(c, h), 8);
    c.kind_code = 1;   // off-centre Lot, occupied -> 8; vacant -> 2
    EXPECT_EQ(goc::game::cell_category(c, h), 8);
    c.vacant = true;
    EXPECT_EQ(goc::game::cell_category(c, h), 2);
    c.fine_col = 2;
    c.fine_row = 2;   // unknown block-centre Lot -> 8
    c.known_mask = 0;
    EXPECT_EQ(goc::game::cell_category(c, h), 8);
}

// The search is case sensitive, compares "<surname> <forename>" with _strncmp, and
// walks back with a floor of j > 0 (row 0 is only reached by a binary hit).
GOC_TEST(w51l45_clipboard_search_is_retails) {
    rev3::BookRig r("w51l45_search");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const book::BookContext& bx = r.bx();
    book::ClipboardState& cb = r.st.cb;
    cb.open = true;
    cb.focus = true;
    cb.mode = 0;
    const auto row = [](const char* sur, const char* first) {
        book::ClipRow x;
        x.sur = sur;
        x.first = first;
        x.text = std::string(sur) + ", " + first;
        return x;
    };
    cb.rows = {row("Aa", "A"), row("Ab", "B"), row("Ac", "C"), row("Ad", "D"), row("Ae", "E")};
    cb.sel = -1;
    cb.search.clear();
    book::clipboard_type(bx, "A", false);   // binary hit on row 2, walked back to 1, never 0
    EXPECT_EQ(cb.sel, 1);
    cb.search.clear();
    cb.sel = -1;
    book::clipboard_type(bx, "Aa", false);   // mid 2 -> hi 1 -> mid 0: a binary hit on row 0
    EXPECT_EQ(cb.sel, 0);
    cb.search.clear();
    cb.sel = -1;
    book::clipboard_type(bx, "aa", false);   // case sensitive: nothing
    EXPECT_EQ(cb.sel, -1);
    cb.rows = {row("Smith", "John")};
    cb.search.clear();
    book::clipboard_type(bx, "Smith J", false);   // "%s %s": no comma
    EXPECT_EQ(cb.sel, 0);
    cb.search.clear();
    cb.sel = -1;
    book::clipboard_type(bx, "Smith, J", false);
    // (0x5FAAF0): message 9 runs per key, so "Smith" has already selected row 0
    // and the failing "," / " " / "J" prefixes leave the selection where it was.
    EXPECT_EQ(cb.sel, 0);
}

// 0x50E000: the mode-3 mark is class 16 + the witness mark (or class 23 + the
// juror mark); another class never shows it.
GOC_TEST(w51l45_clipboard_mode3_mark_is_class_16_witness_only) {
    rev3::BookRig r("w51l45_m3");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const int h = r.human();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        goc::core::Entity& e = r.ent(i);
        if (e.kind == goc::core::EntityKind::Person && e.raw_tag == 17 && e.alive) {
            e.payroll_flags |= 1u << static_cast<unsigned>(h);
            e.case_witness_mark = static_cast<std::uint8_t>(h + 1);
        }
    }
    bool any = false;
    for (int list = 32; list < 60; ++list)
        for (const book::ClipRow& row : book::clipboard_people(r.bx(), list)) {
            any = true;
            EXPECT(!row.tick);
            if (row.ent != SIZE_MAX && all[row.ent].raw_tag == 17) EXPECT(!row.mark);
        }
    std::printf("  mode-3 rows seen: %s\n", any ? "yes" : "none");
}

// The latched panel buttons act at the release OVER THE SAME ID (0x5EC440);
// a release elsewhere drops the latch and does nothing.
GOC_TEST(w51l45_vault_buttons_fire_on_release_over_same_id) {
    rev3::BookRig r("w51l45_vault");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    book::SaveLoadPage& v = r.screen->saveload;
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    r.st.saveload = true;
    const auto cx = [](const goc::game::ui::Widget* w) {
        return static_cast<float>(w->rect.x + w->rect.w / 2);
    };
    const auto cy = [](const goc::game::ui::Widget* w) {
        return static_cast<float>(w->rect.y + w->rect.h / 2);
    };
    goc::game::ui::WidgetList wl;
    book::BookScreen::page_layout(v, ps, wl, -1.0f, -1.0f);
    const auto* vol = rev3::find_widget(wl, book::kOptVolumeId);
    EXPECT(vol != nullptr);
    if (!vol) return;
    // Press Volume: only the latch, no panel yet.
    vol->on_click();
    EXPECT_EQ(r.st.opt.latch, book::kOptVolumeId);
    EXPECT(r.st.opt.panel == book::OptPanel::None);
    v.track(ps, cx(vol), cy(vol), true);   // still held over it
    EXPECT_EQ(r.st.opt.latch, book::kOptVolumeId);
    v.track(ps, cx(vol), cy(vol), false);  // released over it: the panel opens
    EXPECT_EQ(r.st.opt.latch, 0);
    EXPECT(r.st.opt.panel == book::OptPanel::Volume);
    // Press CD, slide to Volume's button, release there: nothing opens, the latch is gone.
    goc::game::ui::WidgetList wl2;
    book::BookScreen::page_layout(v, ps, wl2, -1.0f, -1.0f);
    const auto* cd2 = rev3::find_widget(wl2, book::kOptCdId);
    const auto* vol2 = rev3::find_widget(wl2, book::kOptVolumeId);
    EXPECT(cd2 && vol2);
    if (!cd2 || !vol2) return;
    cd2->on_click();
    EXPECT_EQ(r.st.opt.latch, book::kOptCdId);
    v.track(ps, cx(vol2), cy(vol2), true);
    EXPECT_EQ(r.st.opt.latch, 0);
    v.track(ps, cx(vol2), cy(vol2), false);
    EXPECT(r.st.opt.panel == book::OptPanel::Volume);   // CD did not open
}

// The knob press is a hit only on an opaque pixel of its frame (0x6A1420).
GOC_TEST(w51l45_volume_knob_hit_is_the_frame_mask) {
    rev3::BookRig r("w51l45_knob");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    book::SaveLoadPage& v = r.screen->saveload;
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    r.st.saveload = true;
    r.st.opt.panel = book::OptPanel::Volume;
    goc::game::ui::WidgetList wl;
    book::BookScreen::page_layout(v, ps, wl, -1.0f, -1.0f);
    const auto* k = rev3::find_widget(wl, book::kOptSfxKnobId);
    EXPECT(k != nullptr);
    if (!k) return;
    EXPECT(static_cast<bool>(k->mask));
    if (!k->mask) return;
    int opaque = 0, clear = 0;
    for (int y = k->rect.y; y < k->rect.y + k->rect.h; ++y)
        for (int x = k->rect.x; x < k->rect.x + k->rect.w; ++x) {
            if (k->mask(x, y)) ++opaque; else ++clear;
        }
    std::printf("  knob frame %dx%d: %d opaque, %d transparent\n", k->rect.w, k->rect.h, opaque,
                clear);
    EXPECT(opaque > 0);
    for (int y = k->rect.y; y < k->rect.y + k->rect.h; ++y)
        for (int x = k->rect.x; x < k->rect.x + k->rect.w; ++x) {
            const auto* hit = wl.at(static_cast<float>(x), static_cast<float>(y));
            if (!k->mask(x, y)) EXPECT(!hit || hit->id != book::kOptSfxKnobId);
        }
}

// `? " * < > /` are inserted, and a save under such a name FAILS after the old
// file is unlinked (0x703F80, 0x7017F0): the code-9000 box, no write.
GOC_TEST(w51l45_savename_illegal_chars_insert_and_save_fails) {
    rev3::BookRig r("w51l45_savename");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    book::SaveLoadPage& v = r.screen->saveload;
    int writes = 0;
    v.set_hooks(book::SaveLoadHooks{[&](const std::string&) { ++writes; return true; },
                                    [&](const std::string&, bool*) { return true; }, {}});
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    r.st.saveload = true;
    r.st.opt.panel = book::OptPanel::SlotList;
    r.st.opt.slot_mode = 4;
    r.st.slot_sel = 2;
    r.st.save_name_focus = true;
    book::save_name_type(r.st, "a?b");
    EXPECT_EQ(r.st.save_name, std::string("a?b"));
    rev3::press(v, ps, book::kVaultAcceptId);
    v.track(ps, 0.0f, 0.0f, false);   // Two vault updates under the busy plate
    v.track(ps, 0.0f, 0.0f, false);
    EXPECT_EQ(writes, 0);
    EXPECT(r.confirm.active && r.confirm.text == book::kOptSaveFailed);
    EXPECT_EQ(r.st.slot_sel, -1);
}

// 1e: every list rebuild empties the search box.
GOC_TEST(w51l45_clipboard_rebuild_empties_the_search_box) {
    rev3::BookRig r("w51l45_rebuild");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    book::clipboard_open(r.bx());
    r.st.cb.search = "Sm";
    r.st.cb.scroll = 3;
    book::clipboard_refresh(r.bx());
    EXPECT(r.st.cb.search.empty());
    EXPECT_EQ(r.st.cb.scroll, 0);
}

// 1b: a press on a typed cell makes the chip; a press on a type-0 cell (a road) leaves
// the old chip and drops the press edge; the pulse + the cell dword_902C6C opens the popup,
// even after the chip ran out (dword_902C6C is never cleared by the timeout).
GOC_TEST(w51l45_rooftop_road_press_keeps_chip_and_latch_survives_timeout) {
    rev3::BookRig r("w51l45_roof");
    if (!r.load() || !r.world.grid() || !r.assets.econ) {
        std::puts("  (no install - skip)");
        return;
    }
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{1, 2, 3, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::BookPaint paint{fb, ps, r.assets};
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    r.st.right_mode = goc::game::ui::BookRight::Map;
    const goc::core::CityGrid& g = *r.world.grid();
    int bc = -1, br = -1, rc = -1, rr = -1;
    for (int y = 10; y < static_cast<int>(g.fine_height()) - 10 && bc < 0; ++y)
        for (int x = 10; x < static_cast<int>(g.fine_width()) - 10 && bc < 0; ++x) {
            const auto* c = g.at(x, y);
            if (c && c->kind_code == 3 && c->master_col == 0xFFFF) {
                bc = x;
                br = y;
            }
        }
    for (int y = 10; y < static_cast<int>(g.fine_height()) - 10 && rc < 0; ++y)
        for (int x = 10; x < static_cast<int>(g.fine_width()) - 10 && rc < 0; ++x) {
            const auto* c = g.at(x, y);
            if (c && static_cast<std::int8_t>(c->kind_code) <= 0 && c->master_col == 0xFFFF) {
                rc = x;
                rr = y;
            }
        }
    EXPECT(bc >= 0 && rc >= 0);
    if (bc < 0 || rc < 0) return;
    r.st.map_zoom = goc::game::ui::kBookMapRoofLevel;
    r.st.map_dirty = true;
    const goc::game::ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float x = static_cast<float>(wr.x + wr.w / 2), y = static_cast<float>(wr.y + wr.h / 2);
    const auto centre_on = [&](int c, int rw) {
        r.st.map_cx = goc::game::ui::book_cell_world(c);
        r.st.map_cy = goc::game::ui::book_cell_world(rw);
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
    };
    centre_on(bc, br);
    r.st.press_edge = true;
    EXPECT(r.screen->click(fc, x, y));
    const auto& lb = r.st.map_label;
    EXPECT(lb.active);
    const std::string chip = lb.text;
    const int chip_fc = lb.fc, chip_fr = lb.fr;
    EXPECT(!r.st.press_edge);
    // A road cell: no new chip, the old one stays.
    centre_on(rc, rr);
    r.st.press_edge = true;
    EXPECT(r.screen->click(fc, x, y));
    EXPECT(lb.active);
    EXPECT_EQ(lb.text, chip);
    EXPECT(lb.fc == chip_fc && lb.fr == chip_fr);
    EXPECT_EQ(r.st.biz_open_fc, -1);
    // The chip runs out; the double-click pulse on the last chipped cell still opens the popup.
    r.st.map_label.active = false;
    centre_on(bc, br);
    r.st.dbl.step(true, 1.0);
    r.st.dbl.step(false, 1.05);
    r.st.dbl.step(true, 1.2);
    EXPECT(r.screen->click(fc, x, y));
    EXPECT_EQ(r.st.biz_open_fc, chip_fc);
    EXPECT_EQ(r.st.biz_open_fr, chip_fr);
    EXPECT(!lb.active);
}

GOC_TEST(ext_options_objectives_type14_704E30) {
    rev3::BookRig r("ext_objectives");
    if (!r.load()) { std::puts("  SKIP: no scene"); return; }
    auto& page = r.screen->saveload;
    r.st.open = true;
    r.st.saveload = true;
    for (int width : {640, 800}) {
        const auto ps = goc::game::ui::page_space(width, width * 3 / 4);
        r.st.opt.objectives = true;
        r.world.set_description(std::string("Brief."));
        goc::game::ui::WidgetList compact;
        page.layout(ps, compact);
        const auto* small_ok = rev3::find_widget(compact, 408);
        const auto* small_close = rev3::find_widget(compact, 400);
        EXPECT(small_ok && small_close);
        if (!small_ok || !small_close) return;
        std::string long_text;
        for (int n = 0; n < 15; ++n) long_text += "Briefing line.\n";
        r.world.set_description(long_text);
        goc::game::ui::WidgetList wl;
        page.layout(ps, wl);
        const auto* ok = rev3::find_widget(wl, 408);
        const auto* close = rev3::find_widget(wl, 400);
        EXPECT(ok && close);
        if (!ok || !close) return;
        EXPECT(ok->rect.y - close->rect.y > small_ok->rect.y - small_close->rect.y);
        EXPECT_EQ(close->rect.y, small_close->rect.y);   // 0x738520 leaves y untouched
        EXPECT(close->rect.y >= ps.oy);
        const float x = static_cast<float>(ok->rect.x + ok->rect.w / 2);
        const float y = static_cast<float>(ok->rect.y + ok->rect.h / 2);
        EXPECT(wl.at(x, y) == ok);
        ok->on_click();
        EXPECT(r.st.opt.objectives && r.st.opt.latch == 408);
        page.track(ps, x, y, false);
        EXPECT(!r.st.opt.objectives);
        r.st.opt.objectives = true;
        close->on_click();
        EXPECT(!r.st.opt.objectives);

        r.st.opt.objectives = true;
        r.world.set_description(long_text + long_text + long_text);
        goc::game::ui::WidgetList huge;
        page.layout(ps, huge);
        const auto* far_ok = rev3::find_widget(huge, 408);
        const auto* fixed = rev3::find_widget(huge, 400);
        EXPECT(far_ok && fixed);
        if (!far_ok || !fixed) return;
        EXPECT_EQ(fixed->rect.y, small_close->rect.y);
        EXPECT(far_ok->rect.y > ps.Y(480));
        goc::present::Framebuffer fb;
        fb.w = width;
        fb.h = width * 3 / 4;
        fb.px.resize(static_cast<std::size_t>(fb.w) * fb.h);
        goc::present::Camera cam;
        goc::game::Selection sel;
        goc::game::FrameContext fc{fb, cam, 1, sel};
        for (bool held : {true, false}) {
            goc::platform::InputFrame in;
            in.enter_held = held;
            auto act = goc::game::ActionFrame::route(in);
            r.screen->key_input(fc, act, in, false);
            EXPECT_EQ(r.st.opt.objectives_enter, held);
            EXPECT_EQ(r.st.opt.objectives, held);
        }
    }
}
