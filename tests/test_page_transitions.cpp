// Rider pins (the fade remainder): the page-
// transition service (game/page_transitions.h) the menu, the street view
// and the session paths share — the deferred swap runs once at black, a
// begin mid-fade never loses its action, and the buffered click
// re-delivers ONE click on the first post-fade frame while every other
// input stays eaten.
#include <functional>
#include <string>
#include <vector>

#include "game/page_transitions.h"
#include "platform/sdl/sdl_platform.h"
#include "test_framework.h"

using goc::game::PageTransitions;
using goc::platform::InputFrame;

namespace {

constexpr double kFrame = 1.0 / 60.0;

// Tick until the fade-out lands at black; returns the frames it took.
int tick_to_black(PageTransitions& t) {
    int guard = 0;
    while (!t.at_black() && ++guard < 400) t.tick(kFrame);
    return guard;
}

}  // namespace

// The swap is DEFERRED to the at-black window: nothing runs at begin(), the
// frame driver takes the action exactly once at black, and the fade-in then
// returns the screen (active() clears once the ramp converges).
GOC_TEST(page_transitions_swap_runs_once_at_black) {
    PageTransitions t;
    EXPECT(!t.active());
    EXPECT(!t.take_pending());   // nothing pending while idle
    int runs = 0;
    t.begin(10, [&runs] { ++runs; });
    EXPECT(t.active());
    EXPECT(!t.at_black());
    EXPECT_EQ(runs, 0);
    // fade-out 10 = ceil(255/10) = 26 retail passes.
    EXPECT_EQ(tick_to_black(t), 26);
    EXPECT_EQ(runs, 0);   // black holds until the driver runs the swap
    std::function<void()> swap = t.take_pending();
    EXPECT(static_cast<bool>(swap));
    swap();
    EXPECT_EQ(runs, 1);
    EXPECT(!t.take_pending());   // taken once
    t.begin_in(5, 0);   // frontend page fade-in (0x63BD00 +0x11CC arm)
    int guard = 0;
    while (t.active() && ++guard < 400) t.tick(kFrame);
    EXPECT_EQ(guard, 51);   // fade-in 5 = 51 passes
    EXPECT_EQ(runs, 1);
}

// Defensive path: a transition requested while a fade already owns the
// screen runs its action at once instead of dropping it, and the pending
// swap of the running fade is left untouched.
GOC_TEST(page_transitions_begin_mid_fade_runs_immediately) {
    PageTransitions t;
    int first = 0, second = 0;
    t.begin(5, [&first] { ++first; });
    t.tick(kFrame);
    t.begin(10, [&second] { ++second; });
    EXPECT_EQ(second, 1);
    EXPECT_EQ(first, 0);
    tick_to_black(t);
    std::function<void()> swap = t.take_pending();
    EXPECT(static_cast<bool>(swap));
    swap();
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 1);
}

// (re-pin of): while a ramp blocks, every input is eaten - the page never sees it.
// What the devices keep is delivered after the ramp by the site's rule (0x765760 latch in game,
// the Win32 queue in the front end); with no site stated the ramp keeps nothing but the keys.
GOC_TEST(page_transitions_blocked_input_is_eaten) {
    PageTransitions t;
    t.begin(10, [] {});
    InputFrame a;
    a.clicked = true;
    a.click_x = 40.0f;
    a.click_y = 50.0f;
    a.escape = true;
    a.enter = true;
    a.right_clicked = true;
    a.text = "x";
    a.keys.push_back(goc::platform::Key::Left);
    a.pan_x = 3.0f;
    a.zoom_mul = 2.0f;
    t.filter_input(a);
    EXPECT(!a.clicked);
    EXPECT(!a.escape);
    EXPECT(!a.enter);
    EXPECT(!a.right_clicked);
    EXPECT(a.text.empty());
    EXPECT(a.keys.empty());
    EXPECT_EQ(a.pan_x, 0.0f);
    EXPECT_EQ(a.zoom_mul, 1.0f);
    tick_to_black(t);
    if (std::function<void()> swap = t.take_pending()) swap();
    t.begin_in(5, 0);
    int guard = 0;
    while (t.active() && ++guard < 400) {
        InputFrame mid;
        mid.clicked = true;
        t.filter_input(mid);
        EXPECT(!mid.clicked);
        t.tick(kFrame);
    }
    InputFrame post;   // no site keeps a click (no cursor thread, no front-end queue)
    t.filter_input(post);
    EXPECT(!post.clicked);
}

// Idle: filter_input passes input through untouched and apply() is the
// identity on the composed output.
GOC_TEST(page_transitions_idle_is_transparent) {
    PageTransitions t;
    InputFrame in;
    in.clicked = true;
    in.click_x = 7.0f;
    in.escape = true;
    in.text = "ab";
    t.filter_input(in);
    EXPECT(in.clicked);
    EXPECT_EQ(in.click_x, 7.0f);
    EXPECT(in.escape);
    EXPECT_EQ(in.text, std::string("ab"));
    std::vector<std::uint8_t> px = {10, 20, 30, 255, 200, 100, 50, 255};
    const std::vector<std::uint8_t> src = px;
    t.apply(px.data(), 2);
    EXPECT(px == src);
}

// B124: while the window is minimised no frame is shown and no fade runs; what waited behind it happens at once, one time.
GOC_TEST(b124_a_minimised_window_does_not_wait_for_the_fade) {
    for (const bool half_way : {false, true}) {
        PageTransitions t;
        int runs = 0;
        t.begin(10, [&runs] { ++runs; });
        if (half_way) t.tick(kFrame);
        EXPECT(t.active() && !t.at_black());
        const auto swap = t.skip();
        EXPECT(static_cast<bool>(swap));
        if (swap) swap();
        EXPECT_EQ(runs, 1);
        EXPECT(!t.active() && !t.take_pending());
        InputFrame in;
        in.escape = true;
        t.filter_input(in);
        EXPECT(in.escape);   // the next page gets its input
    }
}
