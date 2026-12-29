// The map children's legend windows, opened by the layer toggle at (400,70) and closed
// by its layer-off: the Rooftop's 0x754960 (109 / 110 / 114), the City Plan's
// 0x4EBF00 (the same three; the plan's +0x14C / +0x150 / +0x154), and the organiser's filter
// strip (LEGEND-BOOK: 0x5E5C40 cases 5 / 9 -> 0x754960 / 0x4EBF00 for 0x20 / 0x100; its bit 8 is
// {17, 8, the card's lieutenant}, no window):
//  - 109 Lieutenant's Area, factory type 3 (0x700590): the local gang's
//    lieutenants, `"nick" name` rows, "None" when empty. Opens only with a
//    gang+0x108 member. The picked row drives the mask-8 tint.
//  - 110 Controlled Businesses, type 23 (class 0x542E30, strip style 8): the
//    kind list + the 3-slot strip All / Owned / Protected (0x544620). Its
//    pick is v199 / v198 of the 0x20 tint (0x756FE0).
//  - 114 Business Types, type 12 (the same class, style 0): the kind list,
//    v199 of the 0x100 tint.
// The kind list is every Economics row + the 15 illegal rows, sorted with
// _strcmpi (0x543010). v199 is -1 until a row is picked (0x5445F0).
//
// The lists are the case-9 list box. When the rows pass the
// screen bottom, the placement 0x6FE910 cuts them and turns the scrollbar on;
// the draw 0x4F3010 / 0x6FE6C0 uses Graphics\Arrows.spr fr0 up, fr1 down (fr2
// / fr3 while held, ids 403 / 404) with a track fill (colour 168) and a thumb
// fill (102). A click on an arrow scrolls one row (0x6FF460 reduction: no
// page ids 405 / 406, no thumb drag 407).
//
// Recode reductions: click-to-select, no chrome child widgets (the header
// combo 0x40933B of the kind list is not drawn), the strip's faces sit at
// the client top in frame-width order.
#pragma once

#include <cstdint>
#include <functional>
#include "core/entity/entity.h"
#include <string>
#include <vector>

#include "core/sim/business_rows.h"
#include "game/app_assets.h"
#include "game/ui/book/edit_line.h"
#include "present/views/iso_view.h"

namespace goc::core { class World; }

namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

// The case-9 list box geometry + scroll (pure; test-pinned).
struct ScrollList {
    std::vector<std::string> rows;
    int first = 0, sel = -1;
    int x = 0, y = 0, w = 0;        // design px
    int row_h = 9;
    int visible = 0;                // rows shown (0x6FE910)
    bool scrolls = false;           // this[87]
    int arrow_w = 13, arrow_h = 17; // this[85] / this[86]
    // The drop-down (type 4) state. A plain list keeps combo = false and is always open.
    bool combo = false;             // this[88]: the scroll bar is sticky (0x6FFAA0 config word 4)
    int max_rows = 6;               // this[96] (config word 5)
    int pad = 0;                    // this[18] (config word 1: 3); the rows start pad px inside
    bool open = true;               // this[23] == this[76]; a closed drop-down is one row high
    int hover = -1;                 // this[80]
    int pressed = 0;                // this[37] while the button is held (403 .. 407)
    bool dragging = false;          // this[97]
    int drag_y0 = 0, drag_thumb0 = 0;   // this[98] / this[99]

    // 0x6FE910: cut the rows at the screen bottom, turn the scrollbar on.
    void place(int screen_h);
    int total_h() const { return visible * row_h; }
    // This[23]: the open height, or one row for a closed drop-down.
    int height() const { return combo && !open ? row_h : total_h(); }
    // 0x6FF460's thumb, 8.8: track = h - 2 arrows, scale = (track << 8) / count, thumb =
    // (visible * scale) >> 8, offset = (first * scale) >> 8, the track's end when the last row shows.
    void thumb(int& track_h, int& thumb_y, int& thumb_h) const;
    // 0x6FEAE0: the id under (px, py): 9 body, 403 / 404 the arrows, 405 / 406 the track above / below
    // the thumb, 407 the thumb.
    int hit_id(int px, int py) const;
    // 0x6FF110: select row i, the view's top at i (at most count - visible).
    void select(int i);
    // A press at design (px,py): 0x6FF460's edge branch (arrow / page / thumb start, a row selects), a
    // closed drop-down opens, an open one closes on a row press.
    bool press(int px, int py);
    // 0x6FF460's per-update part: the button released clears the held id; a held thumb drags the view.
    void held(bool lmb_down, int py);
    // 0x6FF460: the hovered row of an open drop-down (clamped to the visible rows).
    void hover_at(int px, int py);
    // The press elsewhere (0x6FF460): an open drop-down closes, its view back at the selection.
    void close();
};

