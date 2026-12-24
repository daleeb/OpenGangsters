#pragma once
// Lane MAN1: the menu's transient status plate (menu_screen.cpp's
// DL1 plate: the framed red plate on the 640-design canvas at y 406, one or
// two '\n'-separated lines of at most 52 characters) drawn over a session
// frame (street or book), for the F9 manual's failure banner. Same canvas
// mapping (canvas_space), the same rects and colours as the menu's.
#include <string>

#include "present/views/iso_view.h"

namespace goc::game {
class SprFont;
}

namespace goc::game::ui {

// The plate shows 52 characters to a line. A longer text without a line break of its own gets one,
// at a word (the multiplayer messages, which carry players' names).
std::string plate_lines(std::string text);

void draw_status_plate(present::Framebuffer& fb, const SprFont& font, const std::string& text);

}  // namespace goc::game::ui
