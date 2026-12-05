// (the 1.2 tester's grey squares over the right-page icon
// strips): on the 800 rung the book's offsTab-3 strips draw from retail's 800
// records, not the 640 ones scaled x1.25. The strip draw 0x629B10 puts the base
// frame at the record (x,y) and item i at (x + xoffs[3][i], y + yoffs[3][i]);
// 0x5FC220 points the tables at 0x7A6680 / 0x7A6698 (640: x 26, y 6 + 34i) or
// 0x7AB370 / 0x7AB388 (800: x 27, y 9 + 43i). The verb strip's four records
// (0x7A6310 / 0x7AB000 +286..+334), the lawyer's crime-type strip (0x7A8770 /
// 0x7AD460 +234), the hire strip (0x7A6770 / 0x7AB460 +2318) and the personnel
// strip (0x7A70F8 / 0x7ABDE8 +2368) all sit at (324,43) / (410,51). The 640
// rung is unchanged.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>

#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book/strip_hit.h"
#include "game/ui/book_layout.h"
#include "game/ui/page_space.h"
#include "game/ui/verb_picker.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::assets::Rgba;
using goc::core::EntityKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::find_widget;

namespace {

constexpr const char* kSkipGl1 = "  (no install - skip)\n";

bool rect_is(const ui::WidgetRect& r, int x, int y, int w, int h) {
    if (r.x == x && r.y == y && r.w == w && r.h == h) return true;
    std::printf("    rect (%d,%d %dx%d) != (%d,%d %dx%d)\n", r.x, r.y, r.w, r.h, x, y, w, h);
    return false;
}

// The gang / map spread up on a lieutenant with a hood, the orders book open.
bool stage_orders(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = true;
    return true;
}

struct Box {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < 0; }
    void add(int x, int y) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }
};

}  // namespace

// The berth helper reads both rungs' records: 640 (324,43) + (26, 6 + 34i),
// 800 (410,51) + (27, 9 + 43i).
GOC_TEST(gl1_offstab3_berths_are_the_retail_records) {
    EXPECT_EQ(ui::kBVerbStrip.x6, 324);
    EXPECT_EQ(ui::kBVerbStrip.y6, 43);
    EXPECT_EQ(ui::kBVerbStrip.x8, 410);
    EXPECT_EQ(ui::kBVerbStrip.y8, 51);
    for (int i = 0; i < 11; ++i) {
        const ui::B b = ui::verb_slot_b(ui::kBVerbStrip, i);
        EXPECT_EQ(b.x6, 324 + 26);
        EXPECT_EQ(b.y6, 43 + 6 + 34 * i);
        EXPECT_EQ(b.x8, 410 + 27);
        EXPECT_EQ(b.y8, 51 + 9 + 43 * i);
        // The 640 slot is the old ui::kVerbSlotX / verb_slot_y one.
        EXPECT_EQ(b.x6, ui::kVerbStripX + ui::kVerbSlotX);
        EXPECT_EQ(b.y6, ui::kVerbStripY + ui::verb_slot_y(i));
    }
    // The hire / personnel strip shares the berth.
    EXPECT(book::kBHpStrip.x6 == 324 && book::kBHpStrip.y6 == 43 &&
           book::kBHpStrip.x8 == 410 && book::kBHpStrip.y8 == 51);
    // offsTab 2 under kBCatCol (307,51): x 20, y 51 + 43i; 640 (243,44) + (17, 38/73/107/141).
    for (int i = 0; i < 4; ++i) {
        const ui::B c = ui::cat_tab_b(i);
        EXPECT_EQ(c.x6, 243 + 17);
        EXPECT_EQ(c.y6, 44 + ui::kCatSlotY[i]);
        EXPECT_EQ(c.x8, 307 + 20);
        EXPECT_EQ(c.y8, 51 + 51 + 43 * i);
    }
    for (int i = 0; i < ui::kRepTabs; ++i) {
        const ui::B c = ui::rep_tab_b(i);
        EXPECT_EQ(c.x8, 327);
        EXPECT_EQ(c.y8, 102 + 43 * i);
    }
}

