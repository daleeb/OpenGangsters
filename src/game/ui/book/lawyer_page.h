// The lawyer page (left page mode 8; the Lawyer tab 702 =
// setMode(8,2) with a retained lawyer, (8,8) without one — 0x414BA0's guard).
// The order chips (Go Straight / Run for Office, Employ
// Police, the named-official bribe strip) plus
// the retained-counsel line. Every world write goes through SimCommands.
// The retail Reports strip (ids 719-724, LawyerLeft
// fr0 + lit fr2+i at the gang column berth) and its report bodies — Most
// Wanted (right page 8), Crimes (the +14820 sub-panel: five rows, the
// "Risk:" line and the Previous / Next Job Card pager 223 / 224 at the old
// BAIL / BRIBE berths), Legal Proceedings (the 0x6C7D50 lines + the
// in-court Judge / Attorney / person pager 226 / 227) — and the right-page
// crime-type picker strip 743-753 (Bribe .. Torch) the Crimes report reads.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/ui/book/book_page.h"

namespace goc::core {
struct CrimeEvent;
struct Order;
struct OrderResult;
class World;
}

namespace goc::game::ui::book {

// Recode widget ids (the recode's lawyer page surfaces).
// The former order chips live on the Orders column + job card.
inline constexpr int kLawOrderId0 = 729;         // + 0..3 (caps 331-334)
inline constexpr int kLawConfirmId = 736, kLawCancelId = 737;
inline constexpr int kLawSackId = 101, kLawKillId = 102, kLawPayId = 106;
inline constexpr int kLawTogReportsId = 118, kLawTogOrdersId = 119;
// Retail ids (table +5104 = 0x7A81F8 / +5108 = 0x7A8770).
inline constexpr int kLawReportId0 = 719;   // + report 0..5 (caps 478-483)
inline constexpr int kLawPrevId = 223, kLawNextId = 224;   // caps 317/318
inline constexpr int kLawPersPrevId = 226, kLawPersNextId = 227;
inline constexpr int kLawTypeId0 = 743;     // + crime type 0..10

// A lawyer is retained (gang+0x48C live): the setMode left-8 guard.
bool lawyer_retained(const core::World& w);
// GU22: the setMode guard's specialist for a literal left page: the accountant
// (+14108, gang+0x488) for left 7, the lawyer (+14596) for left 8; true otherwise.
bool page_specialist_retained(const core::World& w, BookLeft l);
// That specialist is there and neither held (+0x84 bit 0x80) nor kidnapped (bit 0x80000):
// the entries 0x601020 / 0x6011B0 grey the Orders toggle (+5218), the kill button (+5202) and the
// vehicles bookmark (+15069) otherwise. True for every other left page.
bool page_specialist_free(const core::World& w, BookLeft l);

// The open report (+5324): the strip order.
enum LawReport : int {
    kLawRepNone = -1,
    kLawRepMostWanted = 0,
    kLawRepSquealers = 1,
    kLawRepCrimes = 2,
    kLawRepElection = 3,
    kLawRepLegal = 4,
    kLawRepPolice = 5,
};
inline constexpr int kLawTypes = 11;
// The strip's crime types (caps 342-352) as recode order kinds.
std::uint8_t law_type_order(int t);
int law_order_type(std::uint8_t order_type);   // -1 = not a strip type
// The Bribe Officials card's pick (World::BribeTarget's order) of an order's class byte; -1 = none.
int law_official_index(std::uint8_t cls);
// This Week's Orders' Edit Order on an order of the lawyer's (0x4AEC50 -> setMode(8, 2) -> 0x5B5340
// cases 0x19 / 0x1A): his page with the Orders strip and that order's card, filled in.
void lawyer_card_restore(const BookContext& bx, const core::Order& o);

class LawyerPage {
public:
    explicit LawyerPage(const BookContext& bx) : bx_(bx) {}

    // The Crimes report's records of strip type t: the order-report nodes of the human gang
    // (type 0) of that kind, in log order (0x43A580 over 0x6C6740's codes).
    std::vector<const core::OrderResult*> crimes_of_type(int t) const;
    // Rebuild the Legal Proceedings list (0x6C6D00) and rewind it: the book's entry.
    void snapshot_legal() const;
    // (lane PAY1): the six report tabs' states (0 live, 2 disabled), 0x600940
    // in the strip order 719-724.
    std::array<int, 6> report_states() const;
    // The four order icons' states (0 live, 2 disabled), 0x600940 L163,
    // in the strip order 729-732 (Bribe, Employ police, Go straight, Launch campaign).
    std::array<int, 4> order_states() const;

    // Click precedence: the chips, the Reports strip, the
    // pagers, the right-page crime-type strip.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    // The click chain's layout with the press point (the Clipboard's
    // search box puts its caret at the pressed column, 0x5FAAF0).
    void layout(const PageSpace& ps, WidgetList& wl, float x, float y) const {
        (void)y;
        press_x_ = x;
        layout(ps, wl);
        press_x_ = -1.0f;
    }
    void draw(const BookPaint& p) const;
    void draw_card(const BookPaint& p) const;
    // The right pass's crime-type strip (0x471280 psL75-81): left 8 with
    // the Crimes report open, over whatever right page is up.
    void draw_type_strip(const BookPaint& p) const;

    // The book's face cache (the header portrait).
    void set_portrait(std::function<const assets::Sprite*(std::size_t)> f) {
        portrait_ = std::move(f);
    }

private:
    mutable float press_x_ = -1.0f;   // The layout's press x (-1 none)
    void confirm_order() const;
    // The page without a free lawyer keeps the entry states of 0x6011B0 (the Reports
    // column; without any lawyer the Most Wanted report, which cannot be closed).
    void hold_states() const;
    std::function<const assets::Sprite*(std::size_t)> portrait_;
    void open_report(int rep) const;
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
