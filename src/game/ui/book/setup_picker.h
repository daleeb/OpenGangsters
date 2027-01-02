// U9: Set Up Business's type picker, the second rolodex list of
// the orders panel (panel +13296.. sub-object and +13356.. list fields; open /
// close 0x5424B0, lists 0x541280 -> 0x541400 count / 0x541510 fill, category
// 0x5419F0, rows 0x541FA0, press 0x5423C0, keys / hover 0x5420B0, the pick
// 0x542540 -> 0x541F70 into +12624 / +12628; draw 0x473A70 and hit 0x590D40 on
// the Clipboard's table +5088 records +0 / +6 / +444 / +474 / +488 / +514).
//
// Pure data and the picker's state machine; the gang page lays out, draws and
// presses it, the map page stages the site (setup_site_ok over the phase's
// masks, game/setup_cover.h).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "game/setup_cover.h"
#include "game/ui/book/edit_line.h"

namespace goc::data {
struct EconState;
class EconomicsTable;
}  // namespace goc::data
namespace goc::core {
class World;
}

namespace goc::game::ui::book {

// One row of a list (0x541510's 12-byte entry: the record's name, the type
// index +4, the mode +8 (the order's +68: 3 legal, 6 warehouse, 9 residential,
// 7 charity, 2 illegal) and the record's size class +9 (rec +64; 1 for the
// illegal rows), which picks the site mask in 0x542540).
struct SetupRow {
    std::string name;
    int kind = 0;
    int mode = 3;
    int size = 1;
};

inline constexpr int kSetupCats = 5;          // tabs 792-796 (strip count 5)
inline constexpr int kSetupRows = 11;         // rows 176-186
inline constexpr int kSetupCatId0 = 792;      // the +444 strip's id base
inline constexpr int kSetupUpId = 174, kSetupDownId = 175;
inline constexpr int kSetupRowId0 = 176;

// 0x541400 / 0x541510 for the panel's +12616 (the size cap) and +12620 (the
// illegal list's gate): list 0 the Commercial group, list 1 the Industrial
// group less types 124 and 139 plus the Warehouse group's first row (mode 6,
// kind 0), list 2 the Interactive-residential group (mode 9, kind relative to
// the group), list 3 the Charity group's first row (mode 7, kind 0), list 4
// the 15 illegal types (mode 2) when +12620 is set. A legal row shows when its
// size class is at most the cap.
std::array<std::vector<SetupRow>, kSetupCats> setup_lists(const data::EconState& st,
                                                          const data::EconomicsTable* names,
                                                          int size_cap, bool illegal);

// U12: +12616 / +12620 are HUD+0x3148 / +0x314C, written once
// per planning-HUD build by 0x5AB220 (0x5AB46D-0x5AB4F4): the size cap 1 / 3
// / 8 / 9 from the non-empty site masks (else 0) and the illegal byte = the
// block-centre mask non-empty (game/setup_cover.h StripCover). They replace
// U9's CHOICE (every size, the illegal list always).

// GAPUI: the picker's own edit box (+13448; 0x5424B0(1) makes it from the Clipboard's record +502, so it
// sits where the Clipboard's search box does, same capacity: 18 / 24). The text is what 0x541B90 searches.
struct SetupBox {
    std::string text;
    std::size_t caret = 0;
    bool focus = false;             // +272 / dword_7B3B80: taken at the open only when no edit has it
    std::uint32_t blink_ms = 500;   // +312 (the deadline on the book clock)
    bool caret_on = false;          // +316
    bool held = false;              // +148 == 9: the button is still down after a press on the box
};

struct SetupPicker {
    bool open = false;                                 // +13356
    SetupBox box;                                      // +13448
    int cat = -1;                                      // +13360
    std::array<std::uint8_t, kSetupCats> cat_state{};  // +13364: 0 / 1 lit / 2 off
    std::array<std::vector<SetupRow>, kSetupCats> lists;
    int scroll = 0;                                    // +13436
    int sel = -1;                                      // +13440 (-1: +13452 clear)
    int sel_raw = 0;                                   // +13440 as retail keeps it with +13452 clear
    // The staged type (+12624 kind / +12628 mode); kind -1 = none picked.
    int kind = -1;
    int mode = 0;
    int size = 1;
    std::string name;
    // U12: the planning phase's site masks (0x5AB500), copied at the open;
    // 0x542540 commits the staged row's mask from them.
    SetupSites sites;
    SetupFront front;

