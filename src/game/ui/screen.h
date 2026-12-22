// The screen contract. A screen builds ONE widget list per
// frame in layout() and every later pass of that frame consumes it: draw
// paints it, hit answers the cursor pick, click routes the press. The
// floating windows are the first implementers (a Window is a Screen
// in the z-ordered stack); the menu, the book and the street view follow.
#pragma once

#include <cstdint>
#include <vector>

#include "game/frame_context.h"
#include "game/ui/widget.h"

namespace goc::game::ui {

// One process-wide open clock. Retail's window factory 0x62CC00 links every new window
// at the front of the z-list, so "opened later" = "paints / answers first". A window
// takes a stamp from here when it is created or re-targeted (the recycle raise of 0x752820 L160 /
// 0x752BD0 L170), and the window stack (window_stack.h) raises it to the front on the next sync.
inline std::uint64_t next_open_stamp() {
    static std::uint64_t clock = 0;
    return ++clock;
}

// One z entry of a window that is many windows in retail (the type-6 watch windows).
struct ZInstance {
    std::uint32_t key = 0;     // stable per instance
    std::uint64_t stamp = 0;   // next_open_stamp() when opened / recycled
};

class Screen {
public:
    virtual ~Screen() = default;

    // Lay out this frame's widget list. Runs once per frame once the frame's
    // constants are known (client size, chrome tier, fonts) and reads ONLY
    // those: state a later phase of the same frame can still change (a
    // timer, an arrival, a drag follow) is read live by draw / hit / click
    // (immediate mode), so every pass sees the state it runs against.
    virtual void layout(const FrameContext& fc) { (void)fc; }
    // Paint into fc.fb; a no-op while the screen is down.
    virtual void draw(FrameContext& fc) = 0;
    // The cursor slot the screen shows at window point (x,y) — the
    // wnd_cursor_for_hit 0x735F80 mapping: 8 arrow (live widgets, close
    // boxes), 9 deny (dead slots, an immovable title), 10 the client
    // crosshair, 11 move (a movable title); -1 = the point misses it.
    virtual int hit(const FrameContext& fc, float x, float y) const {
        (void)fc; (void)x; (void)y;
        return -1;
    }
    // Route a press at (x,y); true = consumed (the routing walk stops).
    virtual bool click(FrameContext& fc, float x, float y) {
        (void)fc; (void)x; (void)y;
        return false;
    }
    // GAPBOOK: the Help.dat record id the window's vt+0x78 answers for the
    // zone under (x,y) - 0x7368C0 hands it to the help window 0x589F90 on a press in help
    // mode (dword_7C0BD8). 0 = no topic ("Sorry, No help available on this topic."), the answer
    // of every window whose vt+0x78 returns 0 (week box 0x43DE10, quit 0x5A8D30, clock 0x7669C0).
    virtual int help_id_at(const FrameContext& fc, float x, float y) const {
        (void)fc; (void)x; (void)y;
        return 0;
    }

    // ---- the window stack's view of a window ----------------------------------------
    // The window exists now (retail: it is a node of the z-list). The stack raises a window to
    // the front on the edge down -> up (0x62CC00). Default: never raised by an edge.
    virtual bool is_up() const { return false; }
    // A re-open without a down edge (the popup follows another master cell, 0x752BD0): a
    // stamp above the one the stack last saw raises the window again. 0 = never.
    virtual std::uint64_t open_stamp() const { return 0; }
    // The modal grab (+0x3C -> 0x62D850): while true, only this window (and the clock,)
    // are asked for a press and the cursor.
    virtual bool grabs() const { return false; }
    // A window that stands for several z entries (one per instance). The stack then owns one entry
    // per `z_instances()` key and routes draw / hit / click / right press through the *_instance
    // calls; `draw` / `hit` / `click` stay the whole-window versions (their own z by stamp).
    virtual bool multi_instance() const { return false; }
    virtual void z_instances(std::vector<ZInstance>& out) const { (void)out; }
    virtual void draw_instance(FrameContext& fc, std::uint32_t key) { (void)fc; (void)key; }
    virtual int hit_instance(const FrameContext& fc, std::uint32_t key, float x, float y) const {
        (void)fc; (void)key; (void)x; (void)y;
        return -1;
    }
    virtual bool click_instance(FrameContext& fc, std::uint32_t key, float x, float y) {
        (void)fc; (void)key; (void)x; (void)y;
        return false;
    }
    // The stack raised instance `key` to the front (0x62E830) with this stamp.
    virtual void on_raised(std::uint32_t key, std::uint64_t stamp) { (void)key; (void)stamp; }

    // This frame's widget list (empty for a screen without widgets).
    const WidgetList& widgets() const { return widgets_; }

protected:
    // mutable: hit() is the hover pass and refreshes the widgets' hover
    // flags — presentation state, not the screen's model.
    mutable WidgetList widgets_;
};

}  // namespace goc::game::ui
