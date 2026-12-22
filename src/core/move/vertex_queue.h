// S4: the junction vertex queues ("go-masks"), transcribed from retail. One 0x20-byte queue
// per road-junction lattice point (city+0x86FC, index vertCol + 41 * vertRow):
//   +0 type byte (0 avenue x avenue, 1..3, 4..6, 7..15), +1 / +2 bytes, +4 flag dword,
//   +8 .. +0x17 four go-mask dwords (low 16 bits = four 4-bit nibbles of turn bits),
//   +0x18 / +0x1C the head / tail of the cars queued on it (car +0x134 next, +0x138 prev).
// A car's request is its +0x140 word: bits 0-1 the turn t, bits 2-3 its approach (the mask
// index), bits 4-5 the lane (the nibble), bit 6 queued, bit 7 granted.
//
//   0x47C390 ctor        0x47CE20 may-go test      0x47D300 claim dispatch (by type and +0x140 bit 2)
//   0x47D450 / 0x47E0E0 / 0x47E9F0 / 0x47EC40 the claims (clear the conflicting turn bits)
//   0x47E060 the dispatch for types 1..6     0x47D100 refill the masks and claim for the head
//   0x47CB50 enter / poll (returns the granted bit)   0x47C910 leave   0x47EF00 back to the tail
//   0x47EE90 unlink      0x47F150 the weekly clear
//
// Not wired yet: nothing in the sim builds vertices or enters cars (the mover tick 0x611300 does,
// S3b).
#pragma once

#include <array>
#include <cstdint>

namespace goc::core {

// The cars a queue links, by index (retail: object pointers; -1 here = null).
class VertexCars {
public:
    virtual ~VertexCars() = default;
    virtual std::uint32_t& f140(int car) = 0;   // +0x140
    virtual int& next(int car) = 0;             // +0x134
    virtual int& prev(int car) = 0;             // +0x138
};

struct VertexQueue {
    std::uint8_t type = 0, b1 = 0, b2 = 0;   // +0 / +1 / +2
    std::uint32_t flags = 0;                  // +4
    std::array<std::uint32_t, 4> mask{};      // +8 .. +0x17
    int head = -1, tail = -1;                 // +0x18 / +0x1C
};

void vq_construct(VertexQueue& v);                                    // 0x47C390 (thunk 0x402F8B)
std::uint32_t vq_may_go(const VertexQueue& v, std::uint32_t f140);   // 0x47CE20 (thunk 0x407CE3)
void vq_claim(VertexQueue& v, VertexCars& cars, int car);            // 0x47D300 (thunk 0x403E9F)
void vq_refill(VertexQueue& v, VertexCars& cars, int head_car);      // 0x47D100 (thunk 0x405CEF)
int vq_enter(VertexQueue& v, VertexCars& cars, int car);             // 0x47CB50 (thunk 0x40771B)
void vq_leave(VertexQueue& v, VertexCars& cars, int car);            // 0x47C910 (thunk 0x402117)
void vq_requeue(VertexQueue& v, VertexCars& cars, int car);          // 0x47EF00 (thunk 0x404A43)
void vq_unlink(VertexQueue& v, VertexCars& cars, int car);           // 0x47EE90 (thunk 0x407072)
void vq_week_clear(VertexQueue& v, VertexCars& cars);                // 0x47F150 (thunk 0x4014AB)

// The four claim routines on their own (0x47D300 picks one): when the request's turn bit is free
// in its nibble, set +0x140 bit 7 (bit 7 stays clear for turn 3) and AND the masks.
void vq_claim_47D450(VertexQueue& v, std::uint32_t& f140);
void vq_claim_47E0E0(VertexQueue& v, std::uint32_t& f140);
void vq_claim_47E9F0(VertexQueue& v, std::uint32_t& f140);
void vq_claim_47EC40(VertexQueue& v, std::uint32_t& f140);

}  // namespace goc::core
