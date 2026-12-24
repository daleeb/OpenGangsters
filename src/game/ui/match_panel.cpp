#include "game/ui/match_panel.h"

#include <algorithm>
#include <cstdio>

#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "game/mp/match.h"
#include "game/mp/mp_game.h"
#include "game/spr_font.h"
#include "game/ui/hud_style.h"
#include "game/ui/page_space.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui {

using assets::Rgba;

namespace {

std::string fit(const SprFont& font, std::string t, int width, float s) {
    if (font.text_width(t, s) <= width) return t;
    while (!t.empty() && font.text_width(t + "...", s) > width) t.pop_back();
    return t + "...";
}

}  // namespace

std::string seat_names(const SeatNames& names, std::uint8_t mask, int me) {
    std::string t;
    for (std::size_t s = 0; s < names.size(); ++s)
        if ((mask >> s) & 1) t += (t.empty() ? "" : ", ") + (static_cast<int>(s) == me ? std::string("you") : names[s]);
    return t;
}

std::string clock_text(std::uint32_t ms) {
    const std::uint32_t s = (ms + 999) / 1000;
    char b[24];
    if (s >= 3600) std::snprintf(b, sizeof b, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(b, sizeof b, "%u:%02u", s / 60, s % 60);
    return b;
}

MatchStrip missing_strip(const mp::MpGame& g, const SeatNames& names) {
    MatchStrip out;
    using Phase = mp::MpGame::Phase;
    if (g.phase() == Phase::reconnecting) {
        out.lines = {"The connection to the host is lost.", "Calling again: " + clock_text(g.reconnect_left())};
        out.urgent = true;
        return out;
    }
    if (g.phase() == Phase::building) {
        out.lines = {"Fetching the city from the host..."};
        return out;
    }
    const mp::Missing& m = g.missing();
    if (m.lost) {
        const std::uint32_t left = g.missing_left();
        out.lines.push_back("No connection to " + seat_names(names, m.lost) + ". The match waits.");
        out.lines.push_back(left ? "Time to come back: " + clock_text(left)
                            : g.is_host() ? "The time to come back is over." : "The host decides how to go on.");
        out.urgent = true;
    }
    if (m.copying) out.lines.push_back(seat_names(names, m.copying) + " is fetching the city...");
    return out;
}

MatchStrip match_strip(const mp::Match& m, const core::World& w, const SeatNames& names) {
    MatchStrip out;
    const int me = m.seat();
    if (w.planning()) {
        if (const auto left = m.planning_left()) {
            out.lines.push_back(m.planning_held() ? "Planning time held at " + clock_text(*left)
                                                  : "Planning time left: " + clock_text(*left));
            out.urgent = !m.planning_held() && *left <= 30000;
        }
        if (const std::uint8_t slow = m.still_planning())
            out.lines.push_back("Still planning: " + seat_names(names, slow, me));
        return out;
    }
    const mp::ClockWishes& c = m.clock_wishes();
    if (w.scheduler().paused()) {
        out.lines.push_back(m.shared_clock() && c.paused ? "Paused by " + seat_names(names, c.paused, me)
                                                         : "Paused by the host");
        return out;
    }
    if (!m.shared_clock()) return out;
    // Somebody wants it faster than the others agree to.
    const int now = w.scheduler().speed_level();
    std::uint8_t faster = 0, content = 0;
    for (int s = 0; s < static_cast<int>(names.size()); ++s) {
        if (!((m.week_status().playing >> s) & 1) || w.seat_out(s)) continue;
        auto& side = c.speed[static_cast<std::size_t>(s)] > now ? faster : content;
        side = static_cast<std::uint8_t>(side | (1u << s));
    }
    if (faster && content)
        out.lines.push_back("Faster: " + seat_names(names, faster, me) + ".  Not yet: " + seat_names(names, content, me));
    return out;
}

void draw_match_strip(present::Framebuffer& fb, const SprFont& font, const MatchStrip& s) {
    if (s.lines.empty()) return;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const float ts = ps.s;
    const int lh = font.line_height(ts) + ps.W(1), widest = ps.W(400);
    int w = 0;
    std::vector<std::string> lines;
    for (const std::string& t : s.lines) {
        lines.push_back(fit(font, t, widest, ts));
        w = std::max(w, font.text_width(lines.back(), ts));
    }
    w += ps.W(16);
    const int h = lh * static_cast<int>(lines.size()) + ps.W(5), x = (fb.w - w) / 2, y = ps.W(3);
    fill_rect_alpha(fb, x, y, w, h, Rgba{10, 12, 10, 255}, 205);
    outline_rect(fb, x, y, w, h, std::max(1, ps.W(1)), s.urgent ? Rgba{190, 60, 50, 255} : Rgba{74, 76, 70, 255});
    int ty = y + ps.W(3);
    for (const std::string& t : lines) {
        const bool hot = s.urgent && ty == y + ps.W(3);
        font.draw_centred(fb, fb.w / 2, ty, t, hot ? Rgba{235, 120, 100, 255} : kWhite, ts);
        ty += lh;
    }
}

std::string PlanningWarnings::update(std::uint32_t week, bool known, std::uint32_t left_ms) {
    if (week != week_) {
        week_ = week;
        told_ = 0;
    }
    if (!known) return {};
    for (const int s : {10, 30, 60}) {
        if (left_ms > static_cast<std::uint32_t>(s) * 1000) continue;
        if (told_ != 0 && told_ <= s) return {};
        told_ = s;
        return std::to_string(s) + " seconds of planning left.";
    }
    return {};
}

// ---- leaving --------------------------------------------------------------------------------------------

void LeaveBox::open_missing(const std::string& who) {
    missing_ = true;
    title_ = who + " did not come back.";
    rows_ = {{"Wait two more minutes", Choice::wait},
             {"Go on: their gang gives up", Choice::go_on},
             {"End the match for everybody", Choice::leave}};
}

void LeaveBox::open(bool host, bool out) {
    missing_ = false;
    title_ = "Leave the match?";
    rows_ = {{"Go on playing", Choice::none}};
    if (!out) rows_.push_back({host ? "Give up, but keep the match running" : "Give up and watch", Choice::give_up});
    rows_.push_back({host ? "End the match for everybody" : "Leave the match", Choice::leave});
}

LeaveBox::Rect LeaveBox::row_rect(std::size_t row, int fb_w, int fb_h) const {
    const PageSpace ps = canvas_space(fb_w, fb_h);
    return {ps.X(200), ps.Y(200 + 26 * static_cast<int>(row)), ps.W(240), ps.W(22)};
}

LeaveBox::Choice LeaveBox::input(platform::InputFrame& in, int fb_w, int fb_h) {
    if (!active()) return Choice::none;
    Choice c = Choice::none;
    mx_ = in.mouse_x;
    my_ = in.mouse_y;
    bool done = in.escape;
    if (done && missing_) c = Choice::wait;   // the question comes again: the match stands still until then
    for (std::size_t i = 0; in.clicked && i < rows_.size() && !done; ++i) {
        const Rect r = row_rect(i, fb_w, fb_h);
        if (in.click_x < static_cast<float>(r.x) || in.click_x >= static_cast<float>(r.x + r.w) ||
            in.click_y < static_cast<float>(r.y) || in.click_y >= static_cast<float>(r.y + r.h))
            continue;
        c = rows_[i].choice;
        done = true;
    }
    if (done) close();
    in.clicked = in.right_clicked = in.lmb_down = in.rmb_down = false;
    in.enter = in.enter_held = in.escape = in.escape_held = in.space = in.backspace = false;
    in.pan_x = in.pan_y = in.key_pan_x = in.key_pan_y = 0.0f;
    in.zoom_mul = 1.0f;
    in.mouse_x = in.mouse_y = -1.0f;
    in.text.clear();
    in.keys.clear();
    in.pad.clear();
    return c;
}

void LeaveBox::draw(present::Framebuffer& fb, const SprFont& font) const {
    if (!active()) return;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const int h = 34 + 26 * static_cast<int>(rows_.size());
    fill_rect_alpha(fb, ps.X(188), ps.Y(172), ps.W(264), ps.W(h), Rgba{10, 12, 10, 255}, 235);
    outline_rect(fb, ps.X(188), ps.Y(172), ps.W(264), ps.W(h), std::max(1, ps.W(1)), kGold);
    font.draw_centred(fb, ps.X(320), ps.Y(180), title_, kWhite, ps.s);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const Rect r = row_rect(i, fb.w, fb.h);
        const bool hot = mx_ >= static_cast<float>(r.x) && mx_ < static_cast<float>(r.x + r.w) &&
                         my_ >= static_cast<float>(r.y) && my_ < static_cast<float>(r.y + r.h);
        fill_rect(fb, r.x, r.y, r.w, r.h, hot ? kBtnHover : kBtn);
        outline_rect(fb, r.x, r.y, r.w, r.h, std::max(1, ps.W(1)), hot ? kGold : kBtnBorder);
        font.draw_centred(fb, r.x + r.w / 2, r.y + (r.h - font.line_height(ps.s)) / 2, rows_[i].text, kWhite, ps.s);
    }
}

