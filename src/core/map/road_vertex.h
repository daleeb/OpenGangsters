// S4 (stage 3): the road-junction cell's vertex word and the junction vertex records.
//
//   0x673970 (thunk 0x401AF5)  the junction cell's +0x30 word: bits 2-4 the approach code by
//                              (x % 5, y % 5) and avenue membership, bits 5-15 the vertex index
//                              vertCol + 41 * vertRow; the first cell of a vertex creates its
//                              queue (0x47C390) and registers the junction type 0..15.
//   0x47C7C0 (thunk 0x406230)  the register: +0 type, +1 / +2 the creating cell's x / y,
//                              +4 bits 0-2 / 3-5 by type.
//   0x6738E0 / 0x673880        the road cell's u16 in the cell stream (bits 5-15 -> 0-10,
//                              2-4 -> 11-13, 0-1 -> 14-15).
//   0x7110A0                   the type-0 cell's three +0x2C bytes in the cell stream.
//   0x47C500 / 0x444AC0        a vertex record in section 2 / a save.
#pragma once

#include <array>
#include <cstdint>

namespace goc::core {

// One junction vertex record (the 0x20-byte object's saved fields; head / tail are links).
struct RoadVertexRecord {
    bool present = false;
    std::uint8_t type = 0, x = 0, y = 0;   // +0 / +1 / +2
    std::uint32_t flags = 0;                // +4 (bits 0-7)
    std::array<std::uint32_t, 4> mask{};    // +8 .. +0x17, low 16 bits
    bool operator==(const RoadVertexRecord&) const = default;
};

// 0x673970's result for the cell at fine (x, y).
struct RoadVertexAssign {
    std::uint32_t code = 0;    // +0x30 bits 2-4 (0..4)
    std::uint32_t index = 0;   // +0x30 bits 5-15 (vertCol + stride * vertRow)
    int type = -1;             // the type 0x47C7C0 registers when this cell creates the vertex;
                               // -1: the vertex is created unregistered (type 0, coords 0)
};

// `ave_x` = the four avenue block columns (city+800 records, compared with x / 5), `ave_y` the
// four avenue block rows (city+1072, compared with y / 5); `w` / `h` the map in blocks (city[178]
// / city[179]). `stride` is 41 in retail; the recode keeps 41 up to 40 blocks wide and uses w + 1
// beyond (where 41 would alias).
RoadVertexAssign road_vertex_assign(int x, int y, const std::array<int, 4>& ave_x,
                                    const std::array<int, 4>& ave_y, int w, int h, int stride = 41);

// 0x47C7C0's +4 bits 0-2 / 3-5 for a type.
std::uint32_t road_vertex_type_flags(int type);

// The road word: 0x6738E0 unpacks the stream u16 into the +0x30 dword, 0x673880 packs it back.
inline std::uint32_t road_word_unpack(std::uint16_t v) {
    return (static_cast<std::uint32_t>(v) << 5 & 0xFFE0u) | ((static_cast<std::uint32_t>(v) >> 11 & 7u) << 2) |
           (static_cast<std::uint32_t>(v) >> 14);
}
inline std::uint16_t road_word_pack(std::uint32_t d) {
    return static_cast<std::uint16_t>((d << 14) | ((d >> 5) & 0x7FFu) | (((d >> 2) & 7u) << 11));
}

// 0x7110A0: the +0x2C bits 0-23 from the type-0 body bytes a / b / c.
inline std::uint32_t cell_claims_unpack(std::uint8_t a, std::uint8_t b, std::uint8_t c) {
    return static_cast<std::uint32_t>(a) | (static_cast<std::uint32_t>(b >> 4) << 12) |
           (static_cast<std::uint32_t>(b & 0xFu) << 8) | (static_cast<std::uint32_t>(c >> 4) << 20) |
           (static_cast<std::uint32_t>(c & 0xFu) << 16);
}

// 0x47C500: the vertex record after its present flag (12 bytes).
RoadVertexRecord road_vertex_record_unpack(const std::uint8_t* p);

}  // namespace goc::core
