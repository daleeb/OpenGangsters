// The Employed Police officer card on the accountant page (report 721,
// Police on Payroll) and the lawyer page (report 724, Employed Police).
//
// Retail: a person pick on the Clipboard while page 7 shows report 2, or page 8 report 5
// (0x5B85F0), runs only 0x51F1A0 on that officer: it builds the card's four text rows
// (forename vt+0x70(15), surname vt+0x74(15), "$" his node's fee 0x75D950 and "$" the payroll
// total 0x75DA00, both through 0x6A3C50), takes his face (0x53F130), stores the name rows' state
// (person 0x5A2AB0(g) - 64 > 0x5A42B0(g), g = the local gang game+0x505) and sets book +14559.
// The page draws (0x4747C0 0x475570) put, while +14559, the backdrop
// +556, the face at +562 / +564, the frame +566, the rows +572 / +592 (by that state) /
// +612 / +632 and the button +652 (state +5208). The button 'm' (0x5E84B0 press, 0x5E8BA0 /
// 0x5E9640 release) runs 0x686B90: the single-player arm 0x686CA0 lets him go (0x75D6E0 on the
// attorney +14596), hides the card (0x5207B0(0)), rebuilds the Clipboard and either shows the
// list again or closes it and ends the report (+5324 = -1).
#pragma once

#include <cstddef>
#include <functional>

#include "game/ui/book/book_page.h"

namespace goc::assets {
struct Sprite;
}

namespace goc::game::ui::book {

// The record id of the card's button (0x591250 / 0x591450 hit, record +652 id 0x6D) and its
// Tooltips.dat caption row (record help / tip 233, minus one).
inline constexpr int kPayCardDismissId = 'm';
inline constexpr int kPayCardDismissCap = 232;

// 0x5B85F0: whether a Clipboard person pick goes to the officer card (left page 7 with
// report 2 open, or left page 8 with report 5).
bool payroll_card_route(const BookState& st);
// 0x51F1A0: fill and show the card for `officer` (entity index).
void payroll_card_show(const BookContext& bx, std::size_t officer);
// 0x5207B0(0) / 0x5207F0 case 2 / 0x6C7A90 case 5: hide it.
void payroll_card_hide(BookState& st);
// 0x686B90 -> 0x686CA0 (single player): the dismiss.
void payroll_card_dismiss(const BookContext& bx);
// The button's widget (0x591250 / 0x591450 test it while +14559).
void payroll_card_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl);
// The card (0x4747C0 0x475570). `portrait` = the book's face cache.
void payroll_card_draw(const BookContext& bx, const BookPaint& p,
                       const std::function<const assets::Sprite*(std::size_t)>& portrait);
// The button's caption row when the pointer is over it, else -1.
int payroll_card_caption(const BookContext& bx, const PageSpace& ps, float mx, float my);

}  // namespace goc::game::ui::book
