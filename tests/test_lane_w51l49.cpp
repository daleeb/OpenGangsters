// L49 (ui_book): (retail's piece3 hit = the record's fr0 frame box,
// hot spot included, through its 1-bit mask: 0x62A6C0 -> 0x6A1420), (Diplomacy's boxes),
// (the Diplomacy marks read the pending / live rows, not a lagged snapshot).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>

#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/book_layout.h"
#include "game/ui/page_space.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::find_widget;

namespace {
constexpr const char* kSkip = "  (no install - skip)\n";

bool rect_is(const ui::WidgetRect& r, int x, int y, int w, int h) {
    if (r.x == x && r.y == y && r.w == w && r.h == h) return true;
    std::printf("    rect (%d,%d %dx%d) != (%d,%d %dx%d)\n", r.x, r.y, r.w, r.h, x, y, w, h);
    return false;
}

goc::present::Framebuffer page_fb() {
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(static_cast<std::size_t>(640) * 480, goc::assets::Rgba{1, 2, 3, 255});
    return fb;
}
bool region_differs(const goc::present::Framebuffer& a, const goc::present::Framebuffer& b,
                    int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const auto& p = a.px[static_cast<std::size_t>(y) * a.w + x];
            const auto& q = b.px[static_cast<std::size_t>(y) * b.w + x];
            if (p.r != q.r || p.g != q.g || p.b != q.b) return true;
        }
    return false;
}
}  // namespace

// The ORDERS / REPORTS toggles are hit on LL fr38 / fr35 (hot spot included), not the
// 640 design rects 3 / 2 px below the art.
GOC_TEST(w51_318_toggles_take_the_frame_hot_spot) {
    BookRig r("w51l49a");
    if (!r.load()) { std::printf(kSkip); return; }
    const PageSpace ps = ui::page_space(640, 480);
    ui::WidgetList wl;
    r.screen->gang.layout(ps, wl);
    const ui::Widget* o = find_widget(wl, book::kTogOrdersId);
    const ui::Widget* p = find_widget(wl, book::kTogReportsId);
    EXPECT(o && rect_is(o->rect, 243, 41, 29, 29));
    EXPECT(p && rect_is(p->rect, 268, 42, 29, 28));
    ui::WidgetList lw;
    r.screen->lawyer.layout(ps, lw);
    const ui::Widget* lo = find_widget(lw, book::kLawTogOrdersId);
    const ui::Widget* lp = find_widget(lw, book::kLawTogReportsId);
    EXPECT(lo && rect_is(lo->rect, 243, 41, 29, 29));
    EXPECT(lp && rect_is(lp->rect, 268, 42, 29, 28));
    ui::WidgetList aw;
    r.screen->accountant.layout(ps, aw);
    const ui::Widget* ao = find_widget(aw, book::kAcctOrdersTogId);
    const ui::Widget* ap = find_widget(aw, book::kAcctReportsTogId);
    EXPECT(ap && rect_is(ap->rect, 268, 42, 29, 28));
    if (ao) EXPECT(rect_is(ao->rect, 243, 41, 29, 29));
    // A point above the art (y 40) no longer toggles; one on its first row inside the box does
    // not need an opaque pixel to be inside the rect.
    EXPECT(!wl.at(250.0f, 40.0f) || wl.at(250.0f, 40.0f)->id != book::kTogOrdersId);
}

// The 231 / 232 arrows and the hire column are the frames' boxes (579..605 x 188..233).
GOC_TEST(w51_318_hire_boxes_take_the_frame_hot_spot) {
    BookRig r("w51l49b");
    if (!r.load()) { std::printf(kSkip); return; }
    const PageSpace ps = ui::page_space(640, 480);
    const auto& sp = book::book_bank(r.assets, ps.hi, r.assets.mg_spres);
    const auto& ll = book::book_bank(r.assets, ps.hi, r.assets.mg_ll);
    const book::PieceBox up = book::piece_box(ps, sp, book::kBHireUp, book::kHireUpFr, {});
    const book::PieceBox dn = book::piece_box(ps, sp, book::kBHireDown, book::kHireDownFr, {});
    EXPECT(rect_is(up.rect, 579, 188, 27, 46));
    EXPECT(rect_is(dn.rect, 579, 244, 27, 46));
    // The hire column (568, 319 + 27 row): sack fr6 28x25, the rest 26x25 on LL frames 9 / 25 / 18 / 79.
    const std::size_t frs[5] = {6, 9, 25, 18, 79};
    for (int i = 0; i < 5; ++i) {
        const ui::B b{568, static_cast<short>(319 + 27 * i), 711, static_cast<short>(395 + 36 * i)};
        const book::PieceBox c = book::piece_box(ps, ll, b, frs[i], {});
        EXPECT(rect_is(c.rect, 568, 319 + 27 * i, i == 0 ? 28 : 26, 25));
    }
}

