// (lane civilians round 4): see birds.h for the retail classes.
#include "core/move/birds.h"

#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/rng/rng.h"

namespace goc::core {
namespace {

// rand() (sub_408D96, its argument the call site's id, named per call below). Retail's value is
// 15 bits, never negative; the top bit is dropped so a 32-bit engine stream stays non-negative.
int draw(IRng& rng) { return static_cast<int>(rng.next_u32() & 0x7FFFFFFFu); }

// 0x664D50 (thunk 0x402851): the cell at a fine position, null off the map.
bool on_map(const CityGrid* grid, std::int16_t col, std::int16_t row) {
    if (!grid || col < 0 || row < 0) return false;
    return grid->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row)) != nullptr;
}

// One part's move (0x624CE0 for the leader, for +0x2C / +0x30):
// 0x609A90 widens the Pos6 to i16 subs, each sub += (u16)(speed * d) << 2 (@0x624D13-@0x624D45:
// 16-bit imul and shl), 0x609A00 carries a sub read unsigned >= 0x60 into the next cell, and
// 0x606390 narrows it back. Returns whether the cell changed.
bool move_part(BirdPart& p, int speed, int dx, int dy, std::int16_t& old_col,
               std::int16_t& old_row) {
    old_col = p.col;
    old_row = p.row;
    std::int16_t col = p.col, row = p.row;
    auto sx = static_cast<std::int16_t>(p.sub_x + static_cast<std::int16_t>((speed * dx) << 2));
    auto sy = static_cast<std::int16_t>(p.sub_y + static_cast<std::int16_t>((speed * dy) << 2));
    if (static_cast<std::uint16_t>(sx) >= 0x60) {
        const int v = 96 * (col + 200) + sx;
        col = static_cast<std::int16_t>(v / 96 - 200);
        sx = static_cast<std::int16_t>(v % 96);
    }
    if (static_cast<std::uint16_t>(sy) >= 0x60) {
        const int v = 96 * (row + 200) + sy;
        row = static_cast<std::int16_t>(v / 96 - 200);
        sy = static_cast<std::int16_t>(v % 96);
    }
    p.col = col;
    p.row = row;
    p.sub_x = static_cast<std::uint8_t>(sx);
    p.sub_y = static_cast<std::uint8_t>(sy);
    return p.col != old_col || p.row != old_row;
}

// The part init inlined at every 0x780988 site (0x624220, 0x6240C0's own tail): the frame is
// rand(0x245) % the frame count of (model 20, row +0x11 = 0, facing +0x0E = 0).
BirdPart new_part(IRng& rng) {
    BirdPart p;
    p.frame = static_cast<std::uint8_t>(draw(rng) % BirdSystem::kFrames);   // rand(0x245)
    return p;
}

void face(BirdPart& p, int dx, int dy) {
    // 0x624550 @0x6245F6-@0x624611: city+0x94C[3*dx + dy] -> +0x0E, city+0x955[...] -> +0x10.
    p.facing = MovementSystem::facing_from_delta(dx, dy);
    p.facing_flip = MovementSystem::flip_from_delta(dx, dy);
}

}  // namespace

BirdFlock BirdSystem::make(IRng& rng) {
    BirdFlock f;
    f.lead = new_part(rng);   // 0x6240C0: rand(0x245) % n -> +0x0F
    // 0x624220: rand(0x248) % 3. 0: +0x2C; 1: +0x30; 2: +0x2C then +0x30. Each new part's vt+0xC
    // is the null sub 0x4091B0.
    switch (draw(rng) % 3) {
        case 0:
            f.has_a = true;
            f.a = new_part(rng);
            break;
        case 1:
            f.has_b = true;
            f.b = new_part(rng);
            break;
        default:
            f.has_a = true;
            f.a = new_part(rng);
            f.has_b = true;
            f.b = new_part(rng);
            break;
    }
    respawn(f, rng);   // 0x624220's tail: 0x404C69 -> 0x624550
    return f;
}

