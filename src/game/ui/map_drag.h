// The map windows' right-button drag (City Plan 0x4EB4E0, Rooftop 0x753C80),
// the shared base-window pieces 0x736740 (press), 0x7367A0 (anchor + edge warp) and 0x736850
// (release). Coordinates are screen design px (retail's 640x480 frame).
#pragma once

#include <functional>

namespace goc::game::ui {

// 0x7367A0: the new anchor after a follow frame, plus the cursor warp when the pointer is past
// the fixed edges: x > 630 -> x - 630, x < 10 -> x + 100, y > 470 -> y - 470, y < 10 -> y + 100
// (each warp keeps the anchor in step so the pan stays continuous).
struct DragAnchor {
    int ax = 0, ay = 0;
    bool warped = false;
    int wx = 0, wy = 0;   // the last cursor warp (retail warps once per test)
};
inline DragAnchor drag_anchor_after(int x, int y) {
    DragAnchor r;
    r.ax = x;
    r.ay = y;
    int v5 = x, v6 = y;
    if (x > 630) {
        v5 = x - 630;
        r.wx = v5;
        r.wy = y;
        r.warped = true;
        r.ax = v5;
    }
    if (v5 < 10) {
        v5 += 100;
        r.wx = v5;
        r.wy = y;
        r.warped = true;
        r.ax += 100;
    }
    if (y > 470) {
        v6 = y - 470;
        r.wx = v5;
        r.wy = v6;
        r.warped = true;
        r.ay = v6;
    }
    if (v6 < 10) {
        r.wx = v5;
        r.wy = v6 + 100;
        r.warped = true;
        r.ay += 100;
    }
    return r;
}

struct MapDrag {
    bool active = false;      // this[35]
    bool prev_rmb = false;
    int ax = 0, ay = 0;       // this[38] / [39]
    int px = 0, py = 0;       // this[40] / [41]: the press point

    // 0x736740 (press: only on the RMB edge with the pointer on the client) + 0x4EB4E0 / 0x753C80
    // (follow: x as is, y reversed by Mouse Reversal dword_902C54) + 0x736850 (release: the cursor
    // goes back to the press point). Returns the camera deltas.
    void step(bool rmb, int mx, int my, bool on_client, bool mouse_rev,
              const std::function<void(int, int)>& warp, int& dcx, int& dcy) {
        dcx = dcy = 0;
        const bool edge = rmb && !prev_rmb;
        prev_rmb = rmb;
        if (!rmb) {
            if (active) {
                active = false;
                if (warp) warp(px, py);
            }
            return;
        }
        if (!active) {
            if (edge && on_client) {
                active = true;
                ax = px = mx;
                ay = py = my;
            }
            return;
        }
        dcx = mx - ax;
        dcy = mouse_rev ? ay - my : my - ay;
        const DragAnchor a = drag_anchor_after(mx, my);
        ax = a.ax;
        ay = a.ay;
        if (a.warped && warp) warp(a.wx, a.wy);
    }
};

}  // namespace goc::game::ui