// The window mapping: at 1024x768 (the 800 canvas 1:1 at (112,84)) the base
// plate goes to canvas (410,51) and slot i to (437, 60 + 43i); at 640x480 both
// stay the 640 ps.X / ps.Y they were.
GOC_TEST(gl1_offstab3_berths_map_per_rung) {
    const PageSpace hi = ui::page_space(1024, 768);
    EXPECT(hi.hi);
    EXPECT_EQ(hi.ox, 112);
    EXPECT_EQ(hi.oy, 84);
    EXPECT_EQ(hi.BX(ui::kBVerbStrip), 112 + 410);
    EXPECT_EQ(hi.BY(ui::kBVerbStrip), 84 + 51);
    for (int i = 0; i < 11; ++i) {
        const ui::B b = ui::verb_slot_b(ui::kBVerbStrip, i);
        EXPECT_EQ(hi.BX(b), 112 + 437);
        EXPECT_EQ(hi.BY(b), 84 + 60 + 43 * i);
    }
    const PageSpace lo = ui::page_space(640, 480);
    EXPECT(!lo.hi);
    EXPECT_EQ(lo.BX(ui::kBVerbStrip), lo.X(ui::kVerbStripX));
    EXPECT_EQ(lo.BY(ui::kBVerbStrip), lo.Y(ui::kVerbStripY));
    for (int i = 0; i < 11; ++i) {
        const ui::B b = ui::verb_slot_b(ui::kBVerbStrip, i);
        EXPECT_EQ(lo.BX(b), lo.X(ui::kVerbStripX + ui::kVerbSlotX));
        EXPECT_EQ(lo.BY(b), lo.Y(ui::kVerbStripY + ui::verb_slot_y(i)));
        const ui::WidgetRect w = book::berth_rect(lo, b, 34, 34);
        const ui::WidgetRect p = book::page_widget(lo, ui::kVerbStripX + ui::kVerbSlotX,
                                                   ui::kVerbStripY + ui::verb_slot_y(i), 34, 34);
        EXPECT(rect_is(w, p.x, p.y, p.w, p.h));
    }
    // The probe twin: the 800 slot's corner is in, the old x1.25 one's top row is not.
    const float px = 112.0f + 437.0f, py = 84.0f + 60.0f;
    const ui::PageProbe on{hi, px, py};
    EXPECT(on.berth(ui::verb_slot_b(ui::kBVerbStrip, 0), 34, 34));
    const float qy = 84.0f + 60.0f + 43.0f * 10.0f + 42.0f;   // below slot 10's 42-px rect
    const ui::PageProbe off{hi, px, qy};
    EXPECT(!off.berth(ui::verb_slot_b(ui::kBVerbStrip, 10), 34, 34));
}

// The gang page lays the verb slots 743+i and the category tabs 729-732 out on
// each rung's records with retail's item boxes (0x62A940 / 0x62ACA0, book/
// strip_hit.h): the frState1 frame's size + 1 (both edges counted), clipped to
// the plate's extents. 1024x768 (s 1, origin (112,84)): verb plates 800 fr28/29/
// 42/53 69x519 hot (0,0) -> x 410..478, lit 44x44 -> box x 437..478 (42),
// y 60+43i..104+43i (45). 640x480: plates 640 fr28 hot (4,-2) / fr29/42/53 hot
// (5,-2) -> right edge 382, lit 36x36 -> box x 350..382 (33), y 49+34i..85+34i
// (37). Category column: LieutLeft fr83 (800 86x517 hot 0,0; 640 71x412 hot
// 0,-1), lit fr53 44x44 / 36x36 -> 45x45 / 37x37.
GOC_TEST(gl1_verb_and_category_widgets_ride_the_800_record) {
    BookRig r("gl1w");
    if (!r.load() || !stage_orders(r)) {
        std::printf(kSkipGl1);
        return;
    }
    const PageSpace hi = ui::page_space(1024, 768);
    const PageSpace lo = ui::page_space(640, 480);
    for (int cat = 0; cat < 4; ++cat) {
        r.st.book_cat = cat;
        ui::WidgetList wh, wlo;
        book::BookScreen::page_layout(r.screen->gang, hi, wh, -1.0f, -1.0f);
        book::BookScreen::page_layout(r.screen->gang, lo, wlo, -1.0f, -1.0f);
        for (int i = 0; i < ui::kVerbCats[cat].count; ++i) {
            const ui::Widget* w = find_widget(wh, book::kVerbSlotId0 + i);
            EXPECT(w != nullptr);
            if (w) EXPECT(rect_is(w->rect, 112 + 437, 84 + 60 + 43 * i, 42, 45));
            const ui::Widget* v = find_widget(wlo, book::kVerbSlotId0 + i);
            EXPECT(v != nullptr);
            if (v) EXPECT(rect_is(v->rect, 350, 49 + 34 * i, 33, 37));
        }
        for (int i = 0; i < 4; ++i) {
            const ui::Widget* w = find_widget(wh, book::kCatTabId0 + i);
            EXPECT(w != nullptr);
            if (w) EXPECT(rect_is(w->rect, 112 + 327, 84 + ui::kCatItemY8[i], 45, 45));
            const ui::Widget* v = find_widget(wlo, book::kCatTabId0 + i);
            EXPECT(v != nullptr);
            if (v) EXPECT(rect_is(v->rect, 260, 44 + ui::kCatSlotY[i], 37, 37));
        }
    }
}

