// The Tooltip surface, shared by the book and the street reader.
// (Moved from ui/book/book_paint.h; the book's namespace still finds it.)
#pragma once

#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "present/views/iso_view.h"

namespace goc::game {
class SprFont;
}

namespace goc::game::ui {

// The measured chip (width and the lines drawn, an empty last line included).
struct TipLayout {
    int w = 0;
    std::vector<std::string> lines;
};
TipLayout tip_measure(const SprFont& f, const std::string& text);

// Draws a hint chip: the text word-wrapped to two lines at the least width
// (tip_measure: 0x42B0B0 over 0x6A36C0); the surface is that + 4 wide and the lines + 4
// tall; fill pal 247, top row 251, bottom row 213, left column 213, right
// column 251; the text at (2, 2) in pal 9. Clamped to the frame like
// Tooltip_Update 0x42B600. Empty text draws nothing.
void draw_tip_surface(present::Framebuffer& out, const SprFont& f,
                      const assets::Palette& pal, int x, int y,
                      const std::string& text, float s);

}  // namespace goc::game::ui
