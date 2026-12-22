// The AI Patrol batch's block pick, 0x675870 (thunk 0x402CAC) with its 0x60AD60 ring-walk
// callback 0x675930 (thunk 0x405C6D). Pure, so a test can call it on bare bitmaps.
#pragma once

#include "core/map/ring_walk.h"
#include "core/orders/orders.h"

namespace goc::core {

// scratch = the batch's copy of the known-block bitmap, out = the order's area, n = the blocks
// this order may take. The scan (@0x6758A3-@0x6758F1, x outer / y inner) takes the first set
// block in column order; both loop increments run after the hit, so the walk's centre is
// (x0 + 1, y0 + 1) (@0x6758E5 inc edi, @0x6758EA inc esi). The walk (0x60AD60) calls 0x675930:
// x <= 0, x >= W, y < 0 or y >= H skip (column 0 is never taken by the walk), n <= 0 stops,
// else a set bit moves from scratch to the order and n drops. Returns the first block taken
// (first_x / first_y stay -1 when the scratch holds none).
inline void claim_blocks_675870(OrderArea& scratch, OrderArea& out, int n, int& first_x,
                                int& first_y) {
    const int W = scratch.w, H = scratch.h;
    first_x = first_y = -1;
    bool found = false;
    int x = 0, y = 0;
    for (x = 0; x < W && !found; ++x)
        for (y = 0; y < H && !found; ++y)
            if (scratch.test(x, y)) {
                found = true;
                scratch.clear_bit(x, y);
                out.set(x, y);
                first_x = x;
                first_y = y;
                --n;
            }
    (void)ring_walk(x, y, W, H, [&](int bx, int by) {
        if (bx <= 0 || bx >= W || by < 0 || by >= H) return false;
        if (n <= 0) return true;
        if (scratch.test(bx, by)) {
            scratch.clear_bit(bx, by);
            out.set(bx, by);
            --n;
        }
        return false;
    });
}

}  // namespace goc::core