// The HOODS sort strip 743-753 at 1024x768 sits on the same 800 record (plate
// fr66 69x519, lit fr67 44x44: the verb strip's boxes).
GOC_TEST(gl1_hoods_sort_strip_rides_the_800_record) {
    BookRig r("gl1h");
    if (!r.load()) {
        std::printf(kSkipGl1);
        return;
    }
    r.st.right_mode = ui::BookRight::Hoods;
    const PageSpace hi = ui::page_space(1024, 768);
    ui::WidgetList wl;
    book::BookScreen::page_layout(r.screen->hire, hi, wl, -1.0f, -1.0f);
    for (int i = 0; i < 11; ++i) {
        const ui::Widget* w = find_widget(wl, book::kHpStripId0 + i);
        EXPECT(w != nullptr);
        if (w) EXPECT(rect_is(w->rect, 112 + 437, 84 + 60 + 43 * i, 42, 45));
    }
}

// Drawn at 1024x768: the Business plate (800 fr28, hot 0,0) starts at canvas
// (410,51), and an armed verb's lit face (800 fr93+i, 44x44, hot -2,-2) lands
// inside its slot's 800 berth (437, 60 + 43i) - the face and the plate's baked
// icon on the same record, where the x1.25 map put them ~5 px apart.
GOC_TEST(gl1_verb_strip_draws_plate_and_face_on_the_800_record) {
    BookRig r("gl1d");
    if (!r.load() || !stage_orders(r) || !r.assets.mg_lr) {
        std::printf(kSkipGl1);
        return;
    }
    r.st.book_cat = 0;
    const PageSpace ps = ui::page_space(1024, 768);
    const Rgba bg{1, 2, 3, 255};
    const auto shot = [&](int armed_kind) {
        goc::present::Framebuffer fb;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, bg);
        r.st.order_pending = armed_kind;
        const book::BookPaint paint{fb, ps, r.assets};
        r.screen->gang.draw_verbs(paint, 2.0f, 2.0f);
        return fb;
    };
    const auto same = [](Rgba a, Rgba b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
    const goc::present::Framebuffer base = shot(-1);
    Box plate;
    for (int y = 0; y < base.h; ++y)
        for (int x = 0; x < base.w; ++x)
            if (!same(base.px[static_cast<std::size_t>(y) * base.w + x], bg)) plate.add(x, y);
    EXPECT(!plate.empty());
    EXPECT_EQ(plate.x0, 112 + 410);
    EXPECT_EQ(plate.y0, 84 + 51);
    const int slot = 2;
    const goc::present::Framebuffer lit = shot(ui::kVerbCats[0].verbs[slot].kind);
    Box face;
    for (int y = 0; y < lit.h; ++y)
        for (int x = 0; x < lit.w; ++x) {
            const std::size_t k = static_cast<std::size_t>(y) * lit.w + x;
            if (!same(lit.px[k], base.px[k])) face.add(x, y);
        }
    EXPECT(!face.empty());
    const int fx = 112 + 437 - 2, fy = 84 + 60 + 43 * slot - 2;   // berth + hot
    EXPECT(face.x0 >= fx && face.x1 < fx + 44);
    EXPECT(face.y0 >= fy && face.y1 < fy + 44);
    r.st.order_pending = -1;
}

