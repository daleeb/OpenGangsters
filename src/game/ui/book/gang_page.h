// The gang page (left mode 3): the person
// card (Team Details Panel), the squad / skills plate, the
// REPORTS column pages (the 0x4ADxxx family), the orders book (the
// category column 729-732, the job card + its option chips, the
// 736/737 issue / cancel tray) and the right-page order-VERB strip
// (743+i, ui/verb_picker.h) the map page hosts; the PRE-WEEK PLANNING rows
// (booked orders + their [X] chips + the D8 edit-on-click text) and the
// ONE widget list per pass in the click
// chain's order; the cursor pick reads the same list (the
// disagreements stay as `live = false` data, named at their sites).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/ui/book/book_page.h"
#include "game/ui/book/edit_line.h"

namespace goc::assets {
struct Sprite;
}
namespace goc::core {
class World;
struct Order;
}

namespace goc::game {
struct CmdResult;
}  // namespace goc::game

namespace goc::game::ui {
struct DragPayload;
struct Inbox;
}  // namespace goc::game::ui

namespace goc::game::ui::book {

// Which verbs carry which "Special" job-card tri-state —
// the retail panel shows Public/Private on the violent-sabotage cards
// (smash/torch/bomb) and Repeat on the standing-duty cards
// (patrol/collect; guard rides the same weekly-repeat family).
bool kind_has_public_private(int k);
bool kind_has_repeat(int k);

// Widget ids: the retail ids where a record exists (the toggles 118/119,
// the category tabs 729-732, the reports tabs 719-724, the verb slots
// 743+i, the job card's Confirm / Cancel 736/737); recode ids otherwise.
inline constexpr int kTogReportsId = 118, kTogOrdersId = 119;
inline constexpr int kTeamRowId0 = 121;         // + row (121-129)
inline constexpr int kHoodBtnId0 = 108;         // + 0..4 (108-112)
inline constexpr int kSheetBackId = 107;        // 'k': the hood sheet back to the list
inline constexpr int kRepTabId0 = 719;
inline constexpr int kCatTabId0 = 729;
inline constexpr int kTrayIssueId = 736, kTrayCancelId = 737;
inline constexpr int kVerbSlotId0 = 743;
inline constexpr int kCardBtnId0 = 0x2400;      // + 0..4
inline constexpr int kJcEditId = 0x2410, kJcPrevId = 0x2411, kJcNextId = 0x2412;
inline constexpr int kJcPrioId = 0x2430, kJcSpecId = 0x2431,
                     kJcWaitId = 0x2432, kJcMenId = 0x2433;
inline constexpr int kRepPrevId = 223, kRepNextId = 224, kRepEditId = 225, kRepCloseId = 229;
inline constexpr int kRepToldPrevId = 226, kRepToldNextId = 227, kRepRetryId = 228;
inline constexpr int kRepStripId0 = 0x2440;     // retail 743-746, right-page strip
inline constexpr int kTeamNameId = 0x2450;      // The team-name line
// U9: Adjust Protection's level buttons (the card table +5092 records +638 /
// +652, ids 197 / 198, tips 141 / 140; 0x5B1600).
inline constexpr int kJcLevelDownId = 197, kJcLevelUpId = 198;
// (U11.3): the money clip's spinners, right-page-common records +22 /
// +36 (ids 160 / 161, tips 143 / 144; 0x5E6C20).
inline constexpr int kPayClipUpId = 160, kPayClipDownId = 161;
// U13: the hood sheet clip's spinners, records +140 / +154 (ids 162 / 163, the same
// tips; 0x5E6C20, live while the hood row's clip byte is up).
inline constexpr int kHoodClipUpId = 162, kHoodClipDownId = 163;

// U9: the level caption 0x5B7250 / 0x5B1600 print on the card's
// fourth line for +12604 = 0..4.
const char* prot_level_caption(int level);
// U9.3: Recruit's type strip (right-page-common record +698, ids 754-756 =
// classes 26 / 27 / 29) and the card's second line for a class (0x5BB570:
// "Recruit an accountant" / "Recruit a lawyer" / "Recruit a hood"; "Recruit"
// for none).
inline constexpr int kRecruitTypeId0 = 754;
// U9.1: the Set Up type picker's plate (retail hit 9: it eats the click).
inline constexpr int kSetupBackId = 0x2460;
inline constexpr int kSetupBoxId = 0x2461;   // GAPUI: the picker's type-ahead edit box
// GAPUI: the picker just opened (its box takes the keyboard if no other edit has it); a row found by
// the type-ahead was staged (0x542540's site gate).
void setup_opened(BookState& st);
void setup_row_staged(BookState& c, const core::World& w);
void setup_front_track(BookState& st, const PageSpace& ps, float x, float y, bool down);
inline constexpr int kRecruitClassOf[3] = {26, 27, 29};
const char* recruit_class_caption(int cls);

// (item 5): the book's duplicate-order box (0x5B9C00, the string at
// the 0x406F32(text, 0, 4, book) calls; yes / no).
inline constexpr const char* kDuplicateOrderText =
    "You've already got someone doing that this week boss. Sure you wanna do it again?";
// 0x5671B0 (0x48F860's walk of the team's list +0x200): the same order = kind
// +12, place +16 (col, row and the sub offsets, 0x6090F0), target +24, amount
// +28 and area +36 (0x412280). The options (+8) and crew (+13) are not
// compared. The Recruit class (+32) is compared (0x5671B0 L15).
bool same_booked_order(const core::Order& a, const core::Order& b);
// Is `o` the same as an order already booked this week on `leader`'s team (the
// planning book's list, 0x5B9C00 book mode 1)?
bool card_order_is_duplicate(const core::World& w, std::size_t gang, std::size_t leader,
                             const core::Order& o);
// (item 4): a booked card's second line - the Recruit's class caption
// (0x5B3440 case 0xF: record +32 -> 0x404C96: the record's own byte, never
// the man), else the order's name.
std::string booked_card_order_line(const core::World& w, const core::Order& o);
// The Deaths report's node indices into OrderSystem::dead_log for a colour tab (0x4AD030
// through the 0x43A8F0 filter).
std::vector<std::size_t> deaths_report_nodes(const core::World& w, int gang_tab);
// GU12: the This Week's Orders card's entry for cursor `idx` of the human gang's plan
// (0x4AD920): an accountant entry (unit `accountant1`) shows his FIRST entry (orderlist_Begin
// 0x5691E0 on the accountant's list, @0x4ADA4C-@0x4ADA5D; the cursor is not read). Returns
// `idx` otherwise (or when out of range).
std::size_t this_week_card_entry(const core::World& w, std::size_t gang, std::size_t idx);
// A booked card's third line: the person it is on (0x5B8920), else an area
// kind's 0x5B7AD0 area arm ("Territory selected" / "Select territory"), else
// the place. Empty when it names nothing.
std::string booked_card_target_line(const WorldQueries& wq, const core::Order& o);
// The two lines under "Order: ..." on a report card (0x6C8710).
void order_sheet_lines(const WorldQueries& wq, const core::World& w, const core::Order& o, std::string& third,
                       std::string& fourth);

// The shell-owned state the page reads (held by reference).
struct GangShell {
    const DragPayload& drag;   // the drag machine (lifted rows)
};
// The shell's services the page calls back into.
struct GangHooks {
    // The card's demote button rides the drag verbs.
    std::function<void(std::size_t)> demote_lieutenant;
    std::function<void(std::size_t)> demote_member;
    // The composed portrait for an entity (the book's face cache).
    std::function<const assets::Sprite*(std::size_t)> portrait;
    // The retained message log the REPORTS pages read.
    const Inbox* inbox = nullptr;
    // The hood sheet's Promote button rides the drag verb (0x5EDB40).
    std::function<void(std::size_t)> promote_member;
};

// Re-derive the job card's crew cap (+11824) as 0x5B6900 does:
// the selected lieutenant's team count + 1, held to the pending kind's max
// manpower (0x5B6AE0). Run where retail runs 0x5B6900: a card open, a team
// row or a roster tab pressed with a card up, the Edit Order re-open.
void card_crew_cap(BookState& st, const core::World& w);

// 0x5FF5E0 L656: does report tab t (0..5) have anything to show?
bool gang_report_enabled(const BookContext& bx, const Inbox* inbox, int tab);

// . The line's characters: the record's count (gang
// +132, third word: 17 on the 640 rung, 19 on the 800 one).
std::size_t team_line_max(bool hi_rung);
// The lieutenant the gang card shows (a live tag 28 on the gang page), else SIZE_MAX.
std::size_t team_line_subject(const BookState& st, const core::World& w);
// Run every frame: when the card's lieutenant changes (a roster-tab switch, the
// page left, the book shut) the line held commits (0x687030, SimCommands::
// set_team_name) and refills from the new one (0x687170).
// The refill is 0x5FB5F0's set text, which copies at
// most the line's capacity (team_line_max of the rung, `hi_rung`), so a longer
// +352 name shows cut and commits cut when the card is left (0x687030 reads the
// control's text back).
void team_line_sync(const BookContext& bx, bool hi_rung = false);
// Typed text, Backspace, Return (gives the keyboard back, 0x5FAAF0).
// Typed characters pass 0x5FB7A0's charset (edit_char_ok) first.
void team_line_type(const BookContext& bx, const std::string& text, bool hi_rung);
void team_line_backspace(const BookContext& bx);
// The caret keys of 0x5FAAF0 - 0x83 Left (one back while
// > 0), 0x84 Right (one on while short of the text and the capacity), 0x80
// Home, 0x85 End - and 0x89 Delete (0x5FB400, the character at the caret).
// Typing inserts at the caret (0x5FB110), Backspace takes the one before it
// (0x5FB280). Every key restarts the blink shown for 500 ms.
// The keys are the shared edit control's (edit_line.h); Delete arrives
// as platform::Key::Delete.
using TeamKey = EditKey;
void team_line_key(const BookContext& bx, TeamKey k, bool hi_rung);
// The press on the line (0x5FAAF0): the keyboard, and the caret at the
// first column whose left edge is at or past the press (the start x of each
// character of the space-padded line, in the line's font), held to the text's
// length. `rel_x` < 0 (a press with no pointer: the dumps pass, a scripted
// press) leaves the caret at the end (recode).
void team_line_focus(const BookContext& bx, float rel_x, float scale, bool hi_rung);
// The caret's x offset from the line's origin (0x5FA7B0: column x - 2, 0 at
// column 0) at `scale`.
int team_caret_x(const BookContext& bx, float scale);
// A new store (a load, a restore): the line lets go without a commit.
inline void team_line_drop(BookState& st) {
    st.team_ent = SIZE_MAX;
    st.team_focus = false;
    st.team_text.clear();
    st.team_caret = 0;
}
inline bool team_line_has_keyboard(const BookState& st) {
    return st.team_focus && st.team_ent != SIZE_MAX;
}

// (U11.3). The card's man (the roster selection on the
// gang page), else SIZE_MAX.
std::size_t pay_clip_subject(const BookState& st, const core::World& w);
// 'j' (106, 0x5E5E70): its clip open closes (and commits); else the hood clip closes
// (0x416B20(1), a commit) and this one opens on `ent` with his wage (0x417E40(1)).
void pay_clip_toggle(const BookContext& bx, std::size_t ent);
// U13: the hood sheet's hood (the selected team row while its sheet is up), else
// SIZE_MAX.
std::size_t hood_clip_subject(const BookState& st, const core::World& w);
// GU24: the man the zone-219 portrait (rec +1428) drags with payload 3, else SIZE_MAX.
// 0x58F810 hit-tests it while the selected tab's list (rec +62) or its row's sheet
// (row +32) is up - in the recode, the gang page with no skills sheet - and 0x5E6C20
// registers it unless a map order is armed (+11828: the job card); the man is the
// record's row L[+40] (row +28), drawn or not.
std::size_t hood_port_person(const BookState& st, const core::World& w);
// U13, 'p' (112, 0x5E5E70): the hood clip open closes (0x416B20(1)); else
// the card clip closes (0x416A70(1)) and the hood clip opens on `ent` (0x417EB0(1)).
void hood_clip_toggle(const BookContext& bx, std::size_t ent);
// Close the clip, committing the staged figure as the man's wage (0x416A70(1) ->
// 0x67FC90 -> 0x40355D). No-op when shut.
void pay_clip_close(const BookContext& bx);
// Run every frame: the clip closes (commits) when its man stops being the card's
// man (the hood clip: the sheet's hood), the page is left or the book shut
// (0x416A70(1) / 0x416B20(1)'s callers: the roster-tab select 0x5EE200, the sheet's
// back 0x417780(1), the other pages' handlers, the drags).
void pay_clip_sync(const BookContext& bx);
// A spinner press latches its id (0x5E6C20 step on the press frame);
// book_spin_tick then repeats it once per frame from 300 ms on while LMB stays down
// (0x5E4500, +9800), silent, the pointer ignored (+148 is latched).
void spin_press(const BookContext& bx, int id, bool hp_clip);
void book_spin_tick(const BookContext& bx, bool lmb_down);
// A new store (a load, a restore): the clip lets go without a commit.
inline void pay_clip_drop(BookState& st) {
    st.pay_clip_ent = SIZE_MAX;
    st.pay_clip_hood = false;
    st.pay_clip_spec = 0;
}
// FU1: the accountant's (spec 1, left page 7) and the lawyer's (spec 2, left page 8)
// card clips. The card's man while his page is up, else SIZE_MAX.
std::size_t spec_clip_subject(const BookState& st, const core::World& w, int spec);
// 'j' (106) on the specialist card (0x5E84B0 / 0x5E8D70): +5206 == 1 shuts it (the
// accountant's 0x406938 = 0x4172C0, the lawyer's 0x4023D3 = 0x417300: commit through
// 0x680250 / 0x6803C0 = 0x40355D, the wage); else it opens (0x401807 = 0x418290 /
// 0x403AA3 = 0x4182C0) on the card's man with +16696 := his +0x7E.
void spec_clip_toggle(const BookContext& bx, int spec);
// The clip's spinners 158 / 159 (the pages' held handlers 0x5E8BA0 / 0x5E9640: +16696
// +1 below 999 / -1 above 0; the recode steps once per press, as the card clip).
void spec_clip_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl);
// The right pass's draw (0x471280: the accountant's from table +5100
// +50 / +56 / +70 / +84 / +182 / +188, the lawyer's from +5108 +6 / +12 /
// +26 / +40 / +138 / +144).
void spec_clip_draw(const BookContext& bx, const BookPaint& p, float mx, float my);

