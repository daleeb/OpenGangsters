// (lane teamsched): the team schedule, retail's per-team row table.
//
// 0x48FF60 (the weekly commit, thunk 0x407ED7; callers the human weekly 0x6D6860 and the AI
// planner 0x6D4690) leaves each team (0x284, class 31) with a row table at +0x248 (count
// +0x240) of 24-byte rows: +0 the row's man, +4 the 24 start slots (dword_7C4750 = 24), each
// a pointer to one of the team's schedule records (0x74, vtable off_77EA04, the compiled list
// +0x258), +8 the row's current record, +12 the row state. 0x496310 (thunk 0x404877) hands
// out one record per row group (0x4C8BB0 appends it to the group head's order list); the team
// tick 0x496DF0 runs it again whenever the team's byte +0x179 is set and clears it.
// Writers of +0x179: the hand-back 0x495770 (@0x4959BC), the orderless arm of 0x4C3DD0
// (@0x4C4D33) and the waiting Guard 0x4CB0C0 (@0x4CB2E1).
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/sim/meetings.h"

namespace goc::core {

// Row states (+12), as 0x496310 / 0x495770 write them.
enum : std::uint8_t {
    kRowOpen = 0,      // the row's man has no order (or his record came back): hand his next
    kRowWaiting = 1,   // he was handed the waiting GoTo (0x496310 fL752)
    kRowGathered = 2,  // the waiting GoTo came back (0x495770 fL185-fL187): Guard, wait for the rest
    kRowHanded = 3,    // his group's record (or the Return-to-Base) is out
};

inline constexpr int kTeamSlots = 24;   // dword_7C4750

struct TeamRow {
    std::uint32_t man1 = 0;                  // +0 (0 = the pick failed: the row is skipped)
    std::array<std::int16_t, kTeamSlots> slot{};   // +4: record index + 1, 0 = empty
    std::uint8_t state = kRowOpen;           // +12
    std::uint32_t car1 = 0;                  // +20: the row's car, entity index + 1
};

struct TeamRecord {
    CapturedOrder c;           // the record (0x74); c.order.serial stands for its id (+6)
    // The rows the record spans (0 = its crew, +17). The AI's records span their own row only:
    // their other men are taken off the team pool at the commit (0x48FF60
    // @0x491334-@0x491362,)
    // and ride with the record as `seats`.
    std::uint8_t rows = 0;
    std::vector<std::uint32_t> seats;
    bool handed = false;       // +84 (0x496310 fL671 / fL626)
    bool done = false;         // +80 (0x495770 fL154)
};

struct TeamSchedule {
    int gang = -1;
    std::uint32_t head1 = 0;          // the team record (class 31)
    std::vector<TeamRow> rows;        // +0x248
    std::vector<TeamRecord> recs;     // +0x258
    bool want_handout = false;        // +0x179
};

}  // namespace goc::core
