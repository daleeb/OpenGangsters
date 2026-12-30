// The street view's floating windows as ONE stack of
// Windows — a Window is a Screen (game/ui/screen.h: layout / draw / hit /
// click) bound to a stack slot. The frame driver lays the stack out once
// per frame, routes the press, asks it for the cursor and paints it; the
// windows no longer reach into run()'s scope.
//
// (flagged behaviour change): ONE z-order, retail's window list
// (the doubly-linked z-list
// dword_80CA1C, create 0x62CC00 inserts at the top, raise 0x62E830; the
// frame driver 0x62D850 hit-scans front-to-back for the hovered panel —
// And draws back-to-front). Click routing, the
// cursor pick and the paint all walk the SAME list now (kept three
// disagreeing orders: the plaque and the watch windows took presses before
// the reader but painted behind it; the cursor ladder never asked the
// watch windows or the clock). The list's bands, bottom to top:
//  - the street view's strip (the full-screen view = the bottom-most
//    window, type 2);
//  - the clock (world layer: its hit-test runs after ALL panels, 0x62D850
//    So it sits under every floating window);
//  - the floating windows, in a live z-order: a new window enters at the FRONT
//    (the factory 0x62CC00 links it before head->next; the stack polls
//    each window's is_up() / open stamp in sync() and raises the opened one) and a
//    window that consumes a left OR right press is raised to the front (0x7357E0
//    sets the raise flag +0x08 on any button press inside; the driver raises it,
//    0x62D850). Nothing is pinned: the week-ended window (type 18) and the
//    quit dialog (type 17) are plain list windows (0x62CC00 creates every one at the
//    front; 0x738EB0 / 0x65FA00 send nothing back). The quit dialog alone takes the
//    modal grab (+0x3C, 0x62D850): while it is up the press and the cursor
//    ask only it (and the clock). The watch windows are one z entry EACH (a type-6
//    window is its own node), the tag list one more;
//  - the tooltips (the chip, the popup captions): the cursor pass paints the hovered
//    panel's tooltip text AFTER the draw pass, so they paint over every
//    window and never take input.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "game/ui/screen.h"

namespace goc::game::ui {

using Window = Screen;

enum class WindowId : std::uint8_t {
    WeekEnd,       // week-ended interstitial (type 18)
    Plaque,        // pre-week planning plaque
    Watch,         // the person watch windows (their own inner z-order)
    Reader,        // telegram reader (type 21)
    Toast,         // telegram arrival toast
    BizPopup,      // business info popup (case 10)
    BizTooltip,    // the popup's hover captions
    Chip,          // plan-view tooltip chip
    Clock,         // the clock window
    Strip,         // The street view's icon strip (world_strip.h)
    Quit,          // The quit dialog (type 17, quit_dialog.h)
};
inline constexpr std::size_t kWindowCount = 11;

// The initial z-order, FRONT-to-back (the old paint order reversed).
inline constexpr std::array<WindowId, kWindowCount> kInitialZ = {
    WindowId::BizTooltip,  WindowId::Chip,     WindowId::Quit,
    WindowId::WeekEnd,
    WindowId::Reader,      WindowId::Plaque,
    WindowId::Toast,       WindowId::Watch,    WindowId::BizPopup,
    WindowId::Clock,       WindowId::Strip};
// The pinned bands (everything else floats and raises on a press).
constexpr bool is_tooltip(WindowId id) {
    return id == WindowId::BizTooltip || id == WindowId::Chip;
}
constexpr bool is_pinned(WindowId id) {
    return is_tooltip(id) || id == WindowId::Clock || id == WindowId::Strip;
}

// The cursor slot over the open city when no window claims the point.
inline constexpr int kClientCursor = 10;

// One z entry: a single-instance window has one (key 0); a multi-instance window (the watch
// windows) one per instance key.
struct ZEntry {
    WindowId id = WindowId::Strip;
    std::uint32_t key = 0;
    std::uint64_t seen = 0;   // the open / raise stamp this entry last honoured
};

class WindowStack {
public:
    WindowStack() { reset_order(); }

    void bind(WindowId id, Window& w);
    Window* get(WindowId id) const {
        return wins_[static_cast<std::size_t>(id)];
    }

    // Lay every bound window out for the frame (after the client resize
    // has picked the chrome tier), then sync().
    void layout(const FrameContext& fc);
    // Route a press front-to-back; the consuming window's id (nullopt =
    // the press falls through to the city). A consuming floating window is
    // raised to the front (0x7357E0 -> 0x62E830).
    std::optional<WindowId> click(FrameContext& fc, float x, float y);
    // D: a right press raises the front-most floating window whose hit answers (0x7357E0
    // L18: the right OR left button). The window's own right-button action stays its own.
    std::optional<WindowId> press_right(const FrameContext& fc, float x, float y);
    // The cursor slot the windows show at (x,y); kClientCursor when none
    // claims it (the caller's armed-mode override applies then).
    int cursor(const FrameContext& fc, float x, float y) const;
    // The first window (front to back) answering the point - the
    // 0x62D850 loop's hovered window. The optional key distinguishes
    // individual cameras from the tagged list, which share WindowId::Watch.
    std::optional<WindowId> topmost(const FrameContext& fc, float x,
                                    float y, std::uint32_t* key = nullptr) const;
    // Paint back-to-front.
    void draw(FrameContext& fc);

    // A: poll the windows for opens (is_up() edge down -> up, a newer open_stamp(), a new
    // instance) and link each at the front, in stamp order (0x62CC00); drop the entries of
    // instances that are gone. Runs at the head of click / press_right / cursor / draw and after layout.
    void sync() const;

    // The live z-order, front-to-back (one id per entry: a multi-instance window repeats).
    std::vector<WindowId> z_order() const;
    // The entries, front-to-back.
    const std::vector<ZEntry>& entries() const { return z_; }
    // Raise a floating window's entry (key 0) to the front (no-op for a pinned one) - 0x62E830.
    void raise(WindowId id, std::uint32_t key = 0);
    // Back to kInitialZ (a session build: retail rebuilds the window list,
    // Level_InitSession 0x72BA90).
    void reset_order();

private:
    // Index of the first non-tooltip entry (the floating band starts there).
    std::size_t band_start() const;
    void bring_to_front(WindowId id, std::uint32_t key, std::uint64_t seen) const;
    const Window* grabber() const;

    std::array<Window*, kWindowCount> wins_{};
    mutable std::vector<ZEntry> z_;
    mutable std::array<bool, kWindowCount> was_up_{};
    mutable std::array<std::uint64_t, kWindowCount> seen_stamp_{};
};

// Transitional adapter: a Window over callables, for a window whose code
// has not moved into a module yet (the stack can hold it meanwhile).
class FnWindow final : public Window {
public:
    std::function<void(FrameContext&)> on_draw;
    std::function<int(const FrameContext&, float, float)> on_hit;
    std::function<bool(FrameContext&, float, float)> on_click;

    void draw(FrameContext& fc) override {
        if (on_draw) on_draw(fc);
    }
    int hit(const FrameContext& fc, float x, float y) const override {
        return on_hit ? on_hit(fc, x, y) : -1;
    }
    bool click(FrameContext& fc, float x, float y) override {
        return on_click ? on_click(fc, x, y) : false;
    }
};

}  // namespace goc::game::ui
