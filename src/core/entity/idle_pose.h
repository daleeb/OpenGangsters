// 0x5E0560 (thunk 0x405998), the idle pick of the Stop goal: what a standing person does next each time his
// pose has run out (0x5D2740 case 1 at frame 0). Everybody without another goal stands on such a Stop: the
// police (0x516A70 L338), the F.B.I. (0x425A90), a gang's hoods and lieutenants (0x6F22D0 L4066).
#pragma once

#include <cstdint>

namespace goc::core {

struct IdlePose {
    std::uint8_t anim_set = 0;   // +0x58
    std::uint8_t action = 2;     // +0x59's column, +0x11
};

// `variant` = +0x60 (the row's low two bits), `kerb` = +0x64 bit 0. `draw()` = one roll, taken as retail takes it
// (0x2CA / 0x2CB / 0x2CC). False: a man down or getting up (20 / 19) keeps his pose.
template <class Draw>
bool idle_pick(IdlePose& p, int variant, bool kerb, std::uint32_t id, Draw&& draw) {
    if (p.action == 20 || p.action == 19) return false;
    if (p.anim_set == 8) {   // the newspaper: out, then turn and read
        const std::uint8_t was = p.action;
        if (was == 6) p.action = 7;
        else if ((draw() & 7u) != 0) p.action = was != 7 ? 7 : 8;
    } else if (variant == 0) {
        const std::uint32_t r = draw() & 0x3Fu;
        if (r == 0) p.action = (id & 3u) != 0 ? 5 : 4;
        else p.action = r >= 10 ? 2 : 5;
    } else if (variant == 3) {
        p.action = kerb ? 2 : 6;
        if (!kerb) p.anim_set = 8;
    } else {
        p.action = (draw() & 0x3Fu) != 0 ? 2 : 5;
    }
    return true;
}

}  // namespace goc::core