class GangPage {
public:
    const Inbox* inbox() const { return hooks_.inbox; }

public:
    GangPage(const BookContext& bx, const GangShell& sh) : bx_(bx), sh_(sh) {}

    void set_hooks(GangHooks h) { hooks_ = std::move(h); }

    void layout(const PageSpace& ps, WidgetList& wl) const;
    // U15: the click chain's layout with the press point (the team-name line
    // puts its caret at the pressed column, 0x5FAAF0).
    void layout(const PageSpace& ps, WidgetList& wl, float x, float y) const {
        (void)y;
        press_x_ = x;
        layout(ps, wl);
        press_x_ = -1.0f;
    }
    // The right-click verbs (the MEN spinner's decrement; the Pay buttons' -$5 steps
    // went to the money clips, U11.3 / U13); true = consumed.
    bool right_click(const PageSpace& ps, float x, float y) const;

    // The left page; the right-page verb strip (the map page hosts it).
    void draw(const BookPaint& p, float mx, float my) const;
    void draw_front(const BookPaint& p) const;
    void draw_verbs(const BookPaint& p, float mx, float my) const;
    // The report's strip over the right page (Deaths, Other Gangs, Prisoners), whatever page it is.
    void draw_report_strip(const BookPaint& p, float mx, float my) const;

private:
    // The sack / kill confirm for a team member (ids 109 / 110; 0x67CAA0 /
    // 0x67CED0 dialog flow).
    void confirm_fire(std::size_t ent, bool kill) const;
    // The hood whose sheet is up (SIZE_MAX none).
    std::size_t hood_sheet() const;
    bool booked_card_up() const;   // BOOK-01
    // (lane PAY1): the hood sheet's Promote is state 2 (0x5FF5E0, the
    // roster count +312 at 8; the recode's count is ui::lieutenant_count, the gate the
    // drag promote and the Hoods page's 157 use).
    bool promote_full() const;
    // Book the job card's order for `unit` of gang `hg` through the
    // booking gate (0x5B9C00 from the GroupTime check on). Kept: the card
    // closes. Refused: the reason is voiced, a -10 trim goes back into the
    // card's selection and the card stays up.
    void book_card(std::size_t hg, std::size_t unit, const core::Order& o) const;
    void edit_booked(std::size_t hg, std::size_t mi, std::size_t sel_ent) const;
    void edit_report_order(std::size_t entry) const;   // 225 (0x4AEC50)
    void retry_order(std::size_t result) const;        // 228 (0x4AF560)
    std::vector<std::uint8_t> booked_selection(const core::Order& o) const;
    void browse_to_last(std::size_t hg) const;
    // The duplicate-order box's three exits and the shared tails. `card_refused` is
    // book_card's refusal tail (voice, the -10 trim, status); `card_booked` its success tail
    // (the planes, the browse to the new record, the card closes).
    void card_refused(const core::Order& o, const CmdResult& r) const;
    void card_booked(std::size_t hg, const core::Order& o, bool planned) const;
    // The card's selection (+11768): its area, a Set Up's footprint, or the one building picked.
    std::vector<std::uint8_t> card_selection(const core::Order& o) const;
    void gate_booked_card(std::size_t hg, std::size_t entry, const core::Order& o) const;
    void unbook_card(std::size_t hg, std::size_t entry, const core::Order& o) const;

    const BookContext& bx_;
    GangShell sh_;
    GangHooks hooks_;
    mutable float press_x_ = -1.0f;   // U15: the layout's press x (-1 none)
};

}  // namespace goc::game::ui::book
