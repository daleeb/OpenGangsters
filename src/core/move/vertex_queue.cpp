// S4: see vertex_queue.h. Decompile copies: *.txt.
#include "core/move/vertex_queue.h"

namespace goc::core {

namespace {

// The four claim routines are long chains of `mask[(own + k) & 3] &= C`; every chain ANDs constants
// into the four masks relative to the request's own one, so each (lane n, turn t) case is one AND
// mask per relative slot. These tables were produced by compiling the corpus pseudocode of each
// routine as-is (32-bit) and running it on all-ones masks, and checked equal to it on 200,000
// random mask / request words (" stage 2"). Low 16 bits; the high
// half is never touched.
constexpr std::uint16_t kClaim47D450[4][4][4] = {
    {{0xEEEF, 0x1111, 0x3333, 0xFFFF}, {0xEEEF, 0x1111, 0x3333, 0x0000}, {0x000F, 0x1111, 0x0000, 0x0000}, {0x0000, 0xEEEE, 0xDDDD, 0x3333}},
    {{0xEEF0, 0x1111, 0x3333, 0xFFFF}, {0xEEF3, 0x1111, 0x3333, 0x0000}, {0x00F3, 0x1111, 0x0000, 0x0000}, {0x0000, 0xEEEE, 0xDDDD, 0x3333}},
    {{0xEF00, 0x1111, 0x3333, 0xFFFF}, {0xEF33, 0x1111, 0x3333, 0x0000}, {0x0F33, 0x1111, 0x0000, 0x0000}, {0x0000, 0xEEEE, 0xDDDD, 0x3333}},
    {{0xF000, 0x1111, 0x3333, 0xFFFF}, {0xF333, 0x1111, 0x3333, 0x0000}, {0xF333, 0x1111, 0x0000, 0x0000}, {0x0000, 0xEEEE, 0xDDDD, 0x3333}},
};
constexpr std::uint16_t kClaim47E0E0[4][4][4] = {
    {{0xEEEF, 0xFFF1, 0x3333, 0xFFFF}, {0xEEEF, 0xFFF1, 0x3333, 0xFFF0}, {0x000F, 0xFFF1, 0x0000, 0xFFF0}, {0x0000, 0xFFF0, 0x0000, 0xFFF0}},
    {{0xEEF0, 0xFFF1, 0x3333, 0xFFFF}, {0xEEF3, 0xFFF1, 0x3333, 0xFFF0}, {0x00F3, 0xFFF1, 0x0000, 0xFFF0}, {0x0000, 0xFFF0, 0x0000, 0xFFF0}},
    {{0xEF00, 0xFFF1, 0x3333, 0xFFFF}, {0xEF33, 0xFFF1, 0x3333, 0xFFF0}, {0x0F33, 0xFFF1, 0x0000, 0xFFF0}, {0x0000, 0xFFF0, 0x0000, 0xFFF0}},
    {{0xF000, 0xFFF1, 0x3333, 0xFFFF}, {0xF333, 0xFFF1, 0x3333, 0xFFF0}, {0xF333, 0xFFF1, 0x0000, 0xFFF0}, {0x0000, 0xFFF0, 0x0000, 0xFFF0}},
};
// 0x47E9F0 / 0x47EC40 do not read the lane bits.
constexpr std::uint16_t kClaim47E9F0[4][4] = {
    {0xFFFF, 0x1111, 0xFFF3, 0xFFFF}, {0xFFFF, 0x1111, 0xFFF3, 0x0000}, {0xFFFF, 0x1111, 0xFFF0, 0x0000}, {0xFFF0, 0x0000, 0xFFF0, 0x0000}};
constexpr std::uint16_t kClaim47EC40[4][4] = {
    {0xFFFF, 0xFFF1, 0xFFF3, 0xFFFF}, {0xFFFF, 0xFFF1, 0xFFF3, 0xFFF0}, {0xFFFF, 0xFFF1, 0xFFF0, 0xFFF0}, {0xFFF0, 0xFFF0, 0xFFF0, 0xFFF0}};

// The shared shape: the test nibble is `nibble` of the own mask (0x47D450 / 0x47E0E0 test nibble 1
// for every lane but 0 - their cases 1, 2 and 3 all read `(mask & 0xF0) >> 4` - while 0x47CE20
// tests the lane's own nibble); on a free bit: +0x140 |= 0x80, then the ANDs; turn 3 then clears
// bit 7 again (every routine's case 3).
void claim_with(VertexQueue& v, std::uint32_t& f, int nibble, const std::uint16_t* m) {
    const int t = static_cast<int>(f & 3u);
    const int own = static_cast<int>((f >> 2) & 3u);
    if (((v.mask[static_cast<std::size_t>(own)] >> (4 * nibble)) & (1u << t) & 0xFu) == 0) return;
    f |= 0x80u;
    if (t == 3) f &= ~0x80u;
    for (int r = 0; r < 4; ++r)
        v.mask[static_cast<std::size_t>((own + r) & 3)] &= 0xFFFF0000u | m[r];
}

int lane_of(std::uint32_t f) { return static_cast<int>((f >> 4) & 3u); }

// The scan every re-sort ends with (0x47C910, 0x47EF00, 0x47CB50): after
// the head `granted`, walk the rest; a car whose request is free (0x47CE20) moves up to just after
// the last granted car and claims; the walk goes on from its old successor.
void regrant_after(VertexQueue& v, VertexCars& cars, int granted) {
    if (v.head < 0) return;
    int c = cars.next(granted);
    while (c >= 0) {
        if (!vq_may_go(v, cars.f140(c))) {
            c = cars.next(c);
            continue;
        }
        const int after = cars.next(c);
        vq_unlink(v, cars, c);
        cars.prev(c) = granted;
        cars.next(c) = cars.next(granted);
        cars.next(granted) = c;
        if (cars.next(c) >= 0) cars.prev(cars.next(c)) = c;
        else v.tail = c;
        granted = c;
        vq_claim(v, cars, c);
        c = after;
    }
}

}  // namespace

// 0x47C390: the bytes +0..+2 and the +4 bits 0-7 cleared, the four nibbles of each mask cleared,
// head / tail null.
void vq_construct(VertexQueue& v) {
    v.type = v.b1 = v.b2 = 0;
    v.flags &= ~0xFFu;
    for (auto& m : v.mask) m &= 0xFFFF0000u;
    v.head = v.tail = -1;
}

// 0x47CE20: bit t of nibble n of mask[approach].
std::uint32_t vq_may_go(const VertexQueue& v, std::uint32_t f) {
    const std::uint32_t bit = 1u << (f & 3u);
    const std::uint32_t m = v.mask[(f & 0xCu) >> 2];
    return bit & ((m >> (4 * ((f & 0x30u) >> 4))) & 0xFu);
}

void vq_claim_47D450(VertexQueue& v, std::uint32_t& f) {
    const int n = lane_of(f);
    claim_with(v, f, n == 0 ? 0 : 1, kClaim47D450[n][f & 3u]);
}
void vq_claim_47E0E0(VertexQueue& v, std::uint32_t& f) {
    const int n = lane_of(f);
    claim_with(v, f, n == 0 ? 0 : 1, kClaim47E0E0[n][f & 3u]);
}
void vq_claim_47E9F0(VertexQueue& v, std::uint32_t& f) { claim_with(v, f, 0, kClaim47E9F0[f & 3u]); }
void vq_claim_47EC40(VertexQueue& v, std::uint32_t& f) { claim_with(v, f, 0, kClaim47EC40[f & 3u]); }

// 0x47D300 (and its copies inline in 0x47CB50 / 0x47D100 / 0x47C910 / 0x47EF00 and 0x47E060):
// type 0 -> 0x47D450; types 1..3 -> 0x47E0E0 without +0x140 bit 2, 0x47E9F0 with it; types 4..6
// the other way round; types 7..15 -> 0x47EC40.
void vq_claim(VertexQueue& v, VertexCars& cars, int car) {
    if (car < 0) return;
    std::uint32_t& f = cars.f140(car);
    const bool b2 = (f & 4u) != 0;
    switch (v.type) {
    case 0: vq_claim_47D450(v, f); break;
    case 1: case 2: case 3:
        if (!b2) vq_claim_47E0E0(v, f);
        else vq_claim_47E9F0(v, f);
        break;
    case 4: case 5: case 6:
        if (b2) vq_claim_47E0E0(v, f);
        else vq_claim_47E9F0(v, f);
        break;
    case 7: case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15:
        vq_claim_47EC40(v, f);
        break;
    default: break;
    }
}

// 0x47D100: refill the masks for the junction type, then the head claims.
void vq_refill(VertexQueue& v, VertexCars& cars, int head_car) {
    switch (v.type) {
    case 0:
        for (auto& m : v.mask) m |= 0xFFFFu;
        break;
    case 1: case 2: case 3:
        for (int i = 0; i < 4; ++i) v.mask[static_cast<std::size_t>(i)] |= (i & 1) == 0 ? 0xFFFFu : 0xFu;
        break;
    case 4: case 5: case 6:
        for (int i = 0; i < 4; ++i) v.mask[static_cast<std::size_t>(i)] |= (i & 1) != 0 ? 0xFFFFu : 0xFu;
        break;
    case 7: case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15:
        for (auto& m : v.mask) m |= 0xFu;
        break;
    default:
        return;
    }
    vq_claim(v, cars, head_car);
}

// 0x47CB50: a new request is queued (bit 6, bit 7 cleared): an empty queue makes it the head and
// refills; a free request goes to the FRONT and claims; else it waits at the tail. A queued,
// ungranted head (the masks were refilled for someone else) refills for itself and re-grants the
// rest. Returns +0x140 bit 7.
int vq_enter(VertexQueue& v, VertexCars& cars, int car) {
    std::uint32_t& f = cars.f140(car);
    if ((f & 0x40u) != 0) {
        if ((f & 0x80u) == 0 && car == v.head) {
            const int p = cars.prev(car);
            if (p >= 0) {
                if (cars.next(p) == car) cars.next(p) = -1;
                cars.prev(car) = -1;
            }
            vq_refill(v, cars, car);
            regrant_after(v, cars, car);
        }
    } else {
        f = (f | 0x40u) & ~0x80u;
        if (v.head >= 0) {
            if (!vq_may_go(v, f)) {
                cars.prev(car) = v.tail;
                cars.next(v.tail) = car;
                v.tail = car;
            } else {
                cars.next(car) = v.head;
                cars.prev(v.head) = car;
                v.head = car;
                vq_claim(v, cars, car);
            }
        } else {
            v.head = v.tail = car;
            vq_refill(v, cars, car);
        }
    }
    return static_cast<int>((cars.f140(car) & 0x80u) >> 7);
}

// 0x47EE90: unlink (head / tail fixed up), the car's links nulled.
void vq_unlink(VertexQueue& v, VertexCars& cars, int car) {
    const int p = cars.prev(car);
    const int n = cars.next(car);
    if (p >= 0) cars.next(p) = n;
    else {
        v.head = n;
        if (n >= 0) cars.prev(n) = -1;
    }
    if (n >= 0) cars.prev(n) = p;
    else {
        v.tail = p;
        if (p >= 0) cars.next(p) = -1;
    }
    cars.next(car) = -1;
    cars.prev(car) = -1;
}

// 0x47C910: a queued car leaves (bit 6 cleared; bit 7 is left as it is), the masks are refilled
// for the new head and the rest re-granted.
void vq_leave(VertexQueue& v, VertexCars& cars, int car) {
    if (v.head < 0) return;
    std::uint32_t& f = cars.f140(car);
    if ((f & 0x40u) == 0) return;
    vq_unlink(v, cars, car);
    f &= ~0x40u;
    const int h = v.head;
    vq_refill(v, cars, h);
    if (h >= 0) regrant_after(v, cars, h);
}

// 0x47EF00: the car goes to the back, the masks are refilled for the head, the rest re-granted.
void vq_requeue(VertexQueue& v, VertexCars& cars, int car) {
    vq_unlink(v, cars, car);
    if (v.head >= 0) {
        cars.prev(car) = v.tail;
        cars.next(v.tail) = car;
    } else {
        v.head = car;
    }
    v.tail = car;
    const int h = v.head;
    vq_refill(v, cars, h);
    regrant_after(v, cars, h);
}

// 0x47F150 (the weekly pass): every queued car loses bit 6 and is unlinked.
void vq_week_clear(VertexQueue& v, VertexCars& cars) {
    while (v.head >= 0) {
        const int c = v.head;
        cars.f140(c) &= ~0x40u;
        vq_unlink(v, cars, c);
    }
    v.head = v.tail = -1;
}

}  // namespace goc::core