// 0x544700's strip rule for the style-8 legend (110, type 23). The three faces All /
// Owned / Protected are this+356 / +357 / +358: 1 lit (the mode), 0 live, 2 disabled. `run` is the
// census's city +0xA1C + 4g (this[647 + g]), `prot` its +0xA0C + 4g less run; `seen_run` /
// `seen_prot` the window's +360 / +364 from its last count (0x543630).
struct LegendStrip {
    std::uint8_t all = 1, owned = 0, prot = 0;   // +356 / +357 / +358
    int seen_run = 0, seen_prot = 0;             // +360 / +364
};
// One update's strip step (0x544700) as the single flag: run == 0 disables Owned (a lit Owned
// first falls back to All and recounts), run != 0 re-enables a disabled one; the same for Protected on
// prot; a lit Owned / Protected / All whose total moved since the count recounts. True = the window
// recounts at least once (0x40301C(0)); the caller then stores the new +360 / +364.
bool legend_strip_step(LegendStrip& s, int run, int prot);

// 0x544700 in its own order, one rebuild per branch (0x40301C + 0x409278): `rebuild(retain)` is
// called per recount, retain = the branch re-finds the selected type's name afterwards (0x408193 =
// 0x544350: the Protected and All branches do, the Owned one does not). The callback stores the new
// +360 / +364 (0x543630) itself.
template <typename F>
inline void legend_strip_run(LegendStrip& s, int run, int prot, F&& rebuild, bool fix_bugs = false) {
    if (run != 0) {
        if (s.owned == 2) s.owned = 0;
    } else {
        if (s.owned == 1) {
            s.all = 1;
            rebuild(false);
        }
        s.owned = 2;
    }
    if (s.owned == 1 && s.seen_run != run) rebuild(fix_bugs);
    if (prot != 0) {
        if (s.prot == 2) s.prot = 0;
    } else {
        if (s.prot == 1) {
            s.all = 1;
            rebuild(false);
        }
        s.prot = 2;
    }
    if (s.prot == 1 && s.seen_prot != prot) rebuild(true);
    if (s.all == 1 && (s.seen_run != run || s.seen_prot != prot)) rebuild(true);
}
// 0x544700: a press on face 100 / 101 / 102 (i = 0 / 1 / 2). Nothing when the face is not
// state 0 (lit or disabled); otherwise it becomes the lit one and a lit other goes to 0. True = rebuild
// (0x40301C(0) + 0x409278, no retention).
inline bool legend_strip_press(LegendStrip& s, int i) {
    if (i == 0) {
        if (s.all) return false;
        s.all = 1;
        if (s.owned == 1) s.owned = 0;
        if (s.prot == 1) s.prot = 0;
        return true;
    }
    if (i == 1) {
        if (s.owned) return false;
        s.all = 0;
        s.owned = 1;
        if (s.prot == 1) s.prot = 0;
        return true;
    }
    if (s.prot) return false;
    s.all = 0;
    if (s.owned == 1) s.owned = 0;
    s.prot = 1;
    return true;
}
// 0x544350: the typed search over the listed rows' names. The text loses its trailing spaces (never
// the first character); empty -> -1 (no change); else the binary search by strncmp(text, name, len)
// (case-sensitive; lo 0, hi count - 1, mid = lo + ((hi - lo) >> 1)) and the walk back that stops at
// index 1 (entry 0 is never compared). -1 when absent (an empty list reads entry -1 in retail).
// BOOK-03: the list is sorted by _strcmpi (0x543010) and searched by strncmp, so the original misses a
// name that stands where only the case-blind order puts it (Upholsterers before US Post) and any
// lower-case text. `any_case` (Fix original bugs) compares as the sort does and tests entry 0 too.
int legend_prefix_search(std::string text, const std::vector<std::string>& names, bool any_case = false);

// One kind window (the class 0x542E30 instance of type 0xC / 0x17): the drop-down, the strip states
// (style 8 only), the typed-search edit box and the counts.
struct KindWin {
    ScrollList list;                  // the drop-down (this[68..])
    std::vector<int> kinds;           // this[336]: the listed rows' records (empty = the NONE row)
    std::vector<std::string> names;   // the listed rows' record names (the typed search compares these)
    std::vector<int> counts;          // this[340]: per record
    int gang = 0xFF;                  // +344 (0xFF: the Business Types window)
    LegendStrip strip;                // +356 / +357 / +358, +360 / +364
    std::string box;                  // the edit box's text (26 characters, type 5)
    std::size_t caret = 0;
    bool focus = false;               // the box holds the keyboard (+272 / dword_7B3B80)
    bool rebuild_req = false;         // a strip press: recount at the next update
    bool any_case = false;            // BOOK-03: World::fix_original_bugs()
    int y0 = 0;                       // the client origin (the box); the drop-down sits 0x14 below

    static constexpr std::size_t kBoxCap = 26;
    static constexpr int kBoxH = 0x14;
    // 0x5445F0: the selected row's record, -1 with no rows.
    int pick() const {
        if (kinds.empty() || list.sel < 0 || list.sel >= static_cast<int>(kinds.size())) return -1;
        return kinds[static_cast<std::size_t>(list.sel)];
    }
    // 0x544000: the rows `name + 10 x 0x01 + count` (counts by record), or the one NONE row; the
    // selection is row 0 (0x6FF110(0)). `retain` is a record name to find again afterwards (0x408193).
    void set_rows(const std::vector<int>& rec, const std::vector<std::string>& rec_names,
                  const std::vector<int>& counts_by_record, const std::string* retain, int row_h,
                  int arrow_w, int arrow_h, int screen_h,
                  const std::function<int(const std::string&)>& measure);
    // 0x544500 (message 9) -> 0x544350: select the row the box text names.
    void search();
};

