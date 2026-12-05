// (user ruling 2026-11-30): retail's fast-forward input lock. At speed byte >= 5
// (the recode's 8X and 10X) with no pause (city+0x14E4):
//   * the window manager 0x62D850 draws no pointer: @0x62E0F3 the cursor frame becomes -1
//     unless dword_80C9E0 is set (0x62ECA0's flag: 1 while the management book is up -
//     0x738AA0 @0x738BBF sets it, 0x738C50 @0x738CD4 clears it);
//   * the three city views return before their whole mouse block - the type-2 street /
//     person window 0x709380 L591 (@0x709F75), the type-0 City Plan 0x4EC770 L151 and the
//     type-1 Rooftop 0x754E30 L406: their client presses, strip presses (100-131), message
//     buttons (408-412), Order Box (413-418), close box, drag box and lit faces. Their keys
//     (above those gates) keep working, as do every other window (the clock 0x74DF90, the
//     squad watch windows 0x4A97F0, the reader, the business popup, the book) and the
//     window manager's own work (frame drags, raises, tooltips, the LMB+RMB slam to 1X).
#pragma once

#include "core/tick/scheduler.h"

namespace goc::game::ui {

// `speed >= 5 && !paused`, the test all four retail sites share.
inline bool fast_forward_input_lock(const core::Scheduler& s) {
    return !s.paused() && core::Scheduler::speed_multiplier(s.speed_level()) >= 5;
}

// 0x62D850 @0x62E0F3: the pointer is hidden under the lock unless the book (dword_80C9E0)
// is up.
inline bool fast_forward_pointer_hidden(const core::Scheduler& s, bool book_open) {
    return fast_forward_input_lock(s) && !book_open;
}

// 0x62D850 draws the pointer only inside `if (dword_80C3D8)`, the cursor
// enable 0x62E510 sets: the rotate pivot press clears it (0x709380 @0x70A17F-0x70A19A,
// `xor ecx, ecx` / call) and the glide's arrival 0x707EB0 @0x707F8F (or the numpad-5 abort
// @0x707ECA) sets it again. So the pointer is hidden for the whole glide; the speed rule
// above sits inside the same block. `cursor_enabled` = !gliding(pick).
inline bool street_pointer_drawn(bool cursor_enabled, const core::Scheduler& s, bool book_open) {
    return cursor_enabled && !fast_forward_pointer_hidden(s, book_open);
}

}  // namespace goc::game::ui
