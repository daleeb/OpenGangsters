// "Do you really want to quit?", the dialog behind the close box of the
// street, the Rooftop and the City Plan (0x738EB0: at most one, factory type 17,
// then centred by 0x4A6010). Seen live: ui23_retail_x_button.png.
//
//  - Text and buttons: 0x5A8D00 -> 0x4A5800 (+0x3C, the modal grab) -> 0x4A5830
//    (text, no title, mode 4 = Buttons.spr fr 6 and fr 8). No client art: pal 245
//    with the text in pal 76 (ctor 0x4A5480).
//  - Size (0x4A5830 + 0x736B90): cw = both buttons + 8 between + 4 + 4, down to a
//    multiple of 4. ch = 32 + the height of Buttons.spr fr 0, then one line at a
//    time until the wrapped text fits. Stock art gives 124x109 and (256,185) at 640,
//    which the capture shows pixel for pixel.
//  - Input (0x5A8D40, polled): Esc = No at once; RETURN = Yes; a press on the box
//    closes (0x4A5E60); a press anywhere inside then a release over 408 = Yes
//    (+0x16D0 + a step-10 fade), over 409 = No. The title drags it (+0x2C), on 4-px
//    x steps (0x736110).
//  - update() is 0x5A8D40 line for line: RETURN held = the Yes face down,
//    RETURN released = Yes (latch +0x184); Esc held = No; the button records lose their
//    pressed bit every frame; the pointer part runs only while the dialog is the
//    hovered window (+0x0C, 0x62D850); the press code is frozen while LMB is
//    held (0x7368C0, +0xD4).
//  - The grab (dword_7B3B84) gates the hover scan only (0x62D850 L126): keys reach every
//    window, the clock keeps the pointer, the book layer suspends the dialog
//    (0x62ECA0) and ends the grab (its +0x3C request is consumed once).
#pragma once

#include <functional>

#include "game/app_assets.h"
#include "game/ui/screen.h"

namespace goc::platform {
struct InputFrame;
}

namespace goc::game::ui {

class QuitDialogWindow final : public Screen {
public:
    static constexpr int kYesId = 408, kNoId = 409;
    static constexpr int kFaceYes = 6, kFaceNo = 8;   // Buttons.spr, +1 pressed
    static constexpr int kInk = 76, kFill = 245;      // palette indices

    // Everything in design px, on a design screen of (sw, sh).
    struct Geometry {
        int x = 0, y = 0, cw = 0, ch = 0;
        int yes_x = 0, no_x = 0, btn_y = 0;   // client-relative
    };
    static Geometry measure(int sw, int sh, int w_yes, int w_no, int h0,
                            int line_h, int lines);

    explicit QuitDialogWindow(const AppAssets& assets) : assets_(assets) {}

    std::function<void()> on_yes;   // +0x16D0 + the fade: leave for the menu

    bool active() const { return active_ && !suspended_; }
    const Geometry& geometry() const { return geo_; }
    bool face_pressed(int id) const {
        return active() && (id == kYesId ? face_yes_ : id == kNoId && face_no_);
    }
    // The grab - true from raise() until the book layer suspends it.
    bool modal() const { return active() && modal_; }
    // 0x62ECA0 (the book opens): the window is inactive (not drawn, not updated), its
    // latches kept; and the grab is gone for good once it comes back (0x738C50).
    void set_suspended(bool on);

    void raise();                   // 0x738EB0
    void cancel() { close(); }      // Esc, the box, 409
    void confirm();                 // RETURN
    void close();
    // 0x5A8D40 (thunk 0x408BE8): one frame of the dialog's own update. `text_focus` =
    // dword_7B3B80 (an edit has the keyboard: Return / Esc are not read); `over_clock` = the
    // pointer is on the clock, which beats the dialog (0x62D850: not hovered).
    void update(const FrameContext& fc, const platform::InputFrame& in, bool text_focus,
                bool over_clock);
    // The pointer half only (the dialog hovered): the press, the drag, the release.
    void pointer(const FrameContext& fc, const platform::InputFrame& in) {
        face_yes_ = face_no_ = false;
        pointer_part(fc, in, false);
    }
    // The hit code at screen (x,y): 0 outside, 1-8 edges, 9 client, 400 box,
    // 402 title, 408 Yes, 409 No (0x4A5EE0).
    int code_at(int S, float x, float y) const;

    void layout(const FrameContext& fc) override;
    // Created at the front by 0x738EB0 (only when none is up; a suspended dialog
    // keeps its z node, so is_up reads the raw flag) and the modal grab (0x5A8D00 L15 -> +0x3C).
    bool is_up() const override { return active_; }
    bool grabs() const override { return modal(); }
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;

private:
    void place();
    void pointer_part(const FrameContext& fc, const platform::InputFrame& in, bool over_clock);

    const AppAssets& assets_;
    Geometry geo_;
    bool active_ = false;
    int sw_ = 640, sh_ = 480;
    bool face_yes_ = false, face_no_ = false;   // +0x118 / +0x11C bit 0x80, rebuilt every frame
    bool ret_latch_ = false;    // +0x184: Return was seen held; its release fires Yes
    int latched_code_ = 0;      // +0xD4: the hit code frozen while LMB is held (0x7368C0)
    bool suspended_ = false;    // the book layer is up (0x62ECA0)
    bool modal_ = false;        // the grab (+0x3C -> dword_7B3B84), until suspended
    bool pressed_ = false; // +0x188: a hovered frame saw LMB held; the next hovered LMB-up fires
    bool dragging_ = false;
    int last_x_ = 0, last_y_ = 0;
};

}  // namespace goc::game::ui
