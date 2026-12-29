// The street view's small floating overlays, moved out of app.cpp's
// run() as Screens for the window stack (game/ui/window_stack.h): the
// week-ended interstitial, the pre-week planning plaque and the plan-view
// tooltip chip. Each keeps its state public — the frame driver's rollover,
// timers, Esc ladder and session reset still write it (moves those).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "game/app_assets.h"
#include "game/ui/screen.h"

namespace goc::core {
class World;
}
namespace goc::platform {
struct InputFrame;
}

namespace goc::game::ui {

// ---- week-ended interstitial (factory type 18, ctor 0x43DCE0 / update
// 0x43DE20): spawned at the rollover; RETURN / the OK widget (408) / the
// 300-tick auto-advance opens the management book on the newspaper.
// There is no other exit — 0x43DE20 never reads ESC, and the sim
// stays parked on the week-complete latch city+0x16E8 throughout.
struct WeekEnd {
    bool active = false;
    std::uint32_t week = 0;
    double t = 0.0;                 // auto-advance timer (seconds)
    bool ok = false;                // OK widget (408) released over it (2.17:
                                    // interactive play waits for the
                                    // player; only autoplay soaks keep
                                    // the 9 s auto-advance)
    bool ret_fired = false;         // RETURN released (0x43DE20)
};

// The interstitial's inputs for one frame.
struct WeekEndInput {
    bool ok = false;           // widget 408 released
    bool return_key = false;   // RETURN (byte_8FCC2C)
    bool escape = false;       // read by nothing
    bool attract_due = false;  // the attract/autoplay auto-advance
};

// True when the interstitial advances into the book (every retail exit of
// 0x43DE20 calls the book open 0x4045FC; none returns to the street).
inline bool week_end_advances(const WeekEndInput& in) {
    return in.ok || in.return_key || in.attract_due;
}

// The window is the MessageWindow of factory type 18 (ctor 0x43DCE0 over 0x4A5480, text +
// one button by 0x4A5830 mode 0): a 200-wide client, "Week N has ended.", Buttons.spr fr 10 / 11, cap
// fr 18 (this[17] = 3: no close box, 402 over the whole bar, draggable), pal 245 fill, pal 76 ink.
class WeekEndWindow final : public Screen {
public:
    static constexpr int kOkId = 408;         // the OK button (0x4A5EE0)

    explicit WeekEndWindow(const AppAssets& assets) : assets_(assets) {}

    WeekEnd state;

    // Outer top-left (screen px): centred (0x4A6010 / 0x736B90: x down to 4), or where the title drag left it.
    void origin(const present::Framebuffer& out, int S, int& x, int& y) const;
    // The OK button (window px).
    WidgetRect ok_rect(const present::Framebuffer& out, int S) const;
    // Client size (design px) for the current text and art.
    void client_size(int& cw, int& ch) const;

    // 0x43DE20 (vt+0x0C), one frame: RETURN held = the face down + the UI click once per arm, released =
    // advance; LMB on 408 latches, released over 408 = advance (not while hovered elsewhere); the title
    // drags. Returns true on a frame the UI click (0x40745A -> 0x739130) plays.
    bool update(const FrameContext& fc, const platform::InputFrame& in, bool text_focus);

    // Created at the front by 0x65FA00 L230 (type 18, afterSlot -1), no grab (1c).
    bool is_up() const override { return state.active; }
    void layout(const FrameContext& fc) override;
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

private:
    struct Geo { int x = 0, y = 0, cw = 0, ch = 0, bx = 0, by = 0; };
    Geo geo(int sw, int sh) const;
    int code_at(int S, const present::Framebuffer& fb, float x, float y) const;
    void reset_latches();

    const AppAssets& assets_;
    bool placed_ = false;
    int px_ = 0, py_ = 0;                 // dragged outer position (design px)
    int seen_w_ = 0, seen_h_ = 0;         // the picture's size at the last update (B107)
    bool face_down_ = false;              // +0x118 bit 0x80
    bool ret_latch_ = false;              // +388
    bool pressed_ = false;                // +392
    int latched_code_ = 0;                // +0xD4
    bool dragging_ = false;
    int last_x_ = 0, last_y_ = 0;
};

// ---- PRE-WEEK PLANNING plaque (world layer, top-centre): the week line +
// the bracketed begin-week hotspot, a view-side GO command that requests the
// week start (retail FSM state 4) and raises the "Begin the Working Week?"
// confirm over the management book. A recode surface until
// retires it.
class PlanningPlaque final : public Screen {
public:
    static constexpr int kBeginId = 1;   // the begin-week hotspot (recode)
    // The "TAB: ASSIGN ORDERS" prefix is gone with the TAB key
    // (the planning book no longer closes to the city; this plaque is now
    // reached only through the QA book toggle; closed the two
    // live leaks: the interstitial's Esc skip and a planning-phase load
    // that resumed on the street).
    static constexpr const char* kPre = "";
    static constexpr const char* kBtn = "[ BEGIN THE WORKING WEEK ]";
    // Under the street window's title bar and strip.
    static constexpr int kTop = 57;

    // `book_open` / `week_end` are read live (the plaque hides under the
    // book and the interstitial); `on_begin` is the begin-week confirm.
    PlanningPlaque(const core::World& world, const AppAssets& assets,
                   const bool& book_open, const WeekEnd& week_end,
                   std::function<void()> on_begin)
        : world_(world), assets_(assets), book_open_(book_open),
          week_end_(week_end), on_begin_(std::move(on_begin)) {}

    // The begin-week hotspot (window px).
    WidgetRect button_rect(const present::Framebuffer& out) const;

    bool is_up() const override { return up(); }
    void layout(const FrameContext& fc) override;
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

private:
    bool up() const;

    const core::World& world_;
    const AppAssets& assets_;
    const bool& book_open_;
    const WeekEnd& week_end_;
    std::function<void()> on_begin_;
};

// ---- plan-view tooltip chip (planview_click 0x754420 / tooltip 0x754570):
// the first click on a cell shows a name chip anchored above the click
// point for 4 s; a second click on the same cell — or on the chip itself,
// which acts as a button — opens the info window (the street click arms
// and fires it; this Screen paints it).
struct ChipState {
    bool active = false;
    int fc = 0, fr = 0;          // armed cell (dword_902C6C)
    double expire = 0.0;         // seconds left (4.0 at arm)
    int x = 0, y = 0, w = 0, h = 0;   // chip rect (screen px)
    std::string label;
};

class TooltipChip final : public Screen {
public:
    explicit TooltipChip(const AppAssets& assets) : assets_(assets) {}

    ChipState state;

    void draw(FrameContext& fc) override;

private:
    const AppAssets& assets_;
};

}  // namespace goc::game::ui
