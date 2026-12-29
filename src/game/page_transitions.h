// Page transitions as ONE app-level service
// (rider; the `fade_transition` remainder): the fade ramp, the
// deferred page swap and the buffered click, which were run() locals
// the menu, the street view and the session paths all reached through one
// `fade_transition` lambda. Screens take a reference and call begin().
//
// Retail runs BLOCKING palette ramps at every page transition (fade-out
// 0x5D0030 / fade-in 0x5CFD20 stall the frame loop
// consequences). The recode must NOT block the fixed-step frame
// loop, so the same ramps run as PRESENTATION frames: a transition begins
// a fade-out (input eaten, page still rendered), the page swap (the
// deferred action, possibly a blocking load or a video reel) runs at
// black, then the new page fades in. The transfer runs on the composed
// output at the frame tail (present::TransitionFade) — the sim scheduler
// is never gated on fade state (sim-inert; the pause choreography at each
// site matches today's instant transitions). Fade-in steps are inferred
// from the post-swap state exactly like retail: game view = step 7 +
// 2-frame arm (0x46FAD0/0x729CB0 -> 0x62CB30), frontend pages = step 5
// (0x63BD00 +0x11CC arm) — the frame driver picks them (it owns the app
// state the choice reads).
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "present/fx/transition_fade.h"

namespace goc::platform {
struct InputFrame;
}

namespace goc::game {

// Where a fade runs decides what the blocked UI thread does with the
// input that arrives meanwhile and what else it stops (spec 1b-1c;
// 0x765550 / 0x765760 DI mouse latch, 0x765000 key buffer, Win32 queue in the
// front end, 0x729CB0 0x46FAD0 sim lock).
struct FadeSite {
    // In game with the cursor thread polling (0x62EED0, dword_7B3B7C == 0): a
    // press inside the ramp is OR-latched and read once by the first
    // post-fade 0x765760 at the post-fade pointer. False (0x738AA0 book
    // fades set dword_7B3B7C = 1): no latch, a press + release is lost.
    bool cursor_live = false;
    // The game-view fade-in holds CriticalSection (0x729CB0 @0x729D36; the
    // management window's draw 0x46FAD0 runs wholly inside it): no sim tick
    // during the In phase.
    bool sim_lock = false;
    // The front end is Win32 controls: clicks / keys wait in the thread's
    // queue and are dispatched after the ramp.
    bool frontend = false;
};

class PageTransitions {
public:
    // A transition: fade the current frame out at `out_step` (retail 10 =
    // menu / in-game page swaps, quit, credits; 5 = the session teardown and
    // the outcome reel) and run `swap` once at black. Defensive: a begin
    // while a fade already owns the screen runs `swap` at once (input is
    // eaten mid-fade, so this cannot normally happen; the action is never
    // lost).
    void begin(int out_step, std::function<void()> swap);
    // A begin / begin_in that states its own site (0x738AA0 sets
    // dword_7B3B7C = 1: the cursor thread is off for its fades). The site
    // lives until the ramp ends.
    void begin(int out_step, const FadeSite& site, std::function<void()> swap) {
        const bool was_active = fade_.active();
        begin(out_step, std::move(swap));
        if (was_active) return;   // the defensive path ran the swap at once
        site_ = site;
        site_set_ = true;
    }
    void begin_in(int step, int hold_frames, const FadeSite& site) {
        begin_in(step, hold_frames);
        site_ = site;
        site_set_ = true;
    }
    // The site in force: the one the transition stated, else `dflt`.
    FadeSite site_or(const FadeSite& dflt) const { return site_set_ ? site_ : dflt; }
    // A continuation run once when the CURRENT fade-in has converged
    // (retail's synchronous chains inside 0x738AA0 / 0x72C570: the next step
    // starts after the blocking 0x5CFD20 returns).
    void after_in(std::function<void()> then) { then_ = std::move(then); }
    std::function<void()> take_then() {
        if (!then_ready_) return nullptr;
        then_ready_ = false;
        std::function<void()> t = std::move(then_);
        then_ = nullptr;
        return t;
    }
    // A fade-IN alone (from idle or black): the boot's first page, the
    // at-black re-entry, the briefing's hard-cut slide change (retail
    // +0x11CC arm — 0x5CFD20 blanks to black first).
    void begin_in(int step, int hold_frames) {
        fade_.begin_in(step, hold_frames);
        site_set_ = false;
        // The page of the first In frame is drawn live (and becomes the
        // frozen image); the previous frame belongs to the page that left.
        if (hold_frames <= 0) snap_valid_ = false;
    }

    // B127: the presses kept during a fade belong to the screen that is gone.
    void forget_input() {
        latch_left_ = latch_right_ = false;
        keys_.clear();
        key_events_ = 0;
        fe_clicks_.clear();
    }

