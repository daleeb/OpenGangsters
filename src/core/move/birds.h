#pragma once
// (lane civilians round 4): the 50 bird flocks of the city's list +0xC4.
//
// Retail classes (gangsters.exe):
//  * the flock, 0x34 bytes, vtable 0x7809C8 (ctor 0x6240C0, reached by the thunk 0x404331):
//    the 0x24-byte part below plus +0x24 / +0x28 the flight direction (dx, dy: -1 or 1 each),
//    +0x2C / +0x30 two optional follower parts. vt+0xC = 0x408F44 -> 0x624220 (the parts),
//    vt+0x30 = 0x405682 -> 0x624CE0 (the flight), vt+4 = 0x401F41 -> 0x7125C0 (SetPos).
//  * the part, 0x24 bytes, vtable 0x780988 (the same init inlined at each site; ctor 0x623CF0):
//    +4 the Pos6 {i16 col, i16 row, u8 sub x, u8 sub y}, +0x0A class 6, +0x0C model word 20,
//    +0x0E facing, +0x0F frame, +0x10 the flipped facing, +0x11 model row (0), +0x18 a chained
//    part (0 in every ctor), +0x1C the wobble, +0x20 its step (1 at the ctor). vt+0xC =
//    0x4091B0 (a null sub), vt+0x30 = 0x408C65 -> 0x624020 (the wobble).
// The vtable words were read from the exe's .rdata (0x780988 / 0x7809C8).
//
// The flight runs in the heavy branch of Game_tick 0x663EF0 (@0x66431A: city+0x86F8 set), first,
// over the list from its head (@0x66432A-@0x664362, vt+0x30). Every draw is on the main stream.

#include <cstdint>
#include <vector>

namespace goc::core {

class CityGrid;
class IRng;

struct BirdPart {
    std::int16_t col = -1;          // +4  (0x606340: -1 / -1, subs 48 / 48)
    std::int16_t row = -1;          // +6
    std::uint8_t sub_x = 48;        // +8
    std::uint8_t sub_y = 48;        // +9
    std::uint8_t facing = 0;        // +0x0E (city+0x94C table)
    std::uint8_t frame = 0;         // +0x0F
    std::uint8_t facing_flip = 0;   // +0x10 (city+0x955 table)
    std::uint8_t model_row = 0;     // +0x11
    std::int32_t wobble = 0;        // +0x1C (the draw adds it to y)
    std::int32_t wobble_step = 1;   // +0x20
};

struct BirdFlock {
    BirdPart lead;
    std::int32_t dx = 0;   // +0x24
    std::int32_t dy = 0;   // +0x28
    bool has_a = false;    // +0x2C
    bool has_b = false;    // +0x30
    BirdPart a;
    BirdPart b;
};

class BirdSystem {
public:
    static constexpr int kFlocks = 50;   // 0x654C50 L911: `if (v249 >= 50)`
    static constexpr int kModel = 20;    // +0x0C (0x6240C0 `word +0xC = 20`; map+0x940 record 20)
    // VehicleAndStreetFurnitureSprites(.dat / 2.dat) record 20: one model row, 8 facings, 8 parts
    // in every facing, so the frame count 0x6240C0 / 0x624020 read
    // from map+0x940 (+0x144 -> [8*row + 4] -> [12*facing]) is 8 for every bird.
    static constexpr int kFrames = 8;

    // 0x6240C0 (the flock's ctor: frame = rand(0x245) % n), then vt+0xC 0x624220: rand(0x248) % 3
    // picks the followers (0: +0x2C, 1: +0x30, 2: both, each with its own rand(0x245) frame),
    // then 0x624550 places the flock.
    static BirdFlock make(IRng& rng);
    // 0x624550: the leader at (rand(0x249) % 200, rand(0x24A) % 160) subs 48 / 48, dx / dy from
    // rand(0x24B) & 1 / rand(0x24C) & 1 (0 -> -1), the facings from city+0x94C / +0x955, then
    // four draws place the followers on the leader's cell (draws taken with or without them).
    static void respawn(BirdFlock& f, IRng& rng);
    // 0x624020 on one part (`speed` = city+0x16D8).
    static void wobble(BirdPart& p, int speed, IRng& rng);
    // 0x624CE0 on one flock; true when it was re-placed (every part left the map at once).
    static bool fly(BirdFlock& f, const CityGrid* grid, int speed, IRng& rng);

    void clear() { flocks_.clear(); }
    std::vector<BirdFlock>& flocks() { return flocks_; }
    const std::vector<BirdFlock>& flocks() const { return flocks_; }
    // 0x50 generated flocks in list order (0x654C50).
    void generate(IRng& rng);
    // The heavy branch's walk (0x663EF0 @0x66432A-@0x664362).
    void tick(const CityGrid* grid, int speed, IRng& rng);

private:
    std::vector<BirdFlock> flocks_;
};

}  // namespace goc::core
