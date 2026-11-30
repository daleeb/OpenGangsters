// The street-look cell walks shared by the gang look and the police look. The ring is
// 0x6F6B10 (gangsters) and its police twin 0x519C30 (the F.B.I.'s
// 0x4281C0): the own cell, then the square rings of radius 1..9. The look-ahead is 0x6F6BE0
// (gangsters) and its police twin 0x519F20 (the F.B.I.'s 0x4284B0) along the walk goal's
// direction bytes +8 / +9 (06F/006F6BE0.txt, 051/00519F20.txt: the same two
// branches, diagonal and straight, the same counts). The coordinate words are i16 like
// retail's; `visit` takes (col, row).
#pragma once

#include <cstdint>

namespace goc::core {

template <class Visit>
void look_cells(int x, int y, bool ring, int dx, int dy, Visit&& visit) {
    const auto v = [&](int cx, int cy) {
        visit(static_cast<int>(static_cast<std::int16_t>(cx)),
              static_cast<int>(static_cast<std::int16_t>(cy)));
    };
    if (ring) {
        v(x, y);
        for (int r = 1; r < 10; ++r) {
            for (int i = -r; i <= r; ++i) {
                v(x - r, y + i);
                v(x + r, y + i);
            }
            for (int j = 1 - r; j < r; ++j) {
                v(x + j, y - r);
                v(x + j, y + r);
            }
        }
        return;
    }
    if (dx != 0 && dy != 0) {
        int v3 = x, v4 = y, v25 = x, v27 = y, v21 = x, v23 = y;
        for (int k = 0; k < 4; ++k) {
            v(v3, v4);
            v3 += dx;
            v4 += dy;
        }
        for (int s = 1; s < 7; ++s) {
            if (s & 1) {
                v27 += dy;
                v21 += dx;
            } else {
                v25 -= dx;
                v23 -= dy;
            }
            int v5 = v23, v6 = v25, v29 = v21, v19 = v27;
            for (int k = 0; k < 4; ++k) {
                v(v6, v19);
                v(v29, v5);
                v29 += dx;
                v5 += dy;
                v6 += dx;
                v19 += dy;
            }
        }
        return;
    }
    int v9 = x, v10 = y, v26 = x, v28 = y, v22 = x, v24 = y;
    for (int k = 0; k < 5; ++k) {
        v(v9, v10);
        v9 += dx;
        v10 += dy;
    }
    for (int s = 0; s < 4; ++s) {
        int v11 = v24 - dx;
        int v12 = v22 - dy;
        v26 += dy;
        int v20 = v26;
        v28 += dx;
        int v18 = v28;
        v22 -= dy;
        v24 -= dx;
        for (int k = 0; k < 4; ++k) {
            v(v20, v18);
            v(v12, v11);
            v12 += dx;
            v11 += dy;
            v20 += dx;
            v18 += dy;
        }
    }
}

}  // namespace goc::core
