#include "game/ui/book/graph_surface.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "game/spr_font.h"

namespace goc::game::ui::book {

namespace {

// 0x43FE60's step table (v32 .. v55); the last entry is the 2146483647 it loads.
constexpr int kSteps[25] = {1,     2,     5,      10,     20,      25,      50,     100,    200,
                            500,   1000,  2000,   5000,   10000,   20000,   25000,  50000,  100000,
                            200000, 500000, 1000000, 2000000, 5000000, 10000000, 2146483647};

void put(GraphSurface& s, int x, int y, std::uint8_t c) {
    if (x < 0 || y < 0 || x >= s.w || y >= s.h) return;   // retail does not clip (UB off-surface)
    s.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(s.w) + static_cast<std::size_t>(x)] = c;
}

void column(GraphSurface& s, std::uint8_t c, int x, int y, int t) {
    for (int k = 0; k < t; ++k) put(s, x, y - k, c);
}

// 0x6A3380 -> 0x6A29A0 mode 0: the glyph pixels as index 1, the pen at (x, y), the width by
// 0x6A31E0. Drawn through an RGBA scratch with a non-clear tint, then read back.
void draw_text(GraphSurface& s, const SprFont& f, int x, int y, const std::string& t) {
    const int tw = f.measure_6a31e0(t);
    const int th = f.line_height(1);
    if (tw <= 0 || th <= 0) return;
    present::Framebuffer fb;
    fb.w = tw + 16;
    fb.h = th + 4;
    fb.px.assign(static_cast<std::size_t>(fb.w) * static_cast<std::size_t>(fb.h), assets::Rgba{0, 0, 0, 0});
    f.draw(fb, 0, 0, t, assets::Rgba{255, 255, 255, 255}, 1);
    for (int j = 0; j < fb.h; ++j)
        for (int i = 0; i < fb.w; ++i)
            if (fb.px[static_cast<std::size_t>(j) * static_cast<std::size_t>(fb.w) + static_cast<std::size_t>(i)].a)
                put(s, x + i, y + j, 1);
}

}  // namespace

int graph_scale(const std::vector<std::array<int, 8>>& rows, int count, int ticks, int min_step,
                std::vector<std::array<int, 8>>& norm) {
    int mn = 2146483647, mx = -2146483648;
    for (const auto& r : rows)
        for (int i = 0; i < count; ++i) {
            mn = std::min(mn, r[static_cast<std::size_t>(i)]);
            mx = std::max(mx, r[static_cast<std::size_t>(i)]);
        }
    if (count <= 0) mn = mx = 0;
    if (mn > 0) mn = 0;   // L121: the baseline is 0
    long long range = static_cast<long long>(mx) - mn;
    if (range == 0) range = 1;
    int per = static_cast<int>(range / ticks);
    if (range % ticks) ++per;   // ceil(range / 21)
    int k = 0;
    if (min_step > 1)
        do ++k; while (kSteps[k] < min_step && k < 24);
    while (kSteps[k] < per && k < 24) ++k;
    const int step = kSteps[k];
    norm.assign(rows.size(), std::array<int, 8>{});
    for (std::size_t r = 0; r < rows.size(); ++r)
        for (int i = 0; i < count; ++i)
            norm[r][static_cast<std::size_t>(i)] = static_cast<int>(
                (static_cast<long long>(rows[r][static_cast<std::size_t>(i)]) << 7) / step);
    return step;
}

void graph_segment(GraphSurface& s, std::uint8_t c, int x0, int y0, int x1, int y1, int t) {
    int dx = x1 - x0, dy = y1 - y0;
    if (dx == 0) {   // vertical, only downward, one pixel wide
        for (int y = y0; y < y1; ++y) put(s, x0, y, c);
        return;
    }
    if (dy == 0) {   // the last arm: horizontal, left to right, [x0, x1)
        for (int x = x0; x < x1; ++x) column(s, c, x, y0, t);
        return;
    }
    if (dx < 0) {   // normalise left to right
        std::swap(x0, x1);
        std::swap(y0, y1);
        dx = -dx;
        dy = y1 - y0;
    }
    const int sg = dy > 0 ? 1 : -1;
    const int ady = std::abs(dy);
    int err = 0, x = x0, y = y0;
    if (ady <= dx) {
        for (int n = 0; n < dx; ++n) {
            column(s, c, x, y, t);
            ++x;
            err += ady;
            if (dx <= err) {
                err -= dx;
                y += sg;
            }
        }
    } else {
        for (int yy = y0; yy != y1; yy += sg) {
            column(s, c, x, y, t);
            y += sg;
            err += dx;
            if (err >= ady) {
                ++x;
                err -= ady;
            }
        }
        column(s, c, x, y, t);
    }
}

