// B-KITCHEN-BUILDERS / (lane simrest round 8, GOCS v276 placeholder): the M occupier
// record a soup kitchen makes for itself.
//
// 0x55E8B0(cell, sub) (055/0055E8B0.txt, @0x55E90C-@0x55EB4C), for sub 0 only (the soup
// kitchen; a church is 1, the orphanage 2):
//   new(0x54) 0x40166D = the M ctor 0x5A1580 (class byte +0x0A := 15, the +0x20 channel, the
//   +0x24 marks and the +0x28 flags zeroed, +0x40 := -1), vt+12 = 0x4095A7 -> the keeper init
//   0x5A2CD0 (Mobile_init2: person_init.h's mobile_init2_5A2CD0), vt+0xAC(this, record) = the
//   cell's occupier install (the class-15 arm of 0x525710), and a unique append on the city list
//   +0x27C.
// The recode keeps no object for a tag-15 occupier: the record is the cell's `occupied` bit and its
// occupier bytes (Cell::occ_hostility / occ_fear / occ_crime / occ_tip_marks / occ_bribed), the
// shop keepers' form. What the init rolls and the recode keeps: the four owner pairs (+0x18[k]
// hostility, +0x1C[k] fear), the look tick +0x44 (Cell::occ_phase, round 13) and who he is (Cell::occ_who: the
// gender, the ethnic group, the two names, the face, the +0x40 id from the caller's counter, city+0x16F4), which the
// street window shows.
#pragma once

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/person_init.h"

namespace goc::core {

// The make of the keeper (draws and bytes). The +0x20 baseline (vt+0x78 at Pos (-1, -1) = block
// (0, 0), 0x5A2CD0) is the caller's: it needs the grid's keeper_crime_base and the
// gangs' existence (keeper_attitudes.h keeper_crime_baseline).
// `serial` = the keepers' tick count at the make (WitnessSystem::serial(); 0 at generation): the +0x44 byte
// the init rolled is kept as Cell::occ_phase = byte - serial (0x5A40A0 then steps it once per tick).
inline void make_kitchen_keeper_55E8B0(Cell& c, PersonInitCtx& ctx, std::uint64_t serial = 0) {
    Entity k;
    k.kind = EntityKind::Person;
    k.raw_tag = 15;   // 0x5A1580 @0x5A15FF: +0x0A := 15
    mobile_init2_5A2CD0(k, ctx);
    c.occupied = 1;
    c.occ_phase = static_cast<std::uint8_t>(k.look_tick - serial);   // rand(0x1B9) -> +0x44
    c.occ_phase_set = 1;
    c.occ_who = {k.id, k.face_bits, k.ethnic, k.first_name, k.second_name, k.gender};
    for (std::size_t g = 0; g < kMaxGangs; ++g) {
        c.occ_hostility[g] = k.attitude_hostility[g];
        c.occ_fear[g] = k.attitude_fear[g];
        c.occ_crime[g] = 0;   // 0x5A1580; the caller seeds the baseline
    }
    c.occ_tip_marks = 0;   // 0x5A1580: +0x24 bits 20..23
    c.occ_bribed = 0;      // 0x5A1580: +0x24 bits 16..19
    c.occ_juror_mark = 0;  // 0x5A1580: +0x24 bits 24..26
}

}  // namespace goc::core
