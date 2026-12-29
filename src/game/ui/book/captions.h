// The help captions of the planning book's controls.
//
// Every button and strip record of the book tables (0x7A5AC0.. at 640, 0x7AA7B0.. at 800) carries a tooltip id (record
// +12 / +14). The hit tests write it with the tip's anchor before they look at the control's state: a button through
// 0x62A6C0 (x + 5, y - 10), a strip through 0x62A940 / 0x62ACA0 by its offsets table. Tooltips.dat row = the id - 1.
#pragma once

namespace goc::game::ui::book {

struct BookState;

// Where the tip hangs: tables 0..10 of 0x62ACA0's switch.
enum class TipAt { Button, RightOf, LeftOf, Tab };

struct Caption {
    int row = -1;   // Tooltips.dat row; -1 = the control has none
    TipAt at = TipAt::Button;
    int x6 = 0, x8 = 0;   // LeftOf: the tip's x on the 640 / 800 page
};

// The caption of control `id` of the left or the right page as it stands.
Caption left_caption(const BookState& st, int id);
Caption right_caption(const BookState& st, int id);

}  // namespace goc::game::ui::book