    // A fade owns the screen.
    bool active() const { return fade_.active(); }
    // The UI thread is inside a palette ramp (0x5D0030 / 0x5CFD20):
    // phase Out or In only. Black and HoldIn are ordinary frames drawn at
    // black (0x729CB0 arm counters), their input is live.
    bool blocking() const {
        return fade_.phase() == present::TransitionFade::Phase::Out ||
               fade_.phase() == present::TransitionFade::Phase::In;
    }
    // The sim thread cannot enter CriticalSection: no tick.
    bool sim_locked(const FadeSite& dflt) const {
        return site_or(dflt).sim_lock &&
               fade_.phase() == present::TransitionFade::Phase::In;
    }
    // The held image is what this frame shows - the page's tick /
    // update / draw do not run (the UI thread is inside the ramp, 0x5D0030 /
    // 0x5CFD20). False on the first In frame of a page drawn live and when a
    // window resize left no image of this size.
    bool frozen(std::size_t px_count) const {
        return blocking() && snap_valid_ && snap_.size() == px_count * 4;
    }
    // The fade-out completed: the frame driver runs the pending swap now.
    bool at_black() const { return fade_.at_black(); }

    // Frame driver, once per frame: advance the ramp.
    void tick(double dt) {
        const bool was_in = fade_.phase() == present::TransitionFade::Phase::In;
        fade_.tick(dt);
        if (!fade_.active()) site_set_ = false;
        if (was_in && !fade_.active() && then_) then_ready_ = true;
    }
    // Frame driver, at black: hand over the deferred swap (empty when none
    // is pending); the caller runs it, honours a quit raised inside it,
    // re-stamps its frame clock (the swap may block for seconds), then arms
    // the fade-in with begin_in.
    std::function<void()> take_pending();
    // B124: no frame is shown (the window is minimised): the fade ends here, and the caller runs its swap.
    std::function<void()> skip() {
        fade_.cancel();
        site_set_ = false;
        if (then_) then_ready_ = true;
        return take_pending();
    }
    // Frame driver, after the tick: input layer (replaces the
    // buffered-click middle path). Retail's ramps BLOCK the UI thread, so
    // while blocking() the frame's input never reaches the page; what the
    // devices do meanwhile is delivered afterwards by the site's rule:
    //  - in game, cursor thread live: presses are OR-latched (left / right
    //    once each) and raised on the first free frame at the CURRENT pointer
    //    (0x765760);
    //  - in game, cursor frozen (0x738AA0): no latch (a press + release
    //    inside the ramp is lost);
    //  - front end: every click is queued with its own coordinates and
    //    delivered one per free frame; clicks queued during a fade-OUT are
    //    destroyed with the page the swap replaces (take_pending);
    //  - keys: replayed in order on the first free frame while they fit the
    //    10-item DI buffer (a tap = 2 events, 0x765000: an overflowed
    //    read is lost whole), else dropped.
    // Wheel / pan / pad do nothing during a blocking phase (the street does
    // not run). Black and HoldIn frames pass input through. `dflt` is the
    // site by app state; a site stated at begin wins.
    void filter_input(platform::InputFrame& in, const FadeSite& dflt);
    void filter_input(platform::InputFrame& in) { filter_input(in, FadeSite{}); }
    // Present tail, page frame not blocked: remember the composed frame
    // (pre-fade) - the image a following fade-out / fade-in holds still.
    void remember(const std::uint8_t* rgba, std::size_t px_count);
    // Present tail while blocking(): overwrite the composed frame with the
    // held image. False (and the live frame stays) when none of this size
    // exists - a window resize mid-fade.
    bool freeze(std::uint8_t* rgba, std::size_t px_count) const;
    // Present tail: the decision both ends of the frame tail share.
    void present_prepare(std::uint8_t* rgba, std::size_t px_count) {
        if (frozen(px_count)) {
            freeze(rgba, px_count);
        } else {
            remember(rgba, px_count);
        }
    }
    // Present tail: the frame-tail ramp on the composed RGBA output (in
    // place; identity while idle).
    void apply(std::uint8_t* rgba, std::size_t px_count) const {
        fade_.apply(rgba, px_count);
    }

private:
    present::TransitionFade fade_;
    std::function<void()> pending_;   // page swap; runs once at black
    struct ClickAt { float x, y; };
    struct KeyEvt {
        enum class Kind : std::uint8_t { Named, Escape, Enter, Space, Backspace, Text, Place };
        Kind kind;
        std::uint8_t key = 0;   // platform::Key for Named
        std::string text;       // Kind::Text, and Place's keys
    };
    std::deque<ClickAt> fe_clicks_;   // front end: queued clicks, in order
    bool latch_left_ = false;         // in game: OR-latched presses (0x765550)
    bool latch_right_ = false;
    std::vector<KeyEvt> keys_;        // buffered key events, in order
    int key_events_ = 0;              // DI items so far (tap = 2)
    std::vector<std::uint8_t> snap_;  // the held image (composed RGBA)
    bool snap_valid_ = false;
    FadeSite site_;
    bool site_set_ = false;
    std::function<void()> then_;      // after_in continuation
    bool then_ready_ = false;
};

}  // namespace goc::game