GraphSurface render_graph_surface(const GraphInput& in) {
    GraphSurface s;
    s.w = in.W;
    s.h = in.H;
    s.px.assign(static_cast<std::size_t>(s.w) * static_cast<std::size_t>(s.h), 0);
    if (!in.font) return s;
    const SprFont& f = *in.font;
    const int fh = f.line_height(1);
    const int v5 = s.h - fh;
    s.x0 = f.measure_6a31e0("9999") + fh + 4;
    s.pw = s.w - s.x0 - 1;
    s.ph = v5 - (2 * fh + 4) - 1;
    s.tick = s.ph / 21;
    s.col = s.pw >> 3;
    s.bw = (s.pw >> 5) - 1;
    const int count = std::clamp(in.count, 0, 8);
    // The scale: All Data over rows 0..3, Your Data over row 4.
    std::vector<std::array<int, 8>> src;
    if (in.all) src.assign(in.rows.begin(), in.rows.begin() + 4);
    else src.push_back(in.rows[4]);
    std::vector<std::array<int, 8>> norm;
    s.step = graph_scale(src, count, 21, in.series == 6 ? 5 : 0, norm);
    const int cap = (in.series == 0 || in.series == 4) ? 100 : 99999999;
    // The caption "Week" at a character-count offset, then the eight week labels.
    draw_text(s, f, s.x0 + 1 + ((s.pw - 4) >> 1), s.h - 2 * fh - 1, "Week");
    for (int k = 0; k < 8; ++k) {
        char b[16];
        std::snprintf(b, sizeof b, "%i", in.week >= 9 ? k + in.week - 7 : k + 1);
        const int w = f.measure_6a31e0(b);
        const int dx = in.bars ? (s.col - w) >> 1 : -1 - (w >> 1);
        draw_text(s, f, s.x0 + 1 + k * s.col + dx, s.ph + 3, b);
        s.week_labels.push_back(b);
    }
    // The y labels (21 candidate ticks) and a tick mark per drawn label.
    int drawn = 0;
    for (int j = 0; j < 21; ++j) {
        char b[32];
        const long long v = static_cast<long long>(s.step) * j;
        if (s.step >= 1000) {
            if (s.step >= 100000) {
                std::snprintf(b, sizeof b, "%lld.%lldM", v / 1000000, (v % 1000000) / 100000);
            } else {
                std::snprintf(b, sizeof b, "%iK", j * (s.step / 1000));
            }
        } else {
            if (cap < v) continue;
            std::snprintf(b, sizeof b, "%lld", v);
        }
        const int w = f.measure_6a31e0(b);
        draw_text(s, f, s.x0 - w - 2, s.ph - j * s.tick - (fh >> 1) + 1, b);
        s.y_labels.push_back(b);
        ++drawn;
    }
    // The rotated y-title: a temporary surface of width(text) x fh copied 90 degrees CCW.
    static const char* kTitle[7] = {"Power (%)", "Assets ($)", "Territory (Blocks)", "Manpower",
                                    "Loyalty (%)", "Crimes", "Suspicion"};
    {
        const std::string t = kTitle[std::clamp(in.series, 0, 6)];
        const int tw = f.measure_6a31e0(t);
        GraphSurface tmp;
        tmp.w = tw;
        tmp.h = fh;
        tmp.px.assign(static_cast<std::size_t>(tw) * static_cast<std::size_t>(fh), 0);
        draw_text(tmp, f, 0, 0, t);
        const int oy = (s.ph - tw) >> 1;
        for (int i = 0; i < fh; ++i)
            for (int j = 0; j < tw; ++j)
                if (tmp.px[static_cast<std::size_t>(i) * static_cast<std::size_t>(tw) +
                           static_cast<std::size_t>(tw - 1 - j)])
                    put(s, i, oy + j, 1);
    }
    for (int m = 0; m < drawn; ++m)
        graph_segment(s, 1, s.x0 - 2, s.ph + 1 - m * s.tick, s.x0, s.ph + 1 - m * s.tick, 1);
    // The axes and the x ticks.
    if (in.bars) {
        for (int k = 1; k <= 7; ++k)
            graph_segment(s, 1, s.x0 + k * s.col, s.ph + 1, s.x0 + k * s.col, s.ph + 4, 1);
    } else {
        for (int k = 0; k < 8; ++k)
            graph_segment(s, 1, s.x0 + k * s.col, s.ph + 1, s.x0 + k * s.col, s.ph + 3, 1);
    }
    graph_segment(s, 1, s.x0, s.ph + 1, s.w, s.ph + 1, 1);
    graph_segment(s, 1, s.x0, 0, s.x0, s.ph + 1, 1);
    // The series. norm rows are in input order; the human's row is the last row of `src`
    // when Your Data.
    const auto height = [&](int n) { return (n * s.tick) >> 7; };
    if (in.bars) {
        for (int i = 0; i < count; ++i) {
            const int x = s.x0 + 1 + i * s.col;
            if (in.all) {
                for (int k = 0; k < 4; ++k) {
                    const int h = height(norm[static_cast<std::size_t>(k)][static_cast<std::size_t>(i)]);
                    if (h <= 0) continue;
                    for (int xx = x + k * s.bw; xx < x + k * s.bw + s.bw; ++xx)
                        for (int y = s.ph + 1 - h; y <= s.ph; ++y)
                            put(s, xx, y, in.colour[static_cast<std::size_t>(k)]);
                }
            } else {
                const int h = height(norm[0][static_cast<std::size_t>(i)]);
                if (h > 0)
                    for (int xx = x; xx < x + 4 * s.bw; ++xx)
                        for (int y = s.ph + 1 - h; y <= s.ph; ++y) put(s, xx, y, in.colour[4]);
            }
        }
    } else {
        const int nrows = in.all ? 4 : 1;
        for (int i = 0; i + 1 < count; ++i)
            for (int k = 0; k < nrows; ++k) {
                const auto& r = norm[static_cast<std::size_t>(k)];
                graph_segment(s, in.all ? in.colour[static_cast<std::size_t>(k)] : in.colour[4],
                              s.x0 + 1 + i * s.col, s.ph + 1 - height(r[static_cast<std::size_t>(i)]),
                              s.x0 + 1 + (i + 1) * s.col,
                              s.ph + 1 - height(r[static_cast<std::size_t>(i) + 1]), 3);
            }
    }
    return s;
}

}  // namespace goc::game::ui::book
