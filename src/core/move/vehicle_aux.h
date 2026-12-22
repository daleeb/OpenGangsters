// 9d: the per-vehicle animated part ("aux") phase model.
//
// Retail keeps per vehicle a part count byte +0x18 (the type record
// city+0x940 [16*type + 8]), a PHASE byte array *(+0x1C) and a DIRECTION
// byte array *(+0x20), both new'd by the vehicle init 0x610F50 (
// phases 0xFF = -1, directions 0). 0x615240(i) sets dir[i] = +1 (open),
// 0x615260(i) dir[i] = -1 (close), 0x615360(i) tests "fully open"
// (max - phase == 1), 0x6153F0(i) reads the phase (-1 past the count). The
// vehicle update 0x611300 (every kind but 8) steps each part:
// phase += dir; below 0 -> phase -1, dir 0; at or past max -> phase max-1,
// dir 0, where max = byte +2 of the type record's part i entry for the
// vehicle's facing +0x0E (city+0x940 [16*type + 12] -> +8*i + 4 -> +8*facing).
// The iso compose (pass 2) draws part i's phase list only when the
// phase is > 0.
//
// The type records live in the asset layer (Furniture.dat); the app hands
// the per-(type, part, facing) phase counts in (set_vehicle_aux_table).
// Scope: the road vehicles (vans 12, cars 13 / 14) carry the model; the
// rail kinds keep their own draw (their phase writers are unread). The
// phases, directions and door cursor round-trip in the GOCS v56 tail.
//
// THE DOOR-SLOT API (gaptraffic r20; the car-door model a car goal 10 uses). A door is a part
// index i of the car's type record; "past the count" means i >= +0x18 (and here also a car
// whose parts are not set up yet, aux_n == 0xFF). Retail thunks and every caller in the corpus:
//
//   retail     thunk     recode               what it does
//   0x615410   0x403C65  aux_pick_door        the door on the person's side, from the cursor +0x24
//                                             (moves past the pick). Callers 0x4BFEE0, 0x4C5940,
//                                             0x582290, 0x744B60, 0x75ED20: the goal setups that
//                                             store the door in the goal (+0x16) before the walk.
//   0x615140   0x402F54  door_point_615140    the Pos6 a person stands at / is set down at for door
//                                             i (the car's Pos6 + the part offset at the facing,
//                                             normalised); past the count: the car's own Pos6.
//                                             Callers: the pick sites above and every boarding /
//                                             alighting goal (0x425A90, 0x4BF5D0, 0x4C3DD0,
//                                             0x516A70, 0x5815C0, 0x6F22D0, 0x743CE0, 0x75E0E0).
//   0x615240   0x4050FB  aux_open             dir[i] := +1; past the count: nothing.
//   0x615360   0x4077DE  aux_fully_open       max - phase == 1; past the count: true (no wait).
//                                             0x615240 and 0x615360 are called together, every
//                                             tick of the door wait, by 0x425A90, 0x4BF5D0,
//                                             0x4C3DD0, 0x516A70, 0x5815C0, 0x6F22D0, 0x743CE0,
//                                             0x75E0E0.
//   0x615260   0x4085A8  aux_close            dir[i] := -1. Only 0x4BF5D0 / 0x75E0E0 (tags 26 / 27).
//   0x6152B0   0x404192  aux_close_all        every dir := -1 (memset +0x20, +0x18 bytes of 0xFF).
//                                             Only 0x4C3DD0 (L611), 0x5815C0 and
//                                             0x743CE0: the boarding driver hides and
//                                             shuts the car (round 19; driving.cpp Board).
//   0x6153F0   0x408FB7  aux_phase            the phase, -1 past the count. Only the draw 0x5C8F80.
//
// The car does not move while any part is open: 0x611300 L245 waits until every phase is
// 0xFF (vehicle_mover.cpp). Nobody closes a door on alighting, so a door left open by a rider
// who never shut it stays open until the weekly re-seat 0x615B90 (dirs 0, phases 0xFF) or the
// next closer. The door wait itself is core/move/driving.cpp (door_wait: goal-10 phases 1 / 3).
//
// Not part of this model: the vehicle's +0x14C / +0x150 unit arrays (MoverSeatTimer, 12-byte
// units, typeRec[10] per side). Retail never arms a unit: the arming routine 0x617840 (thunk
// 0x403274, side by 0x6179C0) and its helpers 0x617910 / 0x617970 / 0x617B00 are unreferenced
// So 0x611300
// always skips them.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"

