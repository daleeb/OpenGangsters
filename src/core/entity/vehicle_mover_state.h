// S2: the per-vehicle mover state of retail's small family (tag 12 vans / tag 13 cars),
// mirroring the PCORE fields the mover 0x611300 / 0x6121F0 reads (loader 0x610430, ctor 0x60FCA0).
// Field names carry the retail +offset. Plain data, no behaviour:
// the retail mover (vehicle_mover.cpp, traffic_mover.h) drives it.
// The state is held in the decoded in-memory form (the stream's packed bytes are unpacked by the
// helpers below exactly as 0x610430 does). Pointers (the slots' cell pointers +0x8C.., +0x124 own
// cell, +0x120 type record, +0x148 leader, the follower list) are not state: they are re-resolved.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace goc::core {

// Pos6 (0x404FE8): {u16 col, u16 row, s8 sub_x, s8 sub_y}.
struct MoverPos6 {
    std::uint16_t col = 0, row = 0;
    std::int8_t sx = 0, sy = 0;
    bool operator==(const MoverPos6&) const = default;
};

// RouteNode (0x5F2340; 24 bytes in memory: +0 kind, +2 Pos6, +8 word, +10 dx, +11 dy, +12 dword).
// kind 1 stores a u16 at +8 (the script id); kind 0 / 2 store the bytes +8 / +9 (word8 low / high).
struct MoverNode {
    std::uint8_t kind = 0;
    MoverPos6 pos;
    std::uint16_t word8 = 0;
    std::uint8_t dx = 0, dy = 0;
    std::uint32_t d12 = 0;
    bool operator==(const MoverNode&) const = default;
};

// One of the 12 lookahead slots at +0x84 + 12 i: byte x (+0), byte y (+1), the claim dword (+4:
// bits 0-7 the two stream nibbles, bit 8 and bits 11-15 from the second packed byte).
struct MoverSlot {
    std::uint8_t x = 0xFF, y = 0xFF;   // 0x60FCA0: -1
    std::uint32_t flags = 0;
    bool operator==(const MoverSlot&) const = default;
};

// The two seat / door-timer arrays +0x14C / +0x150 (12 * typeRec[10] bytes each, 0x610430 L~175):
// per unit {u8, u8, u16, u32, u32}, zero at load. gaptraffic r20: no retail routine arms a unit. The
// only writer of +0 / +2 / +4 / +8 is 0x617840 (thunk 0x403274: the first free unit on the person's
// side 0x6179C0, from the cursor +0x154), and it, its thunk and its helpers 0x617910 / 0x617970 /
// 0x617B00 are unreferenced.
// The arrays are made / zeroed by 0x60FCA0, 0x610430, 0x610F50, 0x614E10 and 0x615B90, stepped by
// 0x611300 (inactive units skipped) and read by the draw 0x5C8F80.
struct MoverSeatTimer {
    std::uint8_t b0 = 0, b1 = 0;
    std::uint16_t w2 = 0;
    std::uint32_t d4 = 0, d8 = 0;
    bool operator==(const MoverSeatTimer&) const = default;
};