    const std::vector<SetupRow>& rows() const {
        static const std::vector<SetupRow> kNone;
        return cat >= 0 && cat < kSetupCats ? lists[static_cast<std::size_t>(cat)] : kNone;
    }
};

// 0x5BAE40 / the 0x5B1D70 case 2 open: fill the lists, the tab states
// (0x5419A0: an empty list is 2), the first non-empty tab lit (0x5419F0), the
// view at its top. False when every list is empty (0x5424B0(0): it closes).
// U12: the lists take the phase's cap and illegal byte (0x5B21A2 / 0x5B219C
// read HUD+0x3148 / +0x314C) and the picker keeps the phase's site masks.
bool setup_open(SetupPicker& p, const data::EconState& st, const data::EconomicsTable* names,
                const StripCoverCache& phase);
// 0x5424B0(0) and the card's teardown: the list shut, the staged type gone.
void setup_close(SetupPicker& p);
// GAPUI: the box has the keyboard (nothing else of the book's hotkeys fires then, 0x593080).
inline bool setup_has_keyboard(const SetupPicker& p) { return p.open && p.box.focus; }
// 0x5424B0(1) -> 0x5FBB70: the new box takes the keyboard only while no other edit box has it.
void setup_claim_focus(SetupPicker& p, bool other_edit_has_it, std::uint32_t now_ms);
// 0x5FAAF0 for the picker's box: typed text (UTF-8 -> Latin-1, the 0x5FB7A0 filter, `cap` characters),
// Backspace, the caret keys / Delete. Each printable / Backspace / Delete posts message 9, whose handler
// 0x5FF120 case 9 runs 0x541B90: the result is true when a row was found and staged (0x541FA0 then 0x542540
// run: the caller does 0x542540's site gate), per key.
bool setup_box_type(SetupPicker& p, const std::string& text, std::size_t cap, std::uint32_t now_ms);
bool setup_box_backspace(SetupPicker& p, std::uint32_t now_ms);
bool setup_box_key(SetupPicker& p, EditKey k, std::size_t cap, std::uint32_t now_ms);
// 0x541B90 + 0x5418D0 on the box's text: trailing spaces cut (never the first character); empty or not
// found clears the chosen flag (sel = -1, the staged type stays); found: the view's top and the chosen row
// are the entry, the top at most count - 11 (CHOICE: not below 0, retail's negative top on a short list is
// its bug GU21), and the row is staged as a press (0x542540). True when found.
bool setup_type_ahead(SetupPicker& p);
// 0x5418D0: the binary search of `name`'s prefix (strncmp, case-sensitive) over the list; false when
// absent. `idx` is the lowest match the walk back reaches, which never tests entry 0 (GU18).
bool setup_prefix_search(const std::string& name, const std::vector<SetupRow>& rows, int* idx);
// 0x5420B0 (the organiser hovered, this+12): the held Down / PgDn / Up /
// PgUp bytes act on every update, in that order, each setting the chosen flag +13452. Down: +13440 + 1,
// the view's top + 1 when the row leaves the view, then the top := count - 11 (and +13440 := top + 10
// when it passed the end). PgDn: the top += 11 and the row := the top, at the end both count - 11 (a
// list shorter than 11: top 0, row count - 1). Up: row - 1 (never below 0), the top - 1 when the row
// leaves the view (never below 0). PgUp: the top -= 11, the row := the top, both 0 when negative.
// The staged type is 0x541F70's re-read of the row (a row past the list stages nothing). CHOICE (named,
// the same as GU21): the top never goes negative on a list shorter than 11 rows. True when any key acted.
bool setup_keys(SetupPicker& p, bool down, bool pgdn, bool up, bool pgup, bool fix_bugs = false);
// 0x5423C0: tab i (792 + i), when it is not the lit one.
void setup_tab(SetupPicker& p, int i);
// 0x5420B0: 174 / 175 page the view by 11, clamped.
void setup_page(SetupPicker& p, int dir);
// The arrows' states (0x541FA0): 2 = off.
inline bool setup_can_up(const SetupPicker& p) { return p.scroll > 0; }
inline bool setup_can_down(const SetupPicker& p) {
    return p.scroll + kSetupRows < static_cast<int>(p.rows().size());
}
// 0x5423C0 -> 0x542540: row i (176 + i) selected, its type staged.
// False when the row is past the list.
bool setup_pick_row(SetupPicker& p, int i);
// An Edit re-open: the booked (mode, kind) selected again (0x5B3440 reads the
// record's +68 / +69 back into +12628 / +12624). False when no row matches.
bool setup_restore(SetupPicker& p, int mode, int kind);

// The staged type's site gate (U12, item 4): the cell is in
// the staged row's mask (0x542540 -> 0x5AAE30: the human's own held vacant
// cells, size 1 / 3 / 8 / 9, or the held vacant block centres for an illegal
// row). The land value does not count: of the play code only the quote 0x5271C0
// (@0x527251 / @0x52725C) reads an illegal type's LVMin / LVMax (city+0xA70 /
// +0xA71). False with no type staged. (1.9: the recode had a test of its own here
// and in World::install_illegal, so a card game was refused where a gambling den was
// taken.)
bool setup_site_ok(const core::World& w, const SetupPicker& p, int fc, int fr, int human);

// GAPUI (Buy-premises footprint, -GAPUI): the Set Up card's selection is the staged type's
// FOOTPRINT, not one cell. 0x756A60 (the Rooftop press, modes by +444 = size) and 0x4EE080 (the City
// Plan's, +476) clear the selection plane (0x40234C) and select (0x405420):
//   size 1: the pointer's cell;
//   size 3: the pointer cell at (2, 1) / (2, 3) of its block (and in the mask) -> that cell and its two
//           left / right neighbours; at (1, 2) / (3, 2) (and in the mask) -> the cell and the two above /
//           below; any other cell selects nothing;
//   size 8: the block's inner 3x3 less its centre; size 9: the inner 3x3 (cells 5bx+1..+3, 5by+1..+3).
// Other sizes (the recode's "full" mask rows) keep the one staged cell. The order's destination is the
// selection's mean cell (0x5B8DC0 case 2 -> 0x408454 = 0x411FF0: unsigned integer means), so a ring's
// is the block centre.
using SetupCells = std::vector<std::pair<int, int>>;
SetupCells setup_footprint(int size, int col, int row);
// 0x541E60: the size class of a type by its (mode, kind): 1 for an illegal one, else its Economics record's.
int setup_size(const data::EconState& st, int mode, int kind);
// 0x411FF0 over a footprint (empty -> (-1, -1)).
std::pair<int, int> setup_mean_cell(const SetupCells& cells);
// The Rooftop press (0x756A60 gated by the hover 0x756790): the footprint when the pointer cell is a
// valid anchor for the staged row (the row's mask at the cell, and for size 3 the side-middle position),
// else empty.
SetupCells setup_rooftop_pick(const SetupPicker& p, int col, int row);
// The City Plan press (0x4ED9B0 mode 6 -> 0x4EDEE0 / 0x4EE080): the block of (col, row) is picked when
// the count of mask cells in its 25 equals the size, or the size is 8 / 9 (always); the anchor cell is
// 0x4EDEE0's: size 1 the first mask cell scanning columns outer, rows inner; size 3 the first of
// (2,1) (3,2) (2,3) (1,2) in the mask; size 8 / 9 (1, 1) of the block. A block that does not match is
// message 22: the Rooftop zooms to the block centre (96 * (5bx + 2) + 48). Returns true when picked
// (anchor in *ac / *ar); false = zoom (block centre in *ac / *ar).
bool setup_plan_pick(const SetupPicker& p, int col, int row, int* ac, int* ar);

// GAPUI: setup_site_ok for the card's staged cell (the anchor, or an Edit re-open's mean cell).
bool setup_stage_ok(const core::World& w, const SetupPicker& p, int fc, int fr, int human);
// The card's cost for the staged type at a site (0x5B82F0: the cell's
// vt+212(mode, kind) = Property_QuoteOrderPrice 0x5271C0 -> +12612). The
// mode-2 quote reads its front's land value. The types 2 / 3 / 9
// floor at the Lot's value (vt+0xE0(15) = 0x527530) is applied. 0 = no quote.
std::int32_t setup_quote(const core::World& w, const SetupPicker& p, int fc, int fr);

// ((3)): the book map's Rooftop hover
// site. 0x542540 sends the map's Rooftop child the pick message {0x2000, ...,
// [10] = the staged row's size class +9} (0x759DA0: mode +528 = 6, +448 = 1,
// +444 = the size). Each update with +448 set runs 0x756790 (0x754E30 L410):
// the pointer's cell (col = (cam x + x) / 20, row = (cam y + y + 3) / 20,
// truncating) arms the 2-px flash rect +320..+332 (map px) when the staged
// type's site test passes there:
//  - size 1: the cell;
//  - size 3: the 3-cell line through a ring side's middle: (2, 1) / (2, 3) of
//    the block across, (1, 2) / (3, 2) down;
//  - size 8 / 9: the block's inner 3x3 (100 bx + 20, 100 by + 20, 60 x 60);
// any other size or a failed test: no rect. The draw 0x756FE0
// adds a second rect 20 px in when +444 == 8 (the ring's centre cell).
// `map_x` / `map_y` are the pointer in map px (the camera added, no +3).
// The site test is 0x401CC1 on the Rooftop's +0x1F8 bitmap, the panel's
// +0x2E08, where 0x542540 copied the staged row's mask (setup_row_mask): no
// land-value test, as the card's setup_site_ok. `w` and `human` are unused (no gang gate).
struct SetupHover {
    bool on = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // map px
    bool inner = false;                   // +444 == 8
};
SetupHover setup_hover(const core::World& w, const SetupPicker& p, int human, int map_x,
                       int map_y);

}  // namespace goc::game::ui::book