// Both edges count and the first item wins (0x62ACA0): at 1024x768 slot
// 0's box runs to y 104 and slot 1's starts at 103, so rows 103-104 press slot
// 0 and row 105 slot 1; column 478 (the plate's last) is in, 479 is not.
GOC_TEST(gl1_verb_items_count_both_edges_first_item_wins) {
    BookRig r("gl1e");
    if (!r.load() || !stage_orders(r)) {
        std::printf(kSkipGl1);
        return;
    }
    r.st.book_cat = 1;
    const PageSpace hi = ui::page_space(1024, 768);
    ui::WidgetList wl;
    book::BookScreen::page_layout(r.screen->gang, hi, wl, -1.0f, -1.0f);
    const auto id_at = [&](int cx, int cy) {
        const ui::Widget* w = wl.at(112.0f + static_cast<float>(cx) + 0.5f,
                                    84.0f + static_cast<float>(cy) + 0.5f);
        return w ? w->id : -1;
    };
    EXPECT_EQ(id_at(437, 104), book::kVerbSlotId0);
    EXPECT_EQ(id_at(437, 103), book::kVerbSlotId0);
    EXPECT_EQ(id_at(437, 105), book::kVerbSlotId0 + 1);
    EXPECT_EQ(id_at(478, 60), book::kVerbSlotId0);
    EXPECT(id_at(479, 60) != book::kVerbSlotId0);
    EXPECT(id_at(436, 60) != book::kVerbSlotId0);
}

// The case-3 caption anchor (0x62ACA0): x + w + xoffs + 5, y + yoffs with
// the frState1 frame's width: 640 350 + 36 + 5 = 391; 800 437 + 44 + 5 = 486.
GOC_TEST(gl1_verb_caption_anchor_is_frame_width_plus_5) {
    BookRig r("gl1t");
    if (!r.load() || !r.assets.mg_lr) {
        std::printf(kSkipGl1);
        return;
    }
    for (const PageSpace ps : {ui::page_space(640, 480), ui::page_space(1024, 768)}) {
        for (int cat = 0; cat < 4; ++cat) {
            const ui::VerbCat& vc = ui::kVerbCats[cat];
            const book::StripHit h{ps, book::book_bank(r.assets, ps.hi, r.assets.mg_lr),
                                   ui::kBVerbStrip, vc.base_fr, vc.lit_fr};
            for (int i = 0; i < vc.count; ++i) {
                const ui::B sb = ui::verb_slot_b(ui::kBVerbStrip, i);
                EXPECT_EQ(h.tip_x(sb), ps.hi ? 112 + 486 : 391);
                EXPECT_EQ(h.tip_y(sb), ps.hi ? 84 + 60 + 43 * i : 49 + 34 * i);
            }
        }
    }
}

// The item boxes are clipped to the plate's extents only: every pixel of every
// box is an opaque plate pixel, so the box is exactly retail's mask AND item
// test (0x6A1420 then) for every strip this lane ports, on both rungs.
GOC_TEST(gl1_strip_plates_are_opaque_under_every_item_box) {
    BookRig r("gl1o");
    if (!r.load()) {
        std::printf(kSkipGl1);
        return;
    }
    struct Strip {
        const std::optional<goc::assets::SpriteBank>* bank;
        ui::B rec;
        std::size_t base, lit;
        int n;
        bool cat;
    };
    const auto& a = r.assets;
    std::vector<Strip> strips;
    for (const ui::VerbCat& vc : ui::kVerbCats)
        strips.push_back({&a.mg_lr, ui::kBVerbStrip, vc.base_fr, vc.lit_fr, vc.count, false});
    strips.push_back({&a.mg_lr, book::kBHpStrip, 66, 67, 11, false});
    strips.push_back({&a.mg_lr, book::kBHpStrip, 107, 108, 3, false});
    strips.push_back({&a.mg_lwr, ui::B{324, 43, 410, 51}, 0, 1, 11, false});
    strips.push_back({&a.mg_ll, ui::kBCatCol, ui::kCatBaseFr, ui::kCatLitFr, 4, true});
    for (const PageSpace ps : {ui::page_space(640, 480), ui::page_space(1024, 768)}) {
        for (const Strip& st : strips) {
            const auto& bank = book::book_bank(a, ps.hi, *st.bank);
            if (!bank) continue;
            const book::StripHit h{ps, bank, st.rec, st.base, st.lit};
            EXPECT(h.plate != nullptr && h.lit != nullptr);
            for (int i = 0; i < st.n; ++i) {
                const ui::WidgetRect b =
                    h.item(st.cat ? ui::cat_tab_b(i) : ui::verb_slot_b(st.rec, i));
                EXPECT(b.w > 0 && b.h > 0);
                int holes = 0;
                for (int y = b.y; y < b.y + b.h; ++y)
                    for (int x = b.x; x < b.x + b.w; ++x)
                        if (!h.on_plate(static_cast<float>(x) + 0.5f,
                                        static_cast<float>(y) + 0.5f))
                            ++holes;
                if (holes)
                    std::printf("    rung %d strip base %zu item %d: %d holes\n",
                                ps.hi ? 800 : 640, st.base, i, holes);
                EXPECT_EQ(holes, 0);
            }
        }
    }
}

