#include "game/ui/tip_surface.h"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "game/spr_font.h"

namespace goc::game::ui {

// The retail measure, 0x42B0B0 over 0x6A36C0. Segments are split on '\n'
// keeping empties, the one after a trailing newline included (L114: the line after the last
// newline always counts); a word breaks the line at `width > w` (L54), but the last word before
// a newline wraps at `width >= w` (L84); a word wider than an empty line gives the 9999 height.
// `w` starts at 44 (or the text's width less 10 when 0x6A3C10 counts no space) and grows by 10
// before each measure until the height is at most two lines.
TipLayout tip_measure(const SprFont& f, const std::string& text) {
    TipLayout r;
    if (text.empty()) return r;
    std::vector<std::vector<std::string>> paras;   // one entry per '\n'-split segment
    bool has_space = false;
    {
        std::size_t at = 0;
        for (;;) {
            const std::size_t nl = text.find('\n', at);
            const std::string seg = text.substr(at, nl == std::string::npos ? nl : nl - at);
            std::istringstream is(seg);
            std::vector<std::string> words;
            for (std::string w; is >> w;) words.push_back(w);
            paras.push_back(std::move(words));
            if (seg.find(' ') != std::string::npos) has_space = true;
            if (nl == std::string::npos) break;
            at = nl + 1;
        }
    }
    const auto wrap = [&](int width, std::vector<std::string>& lines) {
        lines.clear();
        for (std::size_t p = 0; p < paras.size(); ++p) {
            const bool nl_end = p + 1 < paras.size();   // this segment ends in a newline
            std::string cur;
            for (std::size_t i = 0; i < paras[p].size(); ++i) {
                const std::string& w = paras[p][i];
                const bool last = i + 1 == paras[p].size();
                const std::string t = cur.empty() ? w : cur + " " + w;
                const int tw = f.text_width(t);
                const bool fits = (last && nl_end) ? tw < width : tw <= width;
                if (fits) {
                    cur = t;
                } else if (cur.empty()) {
                    return false;   // 0x6A36C0: two wraps in a row, height 9999
                } else {
                    lines.push_back(cur);
                    cur = w;
                    if (f.text_width(cur) >= width && last && nl_end) return false;
                    if (f.text_width(cur) > width) return false;
                }
            }
            lines.push_back(cur);   // an empty segment is an empty line
        }
        return true;
    };
    int w = has_space ? 44 : f.text_width(text) - 10;
    for (;;) {
        w += 10;
        if (wrap(w, r.lines) && r.lines.size() <= 2) break;
        if (w >= 640) {   // guard: retail has none (an unbounded surface)
            wrap(w, r.lines);
            break;
        }
    }
    r.w = w;
    return r;
}

void draw_tip_surface(present::Framebuffer& out, const SprFont& f,
                      const assets::Palette& pal, int x, int y,
                      const std::string& text, float s) {
    const TipLayout lay = tip_measure(f, text);
    if (lay.lines.empty()) return;
    const int ww = lay.w;
    const std::vector<std::string>& lines = lay.lines;
    const int lh = f.line_height();
    const int w = static_cast<int>(static_cast<float>(ww + 4) * s);
    const int h = static_cast<int>(static_cast<float>(lh * static_cast<int>(lines.size()) + 4) * s);
    x = std::clamp(x, 0, std::max(0, out.w - w));
    y = std::clamp(y, 0, std::max(0, out.h - h));
    const auto put = [&](int px, int py, std::uint8_t c) {
        if (px >= 0 && py >= 0 && px < out.w && py < out.h)
            out.px[static_cast<std::size_t>(py) * out.w + px] = pal[c];
    };
    for (int r = 0; r < h; ++r)
        for (int c = 0; c < w; ++c) {
            std::uint8_t ink = 247;
            if (r == 0) ink = 251;
            else if (r == h - 1) ink = 213;
            else if (c == 0) ink = 213;
            else if (c == w - 1) ink = 251;
            put(x + c, y + r, ink);
        }
    const int pad = static_cast<int>(2.0f * s);
    for (std::size_t i = 0; i < lines.size(); ++i)
        f.draw(out, x + pad,
               y + pad + static_cast<int>(static_cast<float>(lh * static_cast<int>(i)) * s),
               lines[i], pal[9], s);
}

}  // namespace goc::game::ui