struct VehicleMoverState {
    // +0x48 .. +0x50, the nine movement bytes: target speed, current speed, heading, facing bias
    // (+0x4B; Entity::heading_off holds the same byte), three unnamed bytes, the state machine
    // +0x4F, the move rate +0x50.
    std::uint8_t speed_target = 0, speed = 0, heading = 0, bias = 0;
    std::uint8_t b4c = 0, b4d = 0, b4e = 0, state = 0, rate = 0;
    // +0x54 (bit 0 / 1 / 2 mounted / 3-6 the stop-short gap (0x60FCA0 rand(0x2EB)) / 7), +0x60.
    std::uint32_t flags54 = 0, flags60 = 0;
    std::uint16_t script_id = 0, script_step = 0, script_sub = 0;   // +0x58 / +0x5A / +0x5C
    std::uint8_t wait = 0;                                           // +0x5E
    std::array<std::int32_t, 7> vec{};   // +0x64 .. +0x7C: ratios, signs, remainder (0x613680)
    std::array<MoverSlot, 12> slots{};   // +0x84 ..
    std::int32_t vertex = -1;            // +0x128 (0x60FCA0: -1)
    MoverPos6 target{0xFFFF, 0xFFFF, 0, 0};   // +0x12C (Entity::target_col / row carry the cell)
    // +0x13C errand record: present flag, its tag, and for tag 2 a Pos6 and two packed bytes.
    bool errand_present = false;
    std::uint8_t errand_tag = 0;
    MoverPos6 errand_pos;
    std::uint8_t errand_b0 = 0, errand_b1 = 0;
    std::uint32_t flags140 = 0;      // +0x140 (2,2,2,1,1 bit fields)
    std::uint8_t b144 = 0;           // +0x144 the lookahead depth
    std::vector<MoverNode> nodes;    // +0x114 list, head first
    std::uint32_t flags158 = 0;      // +0x158
    // +0x15C: the destination 0x617010 hands to 0x617090 (the driver's goal +0x10); 0x617090 resets
    // it to the unset Pos6 (0x40253B -> 0x606340: -1, -1, 48, 48) once +0x12C is set (gaptraffic
    // round 19, GOCS v256).
    MoverPos6 dest15C{0xFFFF, 0xFFFF, 48, 48};
    std::vector<MoverSeatTimer> door_a, door_b;   // +0x14C / +0x150
    bool operator==(const VehicleMoverState&) const = default;
};

// 0x60FCA0: the base ctor's rand(0x2EB) into +0x54 bits 3-6 (`^ (^ 8 * (char)r) & 0x78`): the
// low nibble of the draw, shifted. Every creator that runs the ctor draws it.
inline std::uint8_t ctor_gap54_of(std::uint32_t r) { return static_cast<std::uint8_t>((r << 3) & 0x78u); }

// 0x610430's unpacks, from the stream byte `v`.
inline std::uint32_t mover_unpack54(std::uint32_t cur, std::uint8_t v) {   // @
    std::uint32_t r = cur & ~0xFFu;
    r |= (v >> 7) & 1u;                       // bit 0
    r |= ((v >> 6) & 1u) << 1;                // bit 1
    r |= ((v >> 5) & 1u) << 2;                // bit 2 (mounted)
    r |= static_cast<std::uint32_t>((v >> 1) & 0xFu) << 3;   // bits 3-6
    r |= static_cast<std::uint32_t>(v & 1u) << 7;            // bit 7
    return r;
}
inline std::uint32_t mover_unpack60(std::uint8_t v) {   // @: bits 0-5 = v >> 2, 6, 7
    return static_cast<std::uint32_t>((v >> 2) & 0x3Fu) | (static_cast<std::uint32_t>((v >> 1) & 1u) << 6) |
           (static_cast<std::uint32_t>(v & 1u) << 7);
}
inline std::uint32_t mover_unpack_slot(std::uint8_t b1, std::uint8_t b2) {   // @
    return static_cast<std::uint32_t>(b1) | (static_cast<std::uint32_t>(b2 & 1u) << 8) |
           (static_cast<std::uint32_t>((b2 >> 1) & 0x1Fu) << 11);
}
inline std::uint32_t mover_unpack140(std::uint8_t v) {   // @
    return static_cast<std::uint32_t>((v >> 6) & 3u) | (static_cast<std::uint32_t>((v >> 4) & 3u) << 2) |
           (static_cast<std::uint32_t>((v >> 2) & 3u) << 4) | (static_cast<std::uint32_t>((v >> 1) & 1u) << 6) |
           (static_cast<std::uint32_t>(v & 1u) << 7);
}
inline std::uint32_t mover_unpack158(std::uint8_t v) {   // @
    return ((v >> 7) & 1u) | (((v >> 6) & 1u) << 1) | (((v >> 5) & 1u) << 2) |
           static_cast<std::uint32_t>(v & 0x18u) | (static_cast<std::uint32_t>((v & 6u) << 4)) |
           (static_cast<std::uint32_t>(v & 1u) << 7);
}

}  // namespace goc::core