namespace goc::core {

struct VehicleAuxTable {
    // max[type][part][facing] = the phase count (type record byte +2).
    std::vector<std::vector<std::vector<std::uint8_t>>> max;
    // off[type][part][facing] = the part's signed offset bytes +0 / +1 (the
    // side tests of 0x615410). Empty for a table built without them.
    struct Off { std::int8_t x = 0, y = 0; };
    std::vector<std::vector<std::vector<Off>>> off;
    bool ready() const { return !max.empty(); }
    Off off_of(std::uint16_t type, std::size_t part, std::uint8_t facing) const {
        if (type >= off.size() || part >= off[type].size()) return {};
        const auto& f = off[type][part];
        return facing < f.size() ? f[facing] : Off{};
    }
    std::size_t facings(std::uint16_t type) const {
        return type < max.size() && !max[type].empty() ? max[type][0].size() : 0;
    }
    std::size_t parts(std::uint16_t type) const {
        return type < max.size() ? max[type].size() : 0;
    }
    int max_of(std::uint16_t type, std::size_t part, std::uint8_t facing) const {
        if (type >= max.size() || part >= max[type].size()) return 0;
        const auto& f = max[type][part];
        return facing < f.size() ? f[facing] : 0;
    }
};

inline bool aux_vehicle(const Entity& e) {
    // 0x611300 L261 returns early only for kinds 9 / 10 and L268 skips only kind 8, so
    // the van (raw tag 12, subtype 0xC, ctor 0x605EB0) steps its door parts like a car.
    return e.kind == EntityKind::Vehicle &&
           (e.raw_tag == 12 || e.raw_tag == 13 || e.raw_tag == 14);
}

// 0x610F50: the count from the type record, phases -1, dirs 0.
inline void aux_init(Entity& e, const VehicleAuxTable& t) {
    const std::size_t n = t.parts(e.sprite_row);
    e.aux_n = static_cast<std::uint8_t>(n < kAuxParts ? n : kAuxParts);
    e.aux_phase.fill(-1);
    e.aux_dir.fill(0);
}

// 0x6153F0: -1 past the count (and before the init).
inline int aux_phase(const Entity& e, std::size_t i) {
    if (e.aux_n == 0xFF || i >= e.aux_n) return -1;
    return e.aux_phase[i];
}
inline void aux_open(Entity& e, std::size_t i) {    // 0x615240
    if (e.aux_n != 0xFF && i < e.aux_n) e.aux_dir[i] = 1;
}
inline void aux_close(Entity& e, std::size_t i) {   // 0x615260
    if (e.aux_n != 0xFF && i < e.aux_n) e.aux_dir[i] = -1;
}
// 0x6152B0 (thunk 0x404192): every part's direction := -1 (memset +0x20, +0x18 bytes of 0xFF).
inline void aux_close_all(Entity& e) {
    if (e.aux_n == 0xFF) return;
    for (std::size_t i = 0; i < e.aux_n && i < e.aux_dir.size(); ++i) e.aux_dir[i] = -1;
}
// 0x615360: past the count reads true.
inline bool aux_fully_open(const Entity& e, std::size_t i, const VehicleAuxTable& t) {
    if (e.aux_n == 0xFF || i >= e.aux_n) return true;
    return t.max_of(e.sprite_row, i, e.facing) - e.aux_phase[i] == 1;
}

// A: the heading +0x4A of a road vehicle. Retail derives the facing from it (0x606050 /
// 0x5FA320 after the step; 0x605FE0 / 0x606100 / 0x5FA3D0 at init / re-seat):
// facing +0x0E = (heading + (s8)+0x4B) mod n, n = the type record's byte 0. The recode's movers write
// the facing directly and the +0x4B offset is held in Entity::heading_off, so the heading is the
// facing taken back through the offset (CHOICE: derived, not stored; the same value, retail's
// stored byte is the source of both until the VehicleScript player 0x613DC0 writes it).
inline std::uint8_t vehicle_heading(const Entity& e, std::size_t n) {
    if (n == 0) n = 16;
    const int off = static_cast<int>(e.heading_off) % static_cast<int>(n);
    return static_cast<std::uint8_t>((static_cast<int>(e.facing) - off + static_cast<int>(n)) %
                                     static_cast<int>(n));
}

// 0x615410: the part on the person's side of the car, scanning from the
// door cursor +0x24 (which then moves past the pick). The side axis is x
// when the heading +0x4A is 0 or half the type record's byte 0 (n >> 1), else y; the
// part offsets are read at the facing +0x0E.
inline std::uint8_t aux_pick_door(Entity& car, const Entity& person,
                                  const VehicleAuxTable& t) {
    if (car.aux_n == 0xFF) aux_init(car, t);
    const std::uint8_t n = car.aux_n;
    if (n == 0) {
        car.aux_cursor = 0;
        return 0;
    }
    const std::size_t nf = t.facings(car.sprite_row);
    const std::size_t half = (nf == 0 ? 16 : nf) / 2;
    const std::uint8_t heading = vehicle_heading(car, nf);
    const bool x_axis = heading == 0 || heading == half;
    const int dx = 96 * (static_cast<int>(person.fine_col) - car.fine_col) -
                   car.sub_x + person.sub_x;
    const int dy = 96 * (static_cast<int>(person.fine_row) - car.fine_row) -
                   car.sub_y + person.sub_y;
    const int side = x_axis ? dx : dy;
    for (std::uint8_t k = 0; k < n; ++k) {
        const std::uint8_t i = car.aux_cursor;
        car.aux_cursor = static_cast<std::uint8_t>((i + 1) % n);
        const auto o = t.off_of(car.sprite_row, i, car.facing);
        const int b = x_axis ? o.x : o.y;
        if (side >= 0 ? b > 0 : b < 0) return i;
    }
    // No part on that side: LABEL_10 returns the cursor after one more step.
    car.aux_cursor = static_cast<std::uint8_t>((car.aux_cursor + 1) % n);
    return car.aux_cursor;
}

// B: 0x615140, the point a person is set down at when he alights through door
// `door`: the car's Pos6, plus (when door < count) the part's offset bytes +0 / +1 at the car's
// facing +0x0E added to the subs, then 0x609170 normalises each axis:
// x = (96 * (x + 200) + sub) / 96 - 200, sub = (96 * (x + 200) + sub) % 96. A door at or past the
// count (or 0xFF, no door picked) leaves the Pos6 as the car's.
struct DoorPoint {
    int col = 0, row = 0, sub_x = 0, sub_y = 0;
};
inline DoorPoint door_point_615140(const Entity& car, std::size_t door,
                                   const VehicleAuxTable& t) {
    DoorPoint o{car.fine_col, car.fine_row, car.sub_x, car.sub_y};
    if (car.aux_n == 0xFF || door >= car.aux_n) return o;
    const auto off = t.off_of(car.sprite_row, door, car.facing);
    const auto norm = [](int cell, int sub, int& cell_out, int& sub_out) {
        const int total = 96 * (cell + 200) + sub;
        cell_out = total / 96 - 200;
        sub_out = total % 96;
    };
    norm(car.fine_col, car.sub_x + off.x, o.col, o.sub_x);
    norm(car.fine_row, car.sub_y + off.y, o.row, o.sub_y);
    return o;
}

// 0x615B90: the weekly re-seat closes every part.
inline void aux_reseat(Entity& e, const VehicleAuxTable& t) { aux_init(e, t); }

// 0x611300, one vehicle update.
inline void aux_step(Entity& e, const VehicleAuxTable& t) {
    if (e.aux_n == 0xFF) aux_init(e, t);
    for (std::size_t i = 0; i < e.aux_n; ++i) {
        const int ph = e.aux_phase[i] + e.aux_dir[i];
        if (static_cast<std::int8_t>(ph) < 0) {
            e.aux_dir[i] = 0;
            e.aux_phase[i] = -1;
            continue;
        }
        e.aux_phase[i] = static_cast<std::int8_t>(ph);
        const int mx = t.max_of(e.sprite_row, i, e.facing);
        if (mx <= ph) {
            e.aux_phase[i] = static_cast<std::int8_t>(mx - 1);
            e.aux_dir[i] = 0;
        }
    }
}

}  // namespace goc::core