void BirdSystem::respawn(BirdFlock& f, IRng& rng) {
    // 0x606340 (thunk 0x40253B): the Pos6 at -1 / -1, subs 48 / 48; then.
    const auto col = static_cast<std::int16_t>(draw(rng) % 200);   // rand(0x249)
    const auto row = static_cast<std::int16_t>(draw(rng) % 160);   // rand(0x24A)
    f.dx = (draw(rng) & 1) == 0 ? -1 : 1;   // rand(0x24B)
    f.dy = (draw(rng) & 1) == 0 ? -1 : 1;   // rand(0x24C)
    face(f.lead, f.dx, f.dy);
    f.lead.col = col;   // vt+4 0x7125C0 (SetPos; the cell joins are the recode's view buckets)
    f.lead.row = row;
    f.lead.sub_x = 48;
    f.lead.sub_y = 48;
    // the followers' subs, behind the leader against the flight, on the leader's cell.
    int ax = 0, ay = 0, bx = 0, by = 0;
    if (f.dx == 1) {
        if (f.dy == 1) {
            ax = 40 - draw(rng) % 14;   // rand(0x24D)
            ay = draw(rng) % 8 + 44;    // rand(0x24E)
            bx = draw(rng) % 8 + 44;    // rand(0x24F)
            by = draw(rng) % 14 + 56;   // rand(0x250)
        } else {
            ax = draw(rng) % 8 + 44;    // rand(0x251)
            ay = 40 - draw(rng) % 14;   // rand(0x252)
            bx = 40 - draw(rng) % 14;   // rand(0x253)
            by = draw(rng) % 8 + 44;    // rand(0x254) (v10 = 596)
        }
    } else {
        if (f.dy == 1) {
            ax = draw(rng) % 14 + 56;   // rand(0x255)
            ay = draw(rng) % 8 + 44;    // rand(0x256)
            bx = draw(rng) % 8 + 44;    // rand(0x257)
            by = 40 - draw(rng) % 14;   // rand(0x258)
        } else {
            ax = draw(rng) % 8 + 44;    // rand(0x259)
            ay = draw(rng) % 14 + 56;   // rand(0x25A)
            bx = draw(rng) % 14 + 56;   // rand(0x25B)
            by = draw(rng) % 8 + 44;    // rand(0x25C) (v10 = 604)
        }
    }
    // +0x2C then +0x30, each SetPos then the leader's facings.
    if (f.has_a) {
        f.a.col = col;
        f.a.row = row;
        f.a.sub_x = static_cast<std::uint8_t>(ax);
        f.a.sub_y = static_cast<std::uint8_t>(ay);
        face(f.a, f.dx, f.dy);
    }
    if (f.has_b) {
        f.b.col = col;
        f.b.row = row;
        f.b.sub_x = static_cast<std::uint8_t>(bx);
        f.b.sub_y = static_cast<std::uint8_t>(by);
        face(f.b, f.dx, f.dy);
    }
}

void BirdSystem::wobble(BirdPart& p, int speed, IRng& rng) {
    // 0x624020: frame += speed (a byte), `if (n <= frame) frame %= n`.
    const auto fr = static_cast<std::uint8_t>(p.frame + speed);
    p.frame = kFrames <= fr ? static_cast<std::uint8_t>(fr % kFrames) : fr;
    // +0x1C += +0x20 * speed; then rand(0x246) & 0xF nonzero (15 in 16) re-rolls the step to
    // rand(0x247) % 3 - 1; past +-10 the step turns back (after the roll).
    const std::int32_t w = p.wobble + p.wobble_step * speed;
    p.wobble = w;
    if ((draw(rng) & 0xF) != 0) p.wobble_step = draw(rng) % 3 - 1;
    if (w < -10) p.wobble_step = 1;
    if (w > 10) p.wobble_step = -1;
}

bool BirdSystem::fly(BirdFlock& f, const CityGrid* grid, int speed, IRng& rng) {
    // 0x624CE0. v15 starts at 1; a part clears it when its cell did not change, or when it
    // changed onto a cell of the map (the old cell's vt+0x34 leave, the new one's vt+0x30 join).
    bool gone = true;
    std::int16_t oc = 0, orow = 0;
    wobble(f.lead, speed, rng);   // 0x408C65 on the leader itself
    if (!move_part(f.lead, speed, f.dx, f.dy, oc, orow) || on_map(grid, f.lead.col, f.lead.row))
        gone = false;
    // +0x2C then +0x30: each its own vt+0x30 (0x624020), then the leader's direction.
    for (int k = 0; k < 2; ++k) {
        if (!(k == 0 ? f.has_a : f.has_b)) continue;
        BirdPart& p = k == 0 ? f.a : f.b;
        wobble(p, speed, rng);
        if (!move_part(p, speed, f.dx, f.dy, oc, orow) || on_map(grid, p.col, p.row))
            gone = false;
    }
    if (gone) respawn(f, rng);   // 0x404C69 -> 0x624550
    return gone;
}

void BirdSystem::generate(IRng& rng) {
    // 0x654C50: new(0x34) + 0x404331 -> 0x6240C0, vt+0xC, appended at the tail of
    // the city's list +0xC4 (dword 49, tail 53), fifty times.
    flocks_.clear();
    for (int i = 0; i < kFlocks; ++i) flocks_.push_back(make(rng));
}

void BirdSystem::tick(const CityGrid* grid, int speed, IRng& rng) {
    for (BirdFlock& f : flocks_) (void)fly(f, grid, speed, rng);
}

}  // namespace goc::core