// The map under the orders strip (0x58F100 asks 0x58FE00 before the map): the
// plate's opaque pixels swallow the press (no map client there); past the plate
// the map takes it. 1024x768: the plate is canvas x 410..478.
GOC_TEST(gl1_map_band_is_the_plate) {
    BookRig r("gl1m");
    if (!r.load() || !stage_orders(r)) {
        std::printf(kSkipGl1);
        return;
    }
    r.st.book_cat = 0;
    const PageSpace hi = ui::page_space(1024, 768);
    const ui::VerbCat& vc = ui::kVerbCats[0];
    const book::StripHit h{hi, book::book_bank(r.assets, true, r.assets.mg_lr),
                           ui::kBVerbStrip, vc.base_fr, vc.lit_fr};
    const auto client_at = [&](float x, float y) {
        ui::WidgetList wl;
        book::BookScreen::page_layout(r.screen->map, hi, wl, x, y);
        return find_widget(wl, book::kMapClientId) != nullptr;
    };
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{1, 2, 3, 255});
    r.screen->map.draw(book::BookPaint{fb, hi, r.assets}, -1.0f, -1.0f);   // the tile cache
    EXPECT(r.st.map_scale > 0.0f);
    const float px = 112.0f + 420.5f, py = 84.0f + 400.5f;   // on the plate
    const float qx = 112.0f + 479.5f;                         // the map, past it
    EXPECT(h.on_plate(px, py));
    EXPECT(!h.on_plate(qx, py));
    EXPECT(!client_at(px, py));
    EXPECT(client_at(qx, py));
}

// The HOODS sort strip at 640x480 (plate fr66 hot (5,-2), lit fr67 36x36): key
// 2's box runs to key 3's top + 2 (rows 151-153 at x 352), so a press at key 3's
// top + 2 takes key 2 (the first item, 0x62A940) and one at + 4 key 3 -
// the values test_book_pages' hire pin moves to (handback_gl1_tests.diff).
GOC_TEST(gl1_hoods_strip_overlap_rows_take_the_first_key) {
    BookRig r("gl1k");
    if (!r.load()) {
        std::printf(kSkipGl1);
        return;
    }
    r.st.right_mode = ui::BookRight::Hoods;
    const PageSpace lo = ui::page_space(640, 480);
    ui::WidgetList wl;
    book::BookScreen::page_layout(r.screen->hire, lo, wl, -1.0f, -1.0f);
    const auto id_at = [&](int x, int y) {
        const ui::Widget* w = wl.at(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
        return w ? w->id : -1;
    };
    const int top3 = 43 + ui::verb_slot_y(3);
    EXPECT_EQ(id_at(352, top3 + 2), book::kHpStripId0 + 2);
    EXPECT_EQ(id_at(352, top3 + 4), book::kHpStripId0 + 3);
    EXPECT_EQ(id_at(382, top3 + 4), book::kHpStripId0 + 3);   // the plate's last column
    EXPECT(id_at(383, top3 + 4) != book::kHpStripId0 + 3);
}
