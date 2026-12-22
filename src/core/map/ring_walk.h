// 0x60AD60's ring walk over fine cells (shared by the AI's tour fill and the Kill's bar
// search, 0x60B950).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace goc::core {

// 0x60AD60's ring walk over fine cells from (cx, cy): the centre, then per ring v
// the 4 axis points, the 8 * (v - 1) edge points and the 4 corners (the order of
// group_time's tour_step and 0x4D8950). Stops at the first `hit`; false once the
// rings have left the map on all four sides.
template <typename Hit>
bool ring_walk(int cx, int cy, int W, int H, Hit&& hit) {
    if (hit(cx, cy)) return true;
    for (int v = 1;; ++v) {
        if (cx - v < 0 && cx + v >= W && cy + v >= H && cy - v < 0) return false;
        if (hit(cx, cy + v) || hit(cx, cy - v) || hit(cx + v, cy) || hit(cx - v, cy)) return true;
        for (int t = 1; t < v; ++t)
            if (hit(cx + t, cy + v) || hit(cx + t, cy - v) || hit(cx - t, cy + v) ||
                hit(cx - t, cy - v) || hit(cx + v, cy + t) || hit(cx + v, cy - t) ||
                hit(cx - v, cy + t) || hit(cx - v, cy - t))
                return true;
        if (hit(cx + v, cy + v) || hit(cx + v, cy - v) || hit(cx - v, cy + v) ||
            hit(cx - v, cy - v))
            return true;
    }
}

// A retail 16-byte bitmap object (0x411C90) as the territory helpers read it: w x h cells,
// cell (x, y) at bit w * y + x, row-major. `bits` holds one byte per cell (non-zero = set).
struct BitGridView {
    int w = 0, h = 0;
    const std::vector<std::uint8_t>* bits = nullptr;
    bool get(int x, int y) const {   // 0x411D30's bounds-checked test
        return bits && x >= 0 && y >= 0 && x < w && y < h &&
               (*bits)[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                       static_cast<std::size_t>(x)] != 0;
    }
};

// 0x413430 (thunk 0x401DBB), BitGrid_ExtractOutline, on a copy (0x4121D0): a set cell whose
// whole 3 x 3 neighbourhood is set and inside the grid is interior; the result is the grid
// with the interior cleared (0x412480: this &= ~interior). Edge cells are always kept.
inline std::vector<std::uint8_t> bitgrid_outline_413430(const BitGridView& g) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(g.w > 0 && g.h > 0 ? g.w * g.h : 0), 0);
    for (int x = 0; x < g.w; ++x)
        for (int y = 0; y < g.h; ++y) {
            if (!g.get(x, y)) continue;
            bool interior = true;
            for (int dy = -1; dy <= 1 && interior; ++dy)
                for (int dx = -1; dx <= 1 && interior; ++dx)
                    if (!g.get(x + dx, y + dy)) interior = false;
            if (!interior) out[static_cast<std::size_t>(y * g.w + x)] = 1;
        }
    return out;
}

// 0x413810 (thunk 0x407EC8), the distance between two territories of the same size, as
// 0x6D5D70 asks it of its own +0x54C and each slot's +0x54C:
//  - any cell set in both (0x412640, the byte-wise AND) -> 0;
//  - else both are reduced to their outlines (0x413430), and for each set cell (x, y) of A's
//    outline, x outer and y inner (@0x4138C3 / @0x4138D3), a 0x60AD60 ring walk from B's centre
//    (w / 2, h / 2) over w x h runs the visitor 0x4139A0 (thunk 0x406884) with the running best
//    (starts -1, kept across A's cells): dx = |x - px|, dy = |y - py|; when best != -1 and both
//    dx > best and dy > best the visitor returns 0 and the walk stops there (before any bounds
//    test, so the walk can stop short of a nearer cell: retail's pruning, kept); a set cell of
//    B's outline takes best = dy when dy >= dx, else dx, if smaller than best (or best == -1).
//  - the result is best: -1 when either outline is empty (no cell found).
inline int territory_distance_413810(const BitGridView& a, const BitGridView& b) {
    // 0x412640 reads no overlap for an empty-sized grid (then both outlines are empty: -1);
    // the territory grids are always the same size (the city's block grid).
    if (a.w > 0 && a.h > 0 && a.w == b.w && a.h == b.h) {
        for (int y = 0; y < a.h; ++y)
            for (int x = 0; x < a.w; ++x)
                if (a.get(x, y) && b.get(x, y)) return 0;   // 0x412640 true: @0x41385C
    }
    const std::vector<std::uint8_t> oa = bitgrid_outline_413430(a);
    const std::vector<std::uint8_t> ob = bitgrid_outline_413430(b);
    const BitGridView va{a.w, a.h, &oa};
    const BitGridView vb{b.w, b.h, &ob};
    int best = -1;
    for (int x = 0; x < a.w; ++x)
        for (int y = 0; y < a.h; ++y) {
            if (!va.get(x, y)) continue;
            ring_walk(b.w / 2, b.h / 2, b.w, b.h, [&](int px, int py) {
                const int dx = px > x ? px - x : x - px;
                const int dy = py > y ? py - y : y - py;
                if (best != -1 && dx > best && dy > best) return true;   // visitor 0: stop
                if (vb.get(px, py)) {
                    if (dy >= dx) {
                        if (dy < best || best == -1) best = dy;
                    } else if (dx < best || best == -1) {
                        best = dx;
                    }
                }
                return false;
            });
        }
    return best;
}

}  // namespace goc::core
