// (LAY-2) / 309 / 310 / 313 / 311: retail's button-record hit on the active rung.
//
// A button record is tested by 0x4032B0 -> 0x62A6C0 -> 0x408FC6 -> 0x6A1420 (ui_book-13 S2):
//  - the frame is the record's byte 5 (fr0, the normal face) WHATEVER the state is (@0x62A6FC);
//  - the point must lie in the half-open box (record + origin + the frame's hotspot, w x h)
//    (0x6A1420) AND on a set bit of the frame's 1-bit mask (bit = palette index != 0, the
//    recode's Rgba.a != 0, 0x6A10D0).
// The draw (0x629870 -> 0x6A0820) puts the same frame at the same place, so the box and the art
// share record + hotspot. Without the install's art the 640 design rect goes through the page
// space as before (asset-less tests behave as they did).
#pragma once

#include <cmath>
#include <cstddef>
#include <functional>
#include <optional>

#include "assets/spr/spr.h"
#include "game/ui/book/book_page.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/strip_hit.h"

namespace goc::game::ui::book {

struct PieceHit {
    WidgetRect rect;                          // window px
    const assets::Sprite* face = nullptr;     // the fr0 frame (null = no art: fallback rect)
    int cx0 = 0, cy0 = 0;                     // canvas origin of the face (record + hotspot)
    int ox = 0, oy = 0;
    float s = 1.0f;

