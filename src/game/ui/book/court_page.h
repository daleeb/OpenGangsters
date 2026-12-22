// Right page 8, the lawyer's Most Wanted report
// (0x475DA0; Reports strip id 719 -> setMode(0,8)). Read-only: the cards
// take no clicks. The crime-type strip 743-753 is the lawyer page's (it
// rides the right pass over whatever right page is up).
#pragma once

#include <cstddef>
#include <functional>
#include <vector>

#include "game/ui/book/book_page.h"
#include "game/ui/book/piece_hit.h"

namespace goc::game::ui::book {

// (LAY-5): 0x475DA0 L26 draws the page corner, record +200 of the right-page-8 table
// (0x7A8770 + 200 / 0x7AD460 + 200): LieutLeft fr62 at 640 (578,40) / 800 (718,48), id 145, help /
// tip 160 (Tooltips + Help row 159 "Close Page"); tested by 0x58F100 whenever the right
// page is 8, whether or not a report is open.
inline constexpr B kBMwCorner{578, 40, 718, 48};
inline constexpr int kMwCornerId = 145;
inline PieceHit mw_corner_piece(const AppAssets& a, const PageSpace& ps) {
    return piece_hit(ps, book_bank(a, ps.hi, a.mg_ll), kBMwCorner, 62, PageRect{578, 40, 22, 21});
}

// 0x7A8770 / 0x7AD460 +266 / +286 / +306 + 84i: the three text rows of each Most Wanted slot (forename,
// nickname, surname) with their widths on the 640 / 800 rungs. Only the 640 slot-1 surname breaks
// the 69-px pitch (159).
struct WantedRow {
    B b;
    short w6, w8;
};
inline constexpr WantedRow kWantedText[6][3] = {
    {{{460, 58, 569, 69}, 114, 146}, {{460, 73, 569, 88}, 114, 146}, {{460, 89, 569, 108}, 114, 146}},
    {{{460, 127, 569, 155}, 114, 146}, {{460, 142, 569, 174}, 114, 146}, {{460, 159, 569, 194}, 114, 146}},
    {{{460, 196, 569, 241}, 114, 146}, {{460, 211, 569, 260}, 114, 146}, {{460, 227, 569, 280}, 114, 146}},
    {{{460, 265, 569, 327}, 133, 146}, {{460, 280, 569, 346}, 133, 146}, {{460, 296, 569, 366}, 114, 146}},
    {{{460, 334, 569, 413}, 141, 146}, {{460, 349, 569, 432}, 114, 146}, {{460, 365, 569, 452}, 114, 146}},
    {{{460, 403, 569, 499}, 133, 146}, {{460, 418, 569, 518}, 133, 146}, {{460, 434, 569, 538}, 114, 146}}};

class CourtPage {
public:
    explicit CourtPage(const BookContext& bx) : bx_(bx) {}

    // The card persons (entity indices, at most six).
    std::vector<std::size_t> most_wanted() const;

    // The cards are a read-only report; the page corner (145) is the only record.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p) const;
    // The card portraits (0x6C7390 -> 0x53F130, drawn by 0x475DA0 via 0x53E610).
    void set_portrait(std::function<const assets::Sprite*(std::size_t)> f) {
        portrait_ = std::move(f);
    }

private:
    const BookContext& bx_;
    std::function<const assets::Sprite*(std::size_t)> portrait_;
};

}  // namespace goc::game::ui::book
