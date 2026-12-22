// The Intelligence pips of a staff card (retail records +260 / +290, +240 / +270).
// 0x4766B0 (the Resources left page, targets 1 and 2), 0x4747C0 (the accountant's
// own left page) and 0x475570 (the lawyer's) draw the same records: count =
// T[person +0x80 >> 4] (0x6004C0 / 0x600940), `count >> 1` full pips (LieutLeft1 fr3) at
// {119 + 16 k, 110} (800: {147 + 19 k, 139}) and, when the count is odd, one half pip (fr4)
// on the next berth.
#pragma once

#include <cstddef>
#include <optional>

#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_paint.h"

namespace goc::game::ui::book {

inline void draw_int_pips(const BookPaint& p, const std::optional<assets::SpriteBank>& ll1,
                          int intelligence) {
    constexpr B kPip0{119, 110, 147, 139};
    constexpr int kPitch6 = 16, kPitch8 = 19;
    const PageSpace& ps = p.ps;
    const int pips = kAcctIntPips[static_cast<std::size_t>((intelligence >> 4) & 15)];
    const auto at = [&](int k, std::size_t fr) {
        const int wx = ps.hi ? ps.ox + static_cast<int>((kPip0.x8 + kPitch8 * k) * ps.s)
                             : ps.X(kPip0.x6 + kPitch6 * k);
        p.put_at(ll1, fr, wx, ps.BY(kPip0), false);
    };
    for (int k = 0; k < (pips >> 1); ++k) at(k, 3);
    if (pips & 1) at(pips >> 1, 4);
}

}  // namespace goc::game::ui::book