// ---- chat ---------------------------------------------------------------------------------------------

std::string ChatBox::input(platform::InputFrame& in, std::uint8_t others) {
    using platform::Key;
    std::string send;
    std::vector<int> seats;
    for (int s = 0; s < static_cast<int>(mp::kMaxSeats); ++s)
        if ((others >> s) & 1) seats.push_back(s);
    const auto pick = [&](std::size_t n) {
        if (n >= seats.size()) return;
        to_ = seats[n];
        open_ = true;
    };
    // The receiver has gone: the line would reach nobody.
    if (to_ >= 0 && !((others >> to_) & 1)) to_ = -1;
    for (const Key k : in.keys) {
        if (k == Key::F9) pick(0);
        else if (k == Key::F10) pick(1);
        else if (k == Key::F11) pick(2);
        else if (k == Key::F12) {
            to_ = -1;
            open_ = !seats.empty();
        } else if (k == Key::Tab) {
            open_ = false;
        }
    }
    std::erase_if(in.keys, [](Key k) {
        return k == Key::F9 || k == Key::F10 || k == Key::F11 || k == Key::F12 || k == Key::Tab;
    });
    if (!open_) return send;
    for (const char ch : in.text)
        if (static_cast<unsigned char>(ch) >= 32 && static_cast<unsigned char>(ch) < 127 &&
            text_.size() < mp::kMaxChatBytes)
            text_ += ch;
    if (in.backspace && !text_.empty()) text_.pop_back();
    if (in.enter) {
        send = std::exchange(text_, {});
        if (send.find_first_not_of(' ') == std::string::npos) {
            send.clear();
            open_ = false;               // Enter on an empty line closes it
        }
    }
    if (in.escape) {
        open_ = false;
        text_.clear();
    }
    // Typing is not for the game underneath.
    in.text.clear();
    in.keys.clear();
    in.backspace = in.enter = in.enter_held = in.escape = in.escape_held = in.space = false;
    in.key_pan_x = in.key_pan_y = 0.0f;
    return send;
}

