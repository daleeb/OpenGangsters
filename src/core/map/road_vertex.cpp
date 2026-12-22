// S4 (stage 3): see road_vertex.h. Decompile copies
// w51l500_s4_00673970.txt, _0047C7C0, _006738E0, _00673880, _007110A0, _0047C500.
#include "core/map/road_vertex.h"

namespace goc::core {

namespace {

bool listed(const std::array<int, 4>& ave, int q) {
    int i = 0;
    while (i < 4 && ave[static_cast<std::size_t>(i)] != q) ++i;   // 0x673970
    return i < 4;
}

}  // namespace

// 0x673970, from the DISASSEMBLY (0x673A38-0x673C21). The Hex-Rays output of this routine drops
// the minor x minor arm and hangs the column step on the wrong branch; the instructions are:
// off an avenue column, vertCol += (x % 5 != 0); then off an avenue row too, vertRow += (y % 5 != 0)
// and the code is (x % 5 ? (y % 5 ? 0 : 3) : (y % 5 ? 1 : 2)); on an avenue row, a switch on y % 5.
// On an avenue column and off a row, vertRow += (y % 5 != 0) and a switch on x % 5; on both, the
// nested switches. The code values are the +0x30 bits 2-4 written (0 = `& 0xE3`, 1 = `| 4`,
// 2 = `| 8`, 3 = `| 0xC`, 4 = `| 0x10` at 0x673C1B).
RoadVertexAssign road_vertex_assign(int x, int y, const std::array<int, 4>& ave_x,
                                    const std::array<int, 4>& ave_y, int w, int h, int stride) {
    const int qx = x / 5, rx = x % 5, qy = y / 5, ry = y % 5;
    const bool on_x = listed(ave_x, qx);   // city+0x320 records vs x / 5 (0x6739E6)
    const bool on_y = listed(ave_y, qy);   // city+0x430 records vs y / 5 (0x673A15)
    int vc = qx, vr = qy;
    int code = 0;
    if (!on_x) {
        if (rx) vc = qx + 1;                                   // 0x673A40
        if (!on_y) {
            if (ry) vr = qy + 1;                               // 0x673A55
            code = rx ? (ry ? 0 : 3) : (ry ? 1 : 2);           // 0x673A63-0x673A9C
        } else if (rx) {
            code = ry == 0 ? 0 : (ry == 1 ? 4 : 3);            // jpt_673AB4
        } else {
            code = ry <= 2 ? 1 : (ry == 3 ? 4 : 2);            // jpt_673ADD
        }
    } else if (!on_y) {
        if (ry) {
            vr = qy + 1;                                       // 0x673B0A
            code = rx <= 2 ? 0 : (rx == 3 ? 4 : 1);            // jpt_673B25
        } else {
            code = rx == 0 ? 3 : (rx == 1 ? 4 : 2);            // jpt_673B4E
        }
    } else if (!ry) {
        code = rx <= 2 ? 0 : (rx == 3 ? 4 : 1);                // jpt_673B81
    } else if (rx == 4) {
        code = ry <= 2 ? 1 : (ry == 3 ? 4 : 2);                // jpt_673BAE
    } else if (ry == 4) {
        code = rx == 0 ? 3 : (rx == 1 ? 4 : 2);                // jpt_673BD8
    } else if (rx) {
        code = 4;                                              // 0x673BF7
    } else {
        code = ry == 1 ? 4 : 3;                                // jpt_673C01 (ry 2..4; 0 cannot occur)
    }
    RoadVertexAssign a;
    a.code = static_cast<std::uint32_t>(code);
    a.index = static_cast<std::uint32_t>((vc + stride * vr) & 0x7FF);   // LOWORD(..) << 5 & 0xFFE0
    const bool right = 5 * w - 1 <= x;    // 0x404CEB -> 0x664E10 = city[178]
    const bool bottom = 5 * h - 1 <= y;   // city[179]
    if (on_x) {
        if (on_y) a.type = 0;
        else if (code == 0) a.type = bottom ? 3 : 1;
        else if (code == 3) a.type = 2;
    } else if (on_y) {
        if (code == 0) a.type = right ? 6 : 4;
        else if (code == 1) a.type = 5;
    } else {
        switch (code) {
        case 0: a.type = right ? (bottom ? 14 : 9) : (bottom ? 11 : 7); break;
        case 1: a.type = bottom ? 15 : 8; break;
        case 2: a.type = 12; break;
        case 3: a.type = right ? 13 : 10; break;
        default: break;
        }
    }
    return a;
}

// 0x47C7C0's switch: (bits 0-2, bits 3-5).
std::uint32_t road_vertex_type_flags(int type) {
    std::uint32_t lo = 0, hi = 0;
    switch (type) {
    case 0: lo = 5; hi = 5; break;
    case 1: lo = 5; hi = 2; break;
    case 2: case 3: lo = 5; hi = 1; break;
    case 4: lo = 2; hi = 5; break;
    case 5: case 6: lo = 1; hi = 5; break;
    case 7: lo = 2; hi = 2; break;
    case 8: case 9: lo = 1; hi = 2; break;
    case 10: case 11: lo = 2; hi = 1; break;
    case 12: case 13: case 14: case 15: lo = 1; hi = 1; break;
    default: return 0;
    }
    return lo | (hi << 3);
}

// 0x47C500 (= 0x444AC0): type, x, y, the packed flag byte, four mask words (hi byte, lo byte).
RoadVertexRecord road_vertex_record_unpack(const std::uint8_t* p) {
    RoadVertexRecord r;
    r.present = true;
    r.type = p[0];
    r.x = p[1];
    r.y = p[2];
    const std::uint8_t v = p[3];
    r.flags = static_cast<std::uint32_t>(v >> 5) | (static_cast<std::uint32_t>((v >> 2) & 7u) << 3) |
              (static_cast<std::uint32_t>((v >> 1) & 1u) << 6) | (static_cast<std::uint32_t>(v & 1u) << 7);
    for (std::size_t i = 0; i < 4; ++i)
        r.mask[i] = (static_cast<std::uint32_t>(p[4 + 2 * i]) << 8) | p[5 + 2 * i];
    return r;
}

}  // namespace goc::core
