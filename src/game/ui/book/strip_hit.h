// GL1 (1:1 ruling, 2026-12-01): retail's strip hit test on the active rung.
//
// The book's item strips (records with an offsTab table: the orders verb
// strip, the HOODS / PERSONNEL strip, the lawyer's crime-type strip, the
// category column) are hit-tested by 0x62A940 (and its per-item-state twin
// 0x62ACA0, reached through 0x40569B), in canvas pixels of the active rung
// (line numbers: pseudocode):
//  1. 0x408FC6 -> 0x6A1420: the base plate frame (rec
//     byte 6) at the record + the frame's hotspot, through the frame's 1-bit
//     mask (header +20). Off the plate's opaque pixels the strip answers 0 and
//     the click falls through (to the map, under the orders strip).
//  2.: item size = the frState1 frame (rec byte 7) of the strip's
//     bank, 0x6A08C0 / 0x6A08D0 (frame header words 0 / 2), the SAME size for
//     every item.
//  3. (x L55 / L58, y L61 / L64): item i is hit when
//     x + xoffs[i] <= mx <= x + xoffs[i] + w and
//     y + yoffs[i] <= my <= y + yoffs[i] + h (both edges counted; the first
//     item that matches wins - the widget list's add order); no item hit on the
//     plate answers 10 (L71; the click is swallowed).
//  4. (case 3): the caption anchor x + w + xoffs[i] + 5, y + yoffs[i].
// 0x62ACA0 is the same walk; an item in state 2 answers 11 (a dead hit).
// The item widget is (1)+(3): the inclusive item box clipped to the plate's
// extents (the plate is opaque under every item box - pinned by
// tests/test_lane_gl1.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

#include "assets/spr/spr.h"
#include "game/ui/book_layout.h"
#include "game/ui/page_space.h"
#include "game/ui/widget.h"

namespace goc::game::ui::book {

struct StripHit {
    const PageSpace& ps;
    const assets::Sprite* plate = nullptr;   // rec byte 6 on this rung
    const assets::Sprite* lit = nullptr;     // rec byte 7 (frState1) on this rung
    int rx = 0, ry = 0;                      // the record, rung canvas px

    // `bank` = the strip's bank ALREADY resolved to the active rung
    // (book_bank / BookPaint::bk).
    StripHit(const PageSpace& p, const std::optional<assets::SpriteBank>& bank,
             const B& rec, std::size_t base_fr, std::size_t lit_fr)
        : ps(p), rx(p.hi ? rec.x8 : rec.x6), ry(p.hi ? rec.y8 : rec.y6) {
        if (bank && base_fr < bank->size() && (*bank)[base_fr].w > 0)
            plate = &(*bank)[base_fr];
        if (bank && lit_fr < bank->size() && (*bank)[lit_fr].w > 0)
            lit = &(*bank)[lit_fr];
    }

    // Rung canvas px -> window px (the PageSpace::BX / BY map).
    int wx(int cx) const { return ps.ox + static_cast<int>(static_cast<float>(cx) * ps.s); }
    int wy(int cy) const { return ps.oy + static_cast<int>(static_cast<float>(cy) * ps.s); }
    int sx(const B& slot) const { return ps.hi ? slot.x8 : slot.x6; }
    int sy(const B& slot) const { return ps.hi ? slot.y8 : slot.y6; }

    // (1) 0x6A1420: the window point on one of the plate's opaque pixels.
    bool on_plate(float px, float py) const {
        if (!plate) return false;
        const int cx = static_cast<int>(std::floor((px - static_cast<float>(ps.ox)) / ps.s));
        const int cy = static_cast<int>(std::floor((py - static_cast<float>(ps.oy)) / ps.s));
        const int gx = cx - (rx + plate->hotspot_x);
        const int gy = cy - (ry + plate->hotspot_y);
        if (gx < 0 || gy < 0 || gx >= plate->w || gy >= plate->h) return false;
        return plate->pixels[static_cast<std::size_t>(gy) * static_cast<std::size_t>(plate->w) +
                             static_cast<std::size_t>(gx)]
                   .a != 0;
    }
    // (2)+(3): item `slot`'s hit box, window px. Without the art (no install)
    // the old 34-px design box.
    WidgetRect item(const B& slot) const {
        if (!plate || !lit) return {ps.BX(slot), ps.BY(slot), ps.W(34), ps.W(34)};
        const int px0 = rx + plate->hotspot_x, py0 = ry + plate->hotspot_y;
        const int x0 = std::max(sx(slot), px0);
        const int y0 = std::max(sy(slot), py0);
        const int x1 = std::min(sx(slot) + lit->w, px0 + plate->w - 1);   // inclusive
        const int y1 = std::min(sy(slot) + lit->h, py0 + plate->h - 1);
        if (x1 < x0 || y1 < y0) return {wx(sx(slot)), wy(sy(slot)), 0, 0};
        return {wx(x0), wy(y0), wx(x1 + 1) - wx(x0), wy(y1 + 1) - wy(y0)};
    }
    bool over_item(const B& slot, float px, float py) const {
        const WidgetRect r = item(slot);
        return point_in_rect(px, py, r.x, r.y, r.w, r.h);
    }
    // (4) case 3: the caption anchor, window px.
    int tip_x(const B& slot) const {
        return wx(sx(slot) + (lit ? lit->w : (ps.hi ? 44 : 36)) + 5);
    }
    int tip_y(const B& slot) const { return wy(sy(slot)); }
};

}  // namespace goc::game::ui::book