// 0x6A1420's mask bit is "palette index != 0" inside the half-open box.
GOC_TEST(w51_324_mask_bit_is_index_nonzero) {
    BookRig r("w51l49c");
    if (!r.load()) { std::printf(kSkip); return; }
    const PageSpace ps = ui::page_space(640, 480);
    const auto& sp = book::book_bank(r.assets, ps.hi, r.assets.mg_spres);
    EXPECT(sp && sp->size() > 7);
    if (!sp || sp->size() <= 7) return;
    const goc::assets::Sprite& f = (*sp)[7];
    EXPECT_EQ(f.w, 27);
    EXPECT_EQ(f.h, 46);
    EXPECT_EQ(f.hotspot_x, -5);
    EXPECT(!book::sprite_mask_hit(f, 584, 188, 584, 188));   // frame (5,0) is index 0
    EXPECT(book::sprite_mask_hit(f, 584, 188, 588, 188));    // frame (9,0) is opaque
    EXPECT(!book::sprite_mask_hit(f, 584, 188, 578, 188));   // left of x + hotX = 579
    EXPECT(!book::sprite_mask_hit(f, 584, 188, 606, 188));   // x = 579 + 27 is excluded
    // The widget falls through a transparent pixel of its own box and takes an opaque one.
    const book::PieceBox up = book::piece_box(ps, sp, book::kBHireUp, book::kHireUpFr, {});
    EXPECT(!up.over(584.0f, 188.0f));
    EXPECT(up.over(588.0f, 188.0f));
}

// Diplomacy's boxes: 708 = offsTab 2 item 0 (260..296 x 82..118 inclusive, 800 327..371),
// the stance buttons the frames' boxes, the clip plate dead (Reject: no widget).
GOC_TEST(w51_319_diplomacy_boxes_take_the_records) {
    BookRig r("w51l49d");
    if (!r.load()) { std::printf(kSkip); return; }
    const auto rivals = r.screen->diplomacy.rival_rows();
    EXPECT(!rivals.empty());
    if (rivals.empty()) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.st.dip_gang = static_cast<int>(rivals[0]);
    ui::WidgetList wl;
    r.screen->diplomacy.layout(ps, wl);
    const ui::Widget* col = find_widget(wl, book::kDiploListId);
    EXPECT(col && rect_is(col->rect, 260, 82, 37, 37));
    const ui::Widget* s0 = find_widget(wl, book::kDiploStanceId0);
    const ui::Widget* s1 = find_widget(wl, book::kDiploStanceId0 + 1);
    EXPECT(s0 && rect_is(s0->rect, 56, 202, 32, 28));
    EXPECT(s1 && rect_is(s1->rect, 96, 202, 32, 28));
    const PageSpace hi = ui::page_space(1024, 768);
    EXPECT(hi.hi);
    ui::WidgetList wh;
    r.screen->diplomacy.layout(hi, wh);
    const ui::Widget* ch = find_widget(wh, book::kDiploListId);
    EXPECT(ch && rect_is(ch->rect, 112 + 327, 84 + 102, 45, 45));
    const ui::Widget* h0 = find_widget(wh, book::kDiploStanceId0);
    EXPECT(h0 && rect_is(h0->rect, 112 + 73, 84 + 250, 38, 35));
    // Merge-55 re-pin (lane/w51snitch: the offer is the retail snitch's money clip, no
    // per-rival dip_offer): with the clip up the plate (10) is laid out and inert, Accept is live
    // while its state is not 2, and Reject has no widget (+17761 is 2 from 0x74E8D0 and never
    // written; 0x62A6C0 answers 0 for state 2, so the press falls to the plate).
    r.st.dip_gang = -1;
    r.st.dip_snitch = 0;
    r.st.dip_clip = true;
    r.st.dip_accept = 0;
    ui::WidgetList wo;
    r.screen->diplomacy.layout(ps, wo);
    const ui::Widget* plate = find_widget(wo, 10);
    EXPECT(find_widget(wo, 117) == nullptr);
    EXPECT(plate && !plate->on_click);
    EXPECT(find_widget(wo, book::kDiploAcceptId) != nullptr);
    r.st.dip_snitch = -1;
    r.st.dip_clip = false;
}

// The own mark follows the PENDING row, the rival mark the rival's LIVE row (no lagged copy).
GOC_TEST(w51_322_marks_read_pending_and_live_rows) {
    BookRig r("w51l49e");
    if (!r.load()) { std::printf(kSkip); return; }
    const auto rivals = r.screen->diplomacy.rival_rows();
    EXPECT(!rivals.empty());
    if (rivals.empty()) return;
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const std::size_t g = rivals[0];
    if (hg >= 4 || g >= 4) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.st.dip_gang = static_cast<int>(g);
    auto& me = const_cast<goc::core::GangDef&>(r.world.gangs()[hg]);   // test-only: pending vs live apart
    auto& them = const_cast<goc::core::GangDef&>(r.world.gangs()[g]);
    const auto draw = [&] {
        goc::present::Framebuffer fb = page_fb();
        r.screen->diplomacy.draw(book::BookPaint{fb, ps, r.assets});
        return fb;
    };
    me.stance[g] = 2;
    me.pending_stance[g] = 0;
    them.stance[hg] = 2;
    const auto base = draw();
    // Only the pending row moves: the own mark's band (y 192..215) differs, the rival band does not.
    me.pending_stance[g] = 4;
    const auto pend = draw();
    // (own 0 -> 4 moves x 53 -> 210; the rival mark stays at slot 2, x 132..)
    EXPECT(region_differs(base, pend, 205, 190, 280, 214));
    EXPECT(!region_differs(base, pend, 120, 214, 175, 245));
    // Only the live own row moves: nothing on the page changes.
    me.pending_stance[g] = 0;
    me.stance[g] = 4;
    EXPECT(!region_differs(base, draw(), 40, 185, 280, 250));
    me.stance[g] = 2;
    // The rival's live row moves: the rival band differs at once, the own band does not.
    them.stance[hg] = 4;
    const auto live = draw();
    // (rival 2 -> 4 moves x 132 -> 210 at y 215+; the own mark stays at slot 0, x 53)
    EXPECT(region_differs(base, live, 205, 216, 280, 245));
    EXPECT(!region_differs(base, live, 40, 190, 90, 214));
}
