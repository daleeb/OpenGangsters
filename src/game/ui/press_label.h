// The book map's press label, ONE renderer for the City Plan child's
// block label (0x4EC3D0) and the Rooftop child's name chip (0x754570).
//
// Retail builds a w x h surface (0x5CE720), fills it 253 (0x738650), rules it 213 with a
// 2-px border (0x7386D0, thickness 2), draws the text in TextFont at (3, 3) in colour 134
// (0x6A29A0), then every draw is the plain opaque BltFast 0x5CF7C0 of that surface, cut
// PER PIXEL at the client rect (no colour key). Plate, rule and text are one
// rectangle: there is no "text only when the label is whole" rule.
#pragma once

#include <string>

#include "assets/pal/palette.h"
#include "present/views/iso_view.h"

namespace goc::game {
class SprFont;
}

namespace goc::game::ui {

// w = text width + 6, h = line height + 6 (0x4EC3D0; TextFont, scale 1).
int press_label_w(const SprFont* font, const std::string& text);
int press_label_h(const SprFont* font);

// Draw the label with its top-left at (x, y) in `out`, cut to the clip rect
// (cx, cy, cw, ch) and to the framebuffer.
void draw_press_label(present::Framebuffer& out, const SprFont* font, const std::string& text,
                      int x, int y, int w, int h, int cx, int cy, int cw, int ch,
                      const assets::Palette& pal);

}  // namespace goc::game::ui
