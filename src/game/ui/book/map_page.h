// The city-map page (right mode 2 / the left-2 City Maps SPREAD,).
//  the page is retail's own map child, the flat City Plan or
// Rooftop view (ui/book_map.h levels) rendered at design px into a window-px
// cache; the zoom strip (779-781, 0x5E52D0), the ten-slot filter strip (782-791,
// 0x4EBF00 / 0x754960 on the view's layer word) and the map client: an unarmed
// press moves nothing (the map children scroll on no client press); an
// armed order GRADES the
// pick (City Plan -> Rooftop) then STAGES its target through the target
// gate (game/target_gate.h). The cursor pick runs the click's own gates
// (ui::book_hover_live — the cursor/click agreement), so the map
// client's widget is laid out against the pass's point.
#pragma once

#include <functional>

#include "game/ui/book/book_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/legend_windows.h"

namespace goc::core {
class CityGrid;
}

namespace goc::game {
class Session;
}

namespace goc::game::ui::book {

// The map child rect (640 space): the right page, or the FULL-SPREAD rect
// when the City Maps section is up (left mode 2 — retail 706 ->
// setMode(2,2), child rect (44,40,553x419) [MSS] §5).
struct BookMapRect {
    int x, y, w, h;
};
inline BookMapRect book_map_rect(const BookState& st) {
    if (st.left_mode == BookLeft::Map) return {44, 40, 553, 419};
    return {325, 40, 273, 419};
}

// The client rect of the active rung's record, in window px.
inline WidgetRect book_map_wrect(const BookState& st, const PageSpace& ps) {
    const ui::BMapRect& r =
        st.left_mode == BookLeft::Map ? ui::kBMapSpread : ui::kBMapRight;
    const int x = ps.hi ? r.x8 : r.x6, y = ps.hi ? r.y8 : r.y6;
    const int w = ps.hi ? r.w8 : r.w6, h = ps.hi ? r.h8 : r.h6;
    return {ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
            ps.oy + static_cast<int>(static_cast<float>(y) * ps.s),
            static_cast<int>(static_cast<float>(w) * ps.s),
            static_cast<int>(static_cast<float>(h) * ps.s)};
}
// The view transform for the current scroll target (st.map_cx/cy, world px) and
// level: the retail centre (0x4EBB10 / 0x754180) and clamp (0x4EB1A0 / 0x753910).
// grid null = no clamp.
ui::BookMapProj book_map_proj(const BookState& st, const PageSpace& ps,
                              const core::CityGrid* grid);

// Recode widget ids for the map client (the strips keep the retail ids).
inline constexpr int kMapZoomId0 = 779;     // + 0..2
inline constexpr int kMapFilterId0 = 782;   // + 0..8 (masks 0x4EBF00)
inline constexpr int kMapClearId = 791;
inline constexpr int kMapClientId = 0x2200;

class MapPage {
public:
    MapPage(const BookContext& bx, Session& session)
        : legends(bx.app.assets), bx_(bx), session_(session) {}

    // Is the map up (the right page or the City Maps spread)?
    bool up() const {
        return bx_.st.right_mode == BookRight::Map ||
               bx_.st.left_mode == BookLeft::Map;
    }

    // The strips + the map client, in the click chain's order. (px,py) =
    // the pass's point: the client's live flag (the armed grading) and its
    // click read it.
    void layout(const PageSpace& ps, WidgetList& wl, float px,
                float py) const;
    // Rebuild the tile cache when dirty / resized, blit it, then the unit
    // layer, the viewport rect and the strips (mx,my = the draw-time mouse,
    // the zoom strip's hover faces).
    void draw(const BookPaint& p, float mx, float my) const;
    // Post the hovered zoom / filter strip item to the book's Tooltip clock, ahead of
    // the page draws (the clock runs once per frame at the first draw that asks).
    void post_tips(const PageSpace& ps, float mx, float my) const;
    // (8), per frame: 0x754E30's track / release over the map client
    // while an area page is armed or the Lieutenant's Area layer is on with a
    // lieutenant's card. True on the release of a real drag: the
    // shell swallows that click.
    bool band_step(const PageSpace& ps, float press_x, float press_y, float mx,
                   float my, bool latched, bool released, bool lmb_down);
    // Per frame: the map child's held-button service (0x4EC770,
    // 0x754E30) for a press that began on the client through the plain path.
    void plain_hold(const PageSpace& ps, float mx, float my, bool lmb_down, bool active);

    // LEGEND-BOOK: the filter strip's Controlled Businesses / Business Types lists. 0x5E5C40 cases
    // 5 / 9 call the map child's own toggle (0x4025D6 -> 0x754960; the plan child 0x4EBF00), which
    // opens the legend window the two full-screen views have, and the child's draw reads its pick.
    // Per frame, ahead of the draw: open / close with the layer word, and redraw the plan when a
    // pick moved. CHOICE (named): (400,70) is taken on the page's canvas, which is the screen at
    // 640x480 and 800x600.
    void legend_sync(const PageSpace& ps, int fb_h, int S) const;
    void legend_draw(present::Framebuffer& fb, int S) const;
    // One input frame: the press (0x544700 / 0x5FAAF0 / 0x6FF460), the held ids. True from a press
    // on a window until the button is up: the page under it sees none of it.
    bool legend_input(const platform::InputFrame& in, int S);
    mutable LegendWindows legends;

private:
    bool legend_press_ = false;
    // (mx, my) = the draw-time pointer (window px): the Set Up hover
    // rect on the Rooftop level (setup_hover, 0x756790).
    void rebuild(const PageSpace& ps, float mx, float my) const;
    // The book's City Plan child exists (0x414BA0 builds it on a
    // map page with none; the refresh-all 0x4EB070 runs at that create).
    mutable bool plan_child_live_ = false;
    mutable std::uint32_t plan_window_ = 0;   // the management window it was built in (BookState::map_window)
    bool armed_live(const PageSpace& ps, float mx, float my) const;
    void armed_click(const PageSpace& ps, float cx, float cy) const;
    // The unarmed, layer-off press - the City Plan child's block
    // label (0x4EC3D0) or the Rooftop child's name chip / business popup
    // (0x754420); nothing moves.
    void plain_press(const PageSpace& ps, float cx, float cy) const;
    void plain_service(const PageSpace& ps, float cx, float cy) const;
    void area_toggle(int c0, int r0, int c1, int r1) const;
    // (person click): an armed person page's press at fine cell (fc, fr).
    void person_click(int fc, int fr, bool on_map) const;
    void goto_press(int fc, int fr, bool on_map) const;
    // 0x5B7AD0 + 0x5B85F0 after a selection change on a person page.
    void person_pick_refresh() const;
    // The card's lieutenant while the Lieutenant's Area layer is on.
    std::size_t lt_area_lieutenant() const;
    // The armed card's own band is enabled (+432): an area
    // pick mode, not switched dead by the layer, and not cleared by the layer
    // standing on without a lieutenant (0x756FE0).
    bool card_band_live() const;
    // `cue` = false when the press also stages a card, which clicks.
    void lt_area_click(const PageSpace& ps, float cx, float cy, bool cue = true) const;

    const BookContext& bx_;
    Session& session_;
};

}  // namespace goc::game::ui::book
