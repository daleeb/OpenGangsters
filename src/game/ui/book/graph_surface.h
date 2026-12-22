// The Graphs page's plot surface, a port of 0x43E730 (the 8-bit off-screen surface,
// record +58 of table book+5132: 480x266 at 640, 600x329 at 800), its step-table scale
// 0x43FE60 / 0x440180 and the segment drawer 0x441110. Index 0 is transparent; the axes and
// text are index 1, the series the gang colour LUT byte_7AF9FC {188, 8, 227, 209}.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace goc::game {
class SprFont;
}

namespace goc::game::ui::book {

struct GraphInput {
    int series = 0;     // book+16656: 0 Power .. 6 Suspicion
    bool bars = false;  // book+15484
    bool all = true;    // book+15486 (All Data); false = Your Data (row 4)
    int week = 1;       // city+0x2594
    int count = 0;      // book+15532: the samples (<= 8), oldest first
    // book+15536 + 160 * series: rows 0..3 = the four gang slots, row 4 = the human's.
    std::array<std::array<int, 8>, 5> rows{};
    // The palette index of each slot (byte_7AF9FC[colour row]; 0 = no command) and the human's.
    std::array<std::uint8_t, 5> colour{};
    int W = 480, H = 266;
    const SprFont* font = nullptr;   // Graphics\TooltipFont.spr
};

struct GraphSurface {
    int w = 0, h = 0;
    std::vector<std::uint8_t> px;   // w * h palette indices, 0 = clear
    int x0 = 0, pw = 0, ph = 0, tick = 0, col = 0, bw = 0, step = 1;
    std::vector<std::string> y_labels;      // the drawn labels, bottom first
    std::vector<std::string> week_labels;   // the eight week captions
};

// 0x43FE60 / 0x440180: the step and the normalised rows `(v << 7) / step`.
// `rows` rows of `count` samples; min_step > 1 starts the table at its first entry >= min_step.
int graph_scale(const std::vector<std::array<int, 8>>& rows, int count, int ticks, int min_step,
                std::vector<std::array<int, 8>>& norm);

// 0x441110: a half-open segment of `thickness`, each plotted pixel extended upward.
void graph_segment(GraphSurface& s, std::uint8_t colour, int x0, int y0, int x1, int y1,
                   int thickness);

GraphSurface render_graph_surface(const GraphInput& in);

}  // namespace goc::game::ui::book
