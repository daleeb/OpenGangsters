#include "game/ui/press_label.h"

#include <algorithm>

#include "game/spr_font.h"
#include "game/ui/hud_style.h"

namespace goc::game::ui {

int press_label_w(const SprFont* font, const std::string& text) {
    return (font ? font->text_width(text) : static_cast<int>(text.size()) * 6) + 6;
}

int press_label_h(const SprFont* font) { return (font ? font->line_height() : 8) + 6; }

void draw_press_label(present::Framebuffer& out, const SprFont* font, const std::string& text,
                      int x, int y, int w, int h, int cx, int cy, int cw, int ch,
                      const assets::Palette& pal) {
    if (w <= 0 || h <= 0) return;
    // The label's own surface: fill 253, 2-px rule 213 (0x7386D0: top 2 rows, bottom 2 rows,
    // left / right 2 columns), the text at (3, 3) in 134.
    present::Framebuffer sf;
    sf.w = w;
    sf.h = h;
    sf.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), pal[253]);
    const assets::Rgba rule = pal[213];
    for (int yy = 0; yy < h; ++yy)
        for (int xx = 0; xx < w; ++xx)
            if (yy < 2 || yy >= h - 2 || xx < 2 || xx >= w - 2)
                sf.px[static_cast<std::size_t>(yy) * static_cast<std::size_t>(w) +
                      static_cast<std::size_t>(xx)] = rule;
    hud_text(sf, font, 3, 3, 1, pal[134], text);
    // 0x5CF7C0: the opaque blit, trimmed per pixel to the clip rect.
    const int x0 = std::max({x, cx, 0}), y0 = std::max({y, cy, 0});
    const int x1 = std::min({x + w, cx + cw, out.w}), y1 = std::min({y + h, cy + ch, out.h});
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx)
            out.px[static_cast<std::size_t>(yy) * static_cast<std::size_t>(out.w) +
                   static_cast<std::size_t>(xx)] =
                sf.px[static_cast<std::size_t>(yy - y) * static_cast<std::size_t>(w) +
                      static_cast<std::size_t>(xx - x)];
}

}  // namespace goc::game::ui
