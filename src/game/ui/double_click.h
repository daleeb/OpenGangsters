// The retail double-click pulse: the mouse thread 0x765550 and the poll 0x765760
// (thunk 0x408F03). A held left button stays held until it is up and the lock
// dword_902C78 has passed, which arms the deadline dword_902C7C = release time + the
// double-click time; a press before that deadline sets dword_7B3B78 for ONE frame and locks
// for four times the time. One latch per input stream, ticked once per frame before any
// consumer reads pulse() (WatchWindows::track and the book map both read it).
#pragma once

namespace goc::game::ui {

class DoubleClick {
public:
    // `down` = the left button is down (or just pressed) this frame; `now` in seconds.
    void step(bool down, double now, double window = 0.5, double lock = -1.0) {
        pulse_ = false;
        if (held_) {
            if (!down && lock_ < now) {
                held_ = false;
                until_ = now + window;
            }
        } else if (down) {
            held_ = true;
            if (until_ > now) {
                pulse_ = true;
                lock_ = now + (lock >= 0.0 ? lock : 4.0 * window);
            }
        }
    }
    bool pulse() const { return pulse_; }

private:
    double until_ = -1.0;   // dword_902C7C
    double lock_ = -1.0;    // dword_902C78
    bool held_ = false;
    bool pulse_ = false;    // dword_7B3B78, this frame
};

}  // namespace goc::game::ui