    // 0x6A1420's mask test for a window point (list-origin 0).
    bool opaque(int wx, int wy) const {
        if (!face) return true;
        const int gx = static_cast<int>(std::floor((static_cast<float>(wx - ox)) / s)) - cx0;
        const int gy = static_cast<int>(std::floor((static_cast<float>(wy - oy)) / s)) - cy0;
        if (gx < 0 || gy < 0 || gx >= face->w || gy >= face->h) return false;
        return face->pixels[static_cast<std::size_t>(gy) * static_cast<std::size_t>(face->w) +
                            static_cast<std::size_t>(gx)]
                   .a != 0;
    }
    // The Widget::mask for this record (empty without art).
    std::function<bool(int, int)> mask() const {
        if (!face) return {};
        const PieceHit self = *this;
        return [self](int x, int y) { return self.opaque(x, y); };
    }
    // Lay the record out: the rect plus its sprite mask.
    Widget& add(WidgetList& wl, int id, std::function<void()> act = {}) const {
        Widget& w = wl.add(id, rect, std::move(act));
        w.mask = mask();
        return w;
    }
    bool over(float px, float py) const {
        return point_in_rect(px, py, rect.x, rect.y, rect.w, rect.h) &&
               opaque(static_cast<int>(px), static_cast<int>(py));
    }
};

// `bank` is already rung-resolved (book_bank). `fb6` = the 640 design rect used without art.
inline PieceHit piece_hit(const PageSpace& ps, const std::optional<assets::SpriteBank>& bank,
                          const B& rec, std::size_t fr0, const PageRect& fb6) {
    PieceHit h;
    h.ox = ps.ox;
    h.oy = ps.oy;
    h.s = ps.s;
    if (!bank || fr0 >= bank->size() || (*bank)[fr0].w <= 0) {
        h.rect = page_widget(ps, fb6);
        return h;
    }
    const assets::Sprite& sp = (*bank)[fr0];
    h.face = &sp;
    h.cx0 = (ps.hi ? rec.x8 : rec.x6) + sp.hotspot_x;
    h.cy0 = (ps.hi ? rec.y8 : rec.y6) + sp.hotspot_y;
    const auto wx = [&](int c) { return ps.ox + static_cast<int>(static_cast<float>(c) * ps.s); };
    const auto wy = [&](int c) { return ps.oy + static_cast<int>(static_cast<float>(c) * ps.s); };
    h.rect = {wx(h.cx0), wy(h.cy0), wx(h.cx0 + sp.w) - wx(h.cx0), wy(h.cy0 + sp.h) - wy(h.cy0)};
    return h;
}

// (LAY-3): an action button on the LieutenantsLeft bank (or AccountantLeft for the evade
// button), its fr0 face at record + hotspot. Without art the 640 faces: fr6 28x25, the rest 26x25.
inline PieceHit ll_btn(const AppAssets& a, const PageSpace& ps, const B& rec, std::size_t fr0,
                       bool al = false) {
    return piece_hit(ps, book_bank(a, ps.hi, al ? a.mg_al : a.mg_ll), rec, fr0,
                     PageRect{rec.x6, rec.y6, fr0 == 6 ? 28 : 26, 25});
}

// (LAY-4): the ORDERS / REPORTS toggle records (LL fr38 / fr35; identical in the gang,
// accountant and lawyer tables). REPORTS is tested first on every page (0x58F810 L103 before
// L106; 0x591250 L21 / L24; 0x591450 L21 / L24).
inline PieceHit tog_piece(const AppAssets& a, const PageSpace& ps, bool reports) {
    const auto& ll = book_bank(a, ps.hi, a.mg_ll);
    return reports ? piece_hit(ps, ll, kBTogReports, 35, kTogReportsHit)
                   : piece_hit(ps, ll, kBTogOrders, 38, kTogOrdersHit);
}

// (LAY-1): the roster strip, gang +1632 (0x62A940 / 0x62ACA0, S3): plate fr30, item size
// fr63, n = 8 whether or not a lieutenant holds the slot. Without the install's art the old 640
// design rect for the existing rows only (asset-less tests behave as before).
struct RosterHit {
    StripHit s;
    const PageSpace& ps;
    bool art;
    RosterHit(const AppAssets& a, const PageSpace& p)
        : s(p, book_bank(a, p.hi, a.mg_ll), kBRosterBase, 30, 63), ps(p),
          art(s.plate != nullptr && s.lit != nullptr) {}
    WidgetRect tab(std::size_t i) const {
        return art ? s.item(roster_item_berth(i))
                   : page_widget(ps, 16, 47 + 52 * static_cast<int>(i), 33, 52);
    }
    WidgetRect plate() const {
        if (!art) return {};
        const int cx = s.rx + s.plate->hotspot_x, cy = s.ry + s.plate->hotspot_y;
        return {s.wx(cx), s.wy(cy), s.wx(cx + s.plate->w) - s.wx(cx),
                s.wy(cy + s.plate->h) - s.wy(cy)};
    }
    // 0x62A940: the first tab the point is over (-1 = none; -2 = on the plate only).
    int over(float px, float py, std::size_t n_art = 8) const {
        for (std::size_t i = 0; i < n_art; ++i) {
            const WidgetRect r = tab(i);
            if (point_in_rect(px, py, r.x, r.y, r.w, r.h)) return static_cast<int>(i);
        }
        return art && s.on_plate(px, py) ? -2 : -1;
    }
};

// (LAY-7): the bookmark strip, gang +2088 (offsTab 7, bank SP_Resources): plate fr0, item
// size fr1; inclusive item boxes clipped to the plate.
inline StripHit bookmark_strip(const AppAssets& a, const PageSpace& ps) {
    return StripHit{ps, book_bank(a, ps.hi, a.mg_spres), kBBmBase, 0, 1};
}

// / (L49; the same 0x62A6C0 -> 0x6A1420 test as PieceHit above, merged at
// int/55 under its own name): the box + mask as a value, with a window-space fallback rect.
struct PieceBox {
    WidgetRect rect;
    std::function<bool(int, int)> mask;   // window px relative to the list origin
    bool over(float px, float py) const {
        if (!point_in_rect(px, py, rect.x, rect.y, rect.w, rect.h)) return false;
        return !mask || mask(static_cast<int>(px), static_cast<int>(py));
    }
};

// 0x6A1420 in rung canvas px: the half-open box at (rx + hotX, ry + hotY, w, h) then the 1-bit mask.
inline bool sprite_mask_hit(const assets::Sprite& f, int rx, int ry, int cx, int cy) {
    const int gx = cx - (rx + f.hotspot_x);
    const int gy = cy - (ry + f.hotspot_y);
    if (gx < 0 || gy < 0 || gx >= f.w || gy >= f.h) return false;
    return f.pixels[static_cast<std::size_t>(gy) * static_cast<std::size_t>(f.w) +
                    static_cast<std::size_t>(gx)].a != 0;
}

// `bank` = the page's bank ALREADY resolved to the active rung (book_bank).
inline PieceBox piece_box(const PageSpace& ps, const std::optional<assets::SpriteBank>& bank,
                          const B& rec, std::size_t fr0, WidgetRect fallback) {
    if (!bank || fr0 >= bank->size() || (*bank)[fr0].w <= 0) return {fallback, {}};
    const assets::Sprite* sp = &(*bank)[fr0];
    const int rx = ps.hi ? rec.x8 : rec.x6, ry = ps.hi ? rec.y8 : rec.y6;
    const auto wx = [&](int cx) { return ps.ox + static_cast<int>(static_cast<float>(cx) * ps.s); };
    const auto wy = [&](int cy) { return ps.oy + static_cast<int>(static_cast<float>(cy) * ps.s); };
    const int x0 = rx + sp->hotspot_x, y0 = ry + sp->hotspot_y;
    PieceBox b;
    b.rect = {wx(x0), wy(y0), wx(x0 + sp->w) - wx(x0), wy(y0 + sp->h) - wy(y0)};
    const float ox = static_cast<float>(ps.ox), oy = static_cast<float>(ps.oy), s = ps.s;
    b.mask = [sp, rx, ry, ox, oy, s](int x, int y) {
        const int cx = static_cast<int>(std::floor((static_cast<float>(x) - ox) / s));
        const int cy = static_cast<int>(std::floor((static_cast<float>(y) - oy) / s));
        return sprite_mask_hit(*sp, rx, ry, cx, cy);
    };
    return b;
}

// Add `box` as a widget (rect + mask).
inline Widget& add_piece(WidgetList& wl, int id, const PieceBox& box,
                         std::function<void()> on_click = {}) {
    Widget& w = wl.add(id, box.rect, std::move(on_click));
    w.mask = box.mask;
    return w;
}

}  // namespace goc::game::ui::book
