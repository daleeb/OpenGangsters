// The book page-module contract. The management book's
// geometry lived THREE times in app.cpp — the draw pass (draw_clipboard),
// the cursor pass (clip_live_widget, "keep the two in step") and the click
// chain — each re-deriving its rects and its row sets. A page module owns
// ONE enumeration of its live widgets per pass: layout() appends them, in
// the click chain's precedence order, to the pass's WidgetList;
// the cursor pick asks the list (live_at), the click chain routes the press
// through it (WidgetList::click), and the draw paints at the same shared
// berths (ui/book_tables.h, ui/book_layout.h). layout() reads the state the
// pass runs against, so each pass lays out afresh (the sim runs under the
// open book: a row can come or go between the cursor pick and the draw).
// The model is the web version's one-file-per-organizer-tab.
#pragma once

#include <functional>

#include "game/app_context.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/book/book_state.h"
#include "game/ui/page_space.h"
#include "game/ui/ui_cues.h"
#include "game/ui/widget.h"

namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui::book {

// What every page module reaches: the shell's services (the const World
// view + SimCommands live in AppContext), the read-only query layer, the
// UI cues, the book's state + confirm dialog and the book inks.
struct BookContext {
    const AppContext& app;
    const WorldQueries& wq;
    UiCues& cues;
    BookState& st;
    BookConfirm& confirm;
    BookInks inks;
    // The retail order-refused voice (PlayOrderRefusedSpeech 0x5BBEE0) for
    // a refused command's CmdResult::refusal (the shell's SoundDirector).
    std::function<void(int)> refusal_voice;
    // The same voice with the speaker's gender chosen (0x5BBEE0's second argument:
    // 0x5BA630's re-run voices MALE, `push 0` @0x5BA8A5; the booking voices the leader's).
    std::function<void(int, bool)> refusal_voice_g;
};

// A 640-space page rect as a widget rect (window px, list origin 0,0) —
// exactly the page_hit test (half-open, ps.X/ps.Y + ps.W extents).
inline WidgetRect page_widget(const PageSpace& ps, int x, int y, int w,
                              int h) {
    return {ps.X(x), ps.Y(y), ps.W(w), ps.W(h)};
}
inline WidgetRect page_widget(const PageSpace& ps, const PageRect& r) {
    return page_widget(ps, r.x, r.y, r.w, r.h);
}
// The rung-NATIVE grid probe as a widget rect (page_grid_hit: canvas coords
// off the active rung's authored berths, 640-design sizes).
inline WidgetRect grid_widget(const PageSpace& ps, int gx, int gy, int w6,
                              int h6) {
    return {ps.ox + static_cast<int>(gx * ps.s),
            ps.oy + static_cast<int>(gy * ps.s), ps.W(w6), ps.W(h6)};
}
// GL1: an authored dual berth as a widget rect (PageSpace::BX/BY, 640-design
// sizes) - exactly page_widget on the 640 rung, the rung's own record on the
// 800 one.
inline WidgetRect berth_rect(const PageSpace& ps, const B& b, int w6, int h6) {
    return {ps.BX(b), ps.BY(b), ps.W(w6), ps.W(h6)};
}

// The cursor pass's question (MgmtBook_CursorForHit 0x5FF080): does the
// point sit on a LIVE widget of the list? Every widget the click takes is
// live unless it is marked otherwise (Widget::live — the book's preserved
// cursor/click disagreements, each named at its layout site).
template <typename P>
bool live_at(const WidgetList& wl, P px, P py) {
    for (const Widget& w : wl.widgets())
        if (w.live &&
            point_in_rect(px, py, w.rect.x, w.rect.y, w.rect.w, w.rect.h) &&
            // A sprite-shaped record (0x6A1420) answers on its opaque pixels only.
            (!w.mask || w.mask(static_cast<int>(px), static_cast<int>(py))))
            return true;
    return false;
}

}  // namespace goc::game::ui::book
