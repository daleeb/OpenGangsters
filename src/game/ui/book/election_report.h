// The lawyer's Election Campaign report (Reports tab 722, 0x6C91A0): who stands for mayor and what share of the
// city each of them has. It fills both pages: the candidates 1 and 2 under the lawyer's card (0x475570 from
// 0x475AF0), 3 to 6 on right page 8 (0x475DA0 from 0x476267). A reading page: 0x591450 and 0x58F100 test none of
// its pieces but the page corner, so the candidates have neither a click nor a caption.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "core/entity/entity.h"
#include "game/ui/book/book_page.h"
#include "game/ui/book_layout.h"

namespace goc::core { class World; }

namespace goc::game::ui::book {

class BookPaint;

// One candidate. `place` is his place on the two pages, 1 to 6.
struct ElectionRow {
    int place = 0;
    int slot = 0;                  // his place in the race record (0x4BC170): 1, 2 the officials, 3.. the gangs
    std::size_t ent = SIZE_MAX;    // whose portrait; SIZE_MAX: the city's first mayor, who has no entity
    std::string name;
    assets::Rgba ink{};
    std::int32_t share = 0;        // the record's stored share (0x4BC1C0), percent; opening the report counts nothing
};

// What one of the six places draws, for the 640 and the 800 screen: the tables 0x7A81F8 / 0x7ACEE8, 0x46 bytes a place,
// the names from +0x292 on. The name of place 5 stands 4 higher than the others on the 800 screen, in the original too.
struct ElectionPlace {
    B portrait, head, side, foot;   // the person; LawyerLeftScreen1 fr1, fr2, fr5
    B share;                        // the digits (fr6 on), centred in 64 x 11 / 64 x 21
    B name;                         // 168 / 212 wide
};
inline constexpr int kElectionPlaces = 6;
inline constexpr ElectionPlace kElectionPlace[kElectionPlaces] = {
    {{119, 214, 151, 323}, {78, 207, 100, 311}, {179, 207, 227, 311}, {50, 281, 67, 404}, {123, 201, 159, 306}, {67, 287, 86, 408}},
    {{119, 319, 151, 448}, {78, 309, 100, 436}, {179, 309, 227, 436}, {50, 383, 67, 529}, {123, 305, 159, 431}, {67, 389, 86, 533}},
    {{437, 59, 546, 73}, {396, 49, 495, 61}, {497, 49, 622, 61}, {368, 123, 462, 154}, {441, 45, 554, 56}, {385, 129, 481, 158}},
    {{437, 161, 546, 198}, {396, 151, 495, 186}, {497, 151, 622, 186}, {368, 225, 462, 279}, {441, 147, 554, 181}, {385, 231, 481, 283}},
    {{437, 263, 546, 323}, {396, 253, 495, 311}, {497, 253, 622, 311}, {368, 327, 462, 404}, {441, 249, 554, 306}, {385, 333, 481, 404}},
    {{437, 365, 546, 448}, {396, 355, 495, 436}, {497, 355, 622, 436}, {368, 429, 462, 529}, {441, 351, 554, 431}, {385, 435, 481, 533}},
};

// Who stands on the pages now, by place. Empty without a race.
std::vector<ElectionRow> election_rows(const BookContext& bx);
// The candidates of one page: `left` 1 and 2, else 3 to 6.
void draw_election_report(const BookContext& bx, const BookPaint& p, bool left);

}  // namespace goc::game::ui::book
