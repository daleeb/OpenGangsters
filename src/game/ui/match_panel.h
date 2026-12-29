// ..16: what a multiplayer match shows over the book and the street: a strip at the top (planning
// time, who still plans, who paused, who wants the clock faster) and the chat. Nothing here reaches the
// simulation.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "game/mp/protocol.h"
#include "present/views/iso_view.h"

namespace goc {
namespace core { class World; }
namespace platform { struct InputFrame; }
namespace game { class SprFont; namespace mp { class Match; class MpGame; } }
}

namespace goc::game::ui {

using SeatNames = std::array<std::string, mp::kMaxSeats>;

// "Anna, Bo" for a mask of seats; `me` reads "you".
std::string seat_names(const SeatNames& names, std::uint8_t mask, int me = -1);
// 0:07, 2:31, 1:05:00; the last second shows until it is over.
std::string clock_text(std::uint32_t ms);

struct MatchStrip {
    std::vector<std::string> lines;      // none = nothing to show
    bool urgent = false;                 // the last half minute of planning
};
MatchStrip match_strip(const mp::Match& m, const core::World& w, const SeatNames& names);
// What the match stands still for, in place of the above; no lines = it does not.
MatchStrip missing_strip(const mp::MpGame& g, const SeatNames& names);
void draw_match_strip(present::Framebuffer& fb, const SprFont& font, const MatchStrip& s);

// The spoken warnings: the text once when 60, 30 and 10 seconds are left, else "".
class PlanningWarnings {
public:
    std::string update(std::uint32_t week, bool known, std::uint32_t left_ms);

private:
    std::uint32_t week_ = 0;
    int told_ = 0;                       // seconds of the last one; 0 = none this week
};

// The questions a match asks over the book and the street: what quitting shall mean, and (the host's)
// what to do when a player has not come back.
class LeaveBox {
public:
    enum class Choice : std::uint8_t { none, give_up, leave, wait, go_on };
    void open_missing(const std::string& who);
    // `out`: his gang is beaten already, so there is nothing to give up.
    void open(bool host, bool out);
    void close() { rows_.clear(); }
    bool active() const { return !rows_.empty(); }
    bool missing() const { return active() && missing_; }
    // While it is up all input is its own. Esc = go on playing, or wait two more minutes.
    Choice input(platform::InputFrame& in, int fb_w, int fb_h);
    void draw(present::Framebuffer& fb, const SprFont& font) const;
    struct Rect { int x, y, w, h; };
    Rect row_rect(std::size_t row, int fb_w, int fb_h) const;

private:
    struct Row { std::string text; Choice choice; };
    std::string title_;
    std::vector<Row> rows_;
    bool missing_ = false;
    float mx_ = -1.0f, my_ = -1.0f;
};

// `text` in rows no wider than `width`, broken at spaces where it can be.
std::vector<std::string> break_rows(const SprFont& font, const std::string& text, int width, float scale);

// The chat. F12 writes to everybody, F9 / F10 / F11 to one of the others, in the order of their gangs;
// Enter sends, Tab or Esc closes. (The original: 0x625D70, 0x625FB0; F9 is the manual outside a match.)
class ChatBox {
public:
    static constexpr double kShownSeconds = 12.0;
    static constexpr std::size_t kHistory = 20, kLinesShown = 6;

    bool open() const { return open_; }
    int to() const { return to_; }       // a seat, or -1 = everybody
    const std::string& text() const { return text_; }
    const std::deque<std::string>& history() const { return lines_; }
    void reset() { *this = {}; }

    // Takes the chat's keys off the frame, and all typing while it is open. `others`: the seats that can
    // be written to. Returns a finished line to send, "" = none; to() is its receiver.
    std::string input(platform::InputFrame& in, std::uint8_t others);
    void add(const mp::ChatLine& line, const SeatNames& names, int me);
    void tick(double dt);
    void draw(present::Framebuffer& fb, const SprFont& font, const SeatNames& names) const;

private:
    bool open_ = false, gone_ = false;   // gone_: he who was to read it has left; nothing is sent (B111)
    int to_ = -1;
    std::string text_;
    std::deque<std::string> lines_;
    double shown_ = 0.0;                 // seconds the last lines still show with the box closed
};

}  // namespace goc::game::ui