class LegendWindows {
public:
    explicit LegendWindows(const AppAssets& assets) : assets_(assets) {}

    // B114: the face over the Lieutenant's Area list (0x700B30: 0x53F130 of the chosen man, drawn at 4,4 by
    // 0x53E610 whenever the choice changes).
    using FaceFn = std::function<const assets::Sprite*(const core::Entity&)>;
    void set_face(FaceFn fn) { face_ = std::move(fn); }
    static constexpr int kLtPad = 4, kLtFaceH = 70;   // 0x7006F0: the list 4 in and 70 down; 72 more high than it

    // Open / close with the layer bits (0x20 / 0x100 and, on the two full-screen views, 8). The strip's per-update step
    // (0x544700) runs here too: the census totals decide the disabled faces and the recounts.
    void sync(unsigned layers, const core::World& world, const WorldQueries& wq,
              int local_gang, int screen_h, int S);
    void close_all();
    // The windows' corner in design px (0x754960 / 0x4EBF00 pass (400,70)). The organiser moves it
    // with its page (MapPage::legend_sync).
    void set_origin(int x, int y);
    // Is the screen point on an open window (the organiser's cursor and press gates)?
    bool over(float x, float y) const;
    void drop_focus() { control_.focus = types_.focus = false; }
    // Another game may name its businesses otherwise (a mod): the list is made again when next needed.
    void forget_kinds() { all_kinds_.clear(); all_names_.clear(); }

    // A press: the strip's faces (0x544700), the edit box (0x5FAAF0), the drop-down
    // (0x6FF460). A press outside an open drop-down closes it and is not taken.
    bool click(float x, float y, int S);
    // The per-update held state (0x6FF460: the arrow / page / thumb ids, the thumb drag).
    void tick(bool lmb_down, float mouse_x, float mouse_y, int S);
    void draw(present::Framebuffer& fb, int S) const;

    // v199 (0x5445F0): the selected row's record (a window's row 0 is selected at once, -1 with no
    // rows). The 0x20 window wins when both are up (0x756FE0).
    int kind_pick() const;
    // v198 (0x544620): 0 All, 1 Owned, 2 Protected.
    int control_mode() const { return control_mode_of(control_.strip); }
    // The picked lieutenant (index1, 0 = none): the 0x700B30 follow target.
    std::uint32_t lieutenant() const;

    // An edit box holds the keyboard (dword_7B3B80): the street's hotkeys do not fire (0x62D850).
    bool has_keyboard() const;
    // 0x5FAAF0 for the focused box: typed text (the 0x5FB7A0 filter, 26 characters), Backspace, the
    // caret keys / Delete; each printable / Backspace / Delete runs the typed search (message 9).
    void type(const std::string& text, bool backspace, const std::vector<book::EditKey>& keys,
              bool enter);

    bool lt_open() const { return lt_open_; }
    bool control_open() const { return control_open_; }
    bool types_open() const { return types_open_; }
    const ScrollList& types_list() const { return types_.list; }
    const KindWin& control_win() const { return control_; }
    const KindWin& types_win() const { return types_; }

    // The kind list's rows, sorted (0x543010), + each row's kind index.
    static void build_kind_list(const data::EconomicsTable& t,
                                std::vector<std::string>& names,
                                std::vector<int>& kinds);

private:
    static int control_mode_of(const LegendStrip& s) {
        return s.all == 1 ? 0 : s.owned == 1 ? 1 : s.prot == 1 ? 2 : 0;   // 0x544620
    }
    // 0x543580 / 0x40301C(0) + 0x409278: count, filter, rebuild the rows.
    void rebuild(KindWin& w, const core::World& world, int screen_h, bool retain);
    void open_kind_win(KindWin& w, int gang, int y0, const core::World& world, int local_gang,
                       int screen_h);
    void draw_list(present::Framebuffer& fb, const ScrollList& l, int S) const;
    void draw_kind_win(present::Framebuffer& fb, const KindWin& w, int S) const;
    int measure(const std::string& t) const;
    int row_height() const;
    KindWin* win_with_box_at(int px, int py);

    const AppAssets& assets_;
    bool lt_open_ = false, control_open_ = false, types_open_ = false;
    ScrollList lts_;
    KindWin control_, types_;
    std::vector<std::uint32_t> lt_index1_;
    int lt_w_ = 0;                        // 0x7006F0: max(list, 70) + 8
    core::Entity lt_man_{};               // the chosen lieutenant as the last sync saw him
    FaceFn face_;
    std::vector<int> all_kinds_;          // 0x543010's sorted records (this[328])
    std::vector<std::string> all_names_;
    int local_gang_ = 0;
    int screen_h_ = 480;
    int scale_ = 1;                       // sync's S
    int x0_ = 400, y0_ = 70;              // 0x754960: all three
};

}  // namespace goc::game::ui
