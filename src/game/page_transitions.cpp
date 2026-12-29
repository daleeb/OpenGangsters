#include "game/page_transitions.h"

#include <algorithm>
#include <utility>

#include "platform/sdl/sdl_platform.h"

namespace goc::game {

void PageTransitions::begin(int out_step, std::function<void()> swap) {
    if (fade_.active()) {
        // Defensive: transitions can't normally start mid-fade (input is
        // eaten); never LOSE the action if one does.
        swap();
        return;
    }
    pending_ = std::move(swap);
    site_set_ = false;
    fade_.begin_out(out_step);
}

std::function<void()> PageTransitions::take_pending() {
    std::function<void()> swap = std::move(pending_);
    pending_ = nullptr;
    // Front-end clicks queued during the fade-out aimed at controls the
    // rebuild destroys (DestroyWindow flushes their queued messages).
    fe_clicks_.clear();
    return swap;
}

void PageTransitions::filter_input(platform::InputFrame& in, const FadeSite& dflt) {
    const FadeSite site = site_or(dflt);
    using Kind = KeyEvt::Kind;
    if (blocking()) {
        // The UI thread is inside 0x5D0030 / 0x5CFD20: nothing below reaches
        // the page. Record what the devices keep (spec 1b).
        constexpr int kDiItems = 10;   // DIPROP_BUFFERSIZE (0x764C5E)
        const auto add = [&](Kind k, std::uint8_t key, std::string text) {
            key_events_ += 2;   // down + up
            if (key_events_ <= kDiItems)
                keys_.push_back(KeyEvt{k, key, std::move(text)});
        };
        for (const platform::Key k : in.keys)
            add(Kind::Named, static_cast<std::uint8_t>(k), {});
        if (in.escape) add(Kind::Escape, 0, {});
        if (in.enter) add(Kind::Enter, 0, {});
        if (in.space) add(Kind::Space, 0, {});
        if (in.backspace) add(Kind::Backspace, 0, {});
        if (!in.text.empty()) {
            int cps = 0;
            for (const unsigned char c : in.text)
                if ((c & 0xC0) != 0x80) ++cps;
            for (int i = 0; i < cps; ++i) key_events_ += 2;
            if (key_events_ <= kDiItems)
                keys_.push_back(KeyEvt{Kind::Text, 0, in.text});
        }
        if (!in.place_keys.empty() && key_events_ <= kDiItems)
            keys_.push_back(KeyEvt{Kind::Place, 0, in.place_keys});   // the same presses as in the text
        if (site.frontend) {
            // Win32 queue: every click keeps its own coordinates.
            if (in.clicked) fe_clicks_.push_back(ClickAt{in.click_x, in.click_y});
        } else if (site.cursor_live) {
            // 0x765550: OR-latched, delivered once per button.
            if (in.clicked) latch_left_ = true;
            if (in.right_clicked) latch_right_ = true;
        }
        in.clicked = false;
        in.right_clicked = false;
        in.escape = false;
        in.enter = false;
        in.enter_held = false;
        in.escape_held = false;
        in.space = false;
        in.qa_book_toggle = false;
        in.backspace = false;
        in.text.clear();
        in.place_keys.clear();
        in.keys.clear();
        // The gamepad is input too (its buttons reach the action
        // table, its d-pad pans the street and walks the focus ring).
        in.pad.clear();
        in.pad_dpad_x = 0;
        in.pad_dpad_y = 0;
        in.key_pan_x = 0.0f;
        in.key_pan_y = 0.0f;
        in.pan_x = in.held_pan_x = 0.0f;
        in.pan_y = in.held_pan_y = 0.0f;
        in.zoom_mul = 1.0f;
        return;
    }
    // A free frame (Idle, Black, HoldIn): deliver what the blocked frames kept.
    if (key_events_ > 0) {
        if (key_events_ <= 10) {
            for (const KeyEvt& e : keys_) {
                switch (e.kind) {
                    case Kind::Named: in.keys.push_back(static_cast<platform::Key>(e.key)); break;
                    case Kind::Escape: in.escape = true; break;
                    case Kind::Enter: in.enter = true; break;
                    case Kind::Space: in.space = true; break;
                    case Kind::Backspace: in.backspace = true; break;
                    case Kind::Text: in.text += e.text; break;
                    case Kind::Place: in.place_keys += e.text; break;
                }
            }
        }
        keys_.clear();
        key_events_ = 0;
    }
    if (latch_left_) {
        latch_left_ = false;
        in.clicked = true;
        in.click_x = in.mouse_x;   // the post-fade pointer (0x765760 L47, L57)
        in.click_y = in.mouse_y;
    }
    if (latch_right_) {
        latch_right_ = false;
        in.right_clicked = true;
    }
    if (!fe_clicks_.empty()) {
        // One queued click per frame, in order; a live click joins the tail.
        if (in.clicked) fe_clicks_.push_back(ClickAt{in.click_x, in.click_y});
        const ClickAt c = fe_clicks_.front();
        fe_clicks_.pop_front();
        in.clicked = true;
        in.click_x = c.x;
        in.click_y = c.y;
    }
}

void PageTransitions::remember(const std::uint8_t* rgba, std::size_t px_count) {
    if (rgba == nullptr) return;
    snap_.assign(rgba, rgba + px_count * 4);
    snap_valid_ = true;
}

bool PageTransitions::freeze(std::uint8_t* rgba, std::size_t px_count) const {
    if (rgba == nullptr || !snap_valid_ || snap_.size() != px_count * 4) return false;
    std::copy(snap_.begin(), snap_.end(), rgba);
    return true;
}

}  // namespace goc::game
