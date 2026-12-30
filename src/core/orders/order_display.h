#pragma once

#include "core/orders/orders.h"

namespace goc::core {

// Two internal goals share the Move opcode. A street Move has Copy80 alone,
// a booked Move has Report alone. Keep those destinations visible.
inline bool team_trip(const Order& o) {
    constexpr auto meeting = kOrderReport | kOrderCopy80;
    return o.kind == OrderKind::GoTo &&
           ((o.flags & (kOrderMeetWalk | kOrderMeetStop | kOrderHandedBack)) != 0 ||
            (o.flags & (meeting | kOrderNoDistract)) == meeting);
}

inline bool internal_move(const Order& o, bool held) {
    return o.kind == OrderKind::GoTo && (held || team_trip(o) || (o.flags & kOrderAutoIssued) != 0);
}

}  // namespace goc::core
