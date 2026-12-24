#include "game/ui/status_plate.h"

#include <algorithm>

#include "game/pixel_font.h"
#include "game/spr_font.h"
#include "game/ui/page_space.h"

namespace goc::game::ui {

using goc::assets::Rgba;

std::string plate_lines(std::string text) {
    constexpr std::size_t kLine = 52;
    if (text.size() <= kLine || text.find('\n') != std::string::npos) return text;
    const std::size_t at = text.rfind(' ', kLine);
    if (at != std::string::npos && at > 0) text[at] = '\n';
    return text;
}

// The menu plate's arithmetic (menu_screen.cpp, MenuScreen::draw's status
// block), on this frame's canvas.
void draw_status_plate(present::Framebuffer& fb, const SprFont& font, const std::string& text) {
    if (text.empty()) return;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const float ts = ps.s;
    const std::size_t nl = text.find('\n');
    std::string t = text.substr(0, nl);
    std::string t2 = nl == std::string::npos ? std::string() : text.substr(nl + 1);
    if (t.size() > 52) t = t.substr(0, 49) + "...";
    if (t2.size() > 52) t2 = t2.substr(0, 49) + "...";
    const int extra = t2.empty() ? 0 : font.line_height(ts) + ps.W(2);
    fill_rect_alpha(fb, ps.X(120), ps.Y(406) - extra, ps.W(400), ps.W(26) + extra,
                    Rgba{28, 18, 8, 255}, 210);
    outline_rect(fb, ps.X(120), ps.Y(406) - extra, ps.W(400), ps.W(26) + extra,
                 std::max(1, ps.W(2)), Rgba{190, 60, 50, 255});
    font.draw_centred(fb, ps.X(320), ps.Y(412) - extra, t, Rgba{235, 120, 100, 255}, ts);
    if (!t2.empty())
        font.draw_centred(fb, ps.X(320), ps.Y(412) - extra + font.line_height(ts) + ps.W(2), t2,
                          Rgba{235, 120, 100, 255}, ts);
}

}  // namespace goc::game::ui