void ChatBox::add(const mp::ChatLine& l, const SeatNames& names, int me) {
    const auto name = [&](int s) { return s >= 0 && s < static_cast<int>(names.size()) ? names[static_cast<std::size_t>(s)] : std::string(); };
    std::string who = l.from == me ? "You" : name(l.from);
    if (l.to != mp::kChatAll) who += l.to == me ? " (to you)" : " (to " + name(l.to) + ")";
    lines_.push_back(who + ": " + l.text);
    while (lines_.size() > kHistory) lines_.pop_front();
    shown_ = kShownSeconds;
}

void ChatBox::tick(double dt) { shown_ = std::max(0.0, shown_ - dt); }

void ChatBox::draw(present::Framebuffer& fb, const SprFont& font, const SeatNames& names) const {
    if (!open_ && (shown_ <= 0.0 || lines_.empty())) return;
    const PageSpace ps = canvas_space(fb.w, fb.h);
    const float ts = ps.s;
    const int lh = font.line_height(ts) + ps.W(1), w = ps.W(300), x = ps.W(4), inner = w - ps.W(12);
    const int n = static_cast<int>(std::min(lines_.size(), kLinesShown));
    const int rows = n + (open_ ? 1 : 0), h = rows * lh + ps.W(6), y = fb.h - h - ps.W(4);
    fill_rect_alpha(fb, x, y, w, h, Rgba{10, 12, 10, 255}, 215);
    outline_rect(fb, x, y, w, h, std::max(1, ps.W(1)), open_ ? kGold : Rgba{74, 76, 70, 255});
    int ty = y + ps.W(3);
    for (int i = 0; i < n; ++i, ty += lh)
        font.draw(fb, x + ps.W(6), ty, fit(font, lines_[lines_.size() - static_cast<std::size_t>(n - i)], inner, ts), kWhite, ts);
    if (!open_) return;
    const std::string head = (to_ < 0 ? std::string("To all") : "To " + names[static_cast<std::size_t>(to_)]) + ": ";
    // A long line shows its end, where the typing is.
    std::string t = text_;
    while (!t.empty() && font.text_width(head + t + "_", ts) > inner) t.erase(t.begin());
    font.draw(fb, x + ps.W(6), ty, head, kGold, ts);
    font.draw(fb, x + ps.W(6) + font.text_width(head, ts), ty, t + "_", kWhite, ts);
}

}  // namespace goc::game::ui
