#pragma once
// The explicit modal stack. The street view's Esc used to
// be an implicit if/else ladder in the main loop; it is now a stack built
// from the frame's modal state, bottom (the session) to top, and Cancel
// (Esc) acts on its TOP layer. The layer order IS the old ladder's order,
// front-most first:
//   quit dialog (type 17, the modal grab 0x4A5800)
//   > pick mode (armed order / rotate arm, 0x70DA90 disarm-first)
//   > week-end interstitial > telegram reader (street only)
//   > book confirm (type-14 dialog, ESC = NO) > auto-presented paper
//   > book sub-page (paper / save vault) > book targeting (backout)
//   > book > session (the street's deselect; retail's Esc never leaves the game).
// Each layer's condition is evaluated independently, so the top layer is
// exactly the first true branch of the old ladder.
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace goc::game {

enum class ModalLayer : std::uint8_t {
    Session,        // bottom: always present
    Book,
    BookTargeting,  // an order card waiting for its map target
    BookSubPage,    // the newspaper or the save vault over the spread
    BookAutoPaper,  // the week-end paper the rollover auto-presented
    BookConfirm,    // the pending YES/NO dialog
    Reader,         // the telegram reader (street view only)
    PickMode,       // an armed order mode / the rotate arm
    QuitDialog,     // "Do you really want to quit?" (0x5A8D00)
};

// The frame's modal state, sampled where Cancel is handled.
struct ModalFlags {
    bool pick_armed = false;      // PickMode Armed / Rotate
    bool reader_open = false;
    bool book_open = false;
    bool book_confirm = false;
    bool book_news = false;
    bool book_news_auto = false;
    bool book_saveload = false;
    bool book_targeting = false;  // clip.order_pending >= 0
    bool quit_dialog = false;
};

// The per-layer Cancel verbs, each owned by its screen module.
struct ModalCancel {
    std::function<void()> pick_mode;         // the street's pick disarm
    std::function<void()> reader;            // the reader closes
    std::function<bool(ModalLayer)> book;    // a book layer; false = not its
    std::function<void()> street;            // 0x709380's Esc block: deselect
    std::function<void()> session;           // the bottom layer
    std::function<void()> quit_no;           // The dialog's No
};

class ModalStack {
public:
    // Cancel (Esc) closes the TOP of the stack through its layer's verb.
    static void dispatch_cancel(ModalLayer top, const ModalCancel& h) {
        // (every press made in the running original): Esc never
        // quits, opens a menu or pauses. Retail's way out is the Organizer's Quit
        // (at week's end) or the street's close box, each behind "Do you
        // really want to quit?". 0x63C090 +0x1A0C is the main menu's own Quit
        // button, not this key.
        if (top == ModalLayer::QuitDialog) {
            // 0x5A8D40: byte_8FCC11 = No. Live, the street's Esc block also ran
            // underneath (0x70DA90); the recode's dialog holds every input.
            h.quit_no();
        } else if (top == ModalLayer::PickMode) {
            // Esc disarms the armed order mode / the rotate arm
            // (StreetView_DisarmOrderMode 0x70DA90), and the same 0x709380 block
            // clears the selection.
            h.pick_mode();
            h.street();
        } else if (top == ModalLayer::Reader) {
            // The reader stays open (its close box 400 shuts it); the street's
            // Esc block runs underneath. Seen live.
            h.street();
        } else if (top == ModalLayer::Session) {
            h.session();
        } else {
            // A book layer. Byte 8FCC11 (Esc) has three readers only: 0x5A8D40 (the
            // type-17 quit dialog), 0x6B83B0 (the Smacker player) and 0x709380 (the street window).
            // The book is layer 1 (0x738AA0 -> 0x62ECA0 marks every other layer's windows
            // inactive, 0x62D850 L156 updates only active ones) and every book confirm is the
            // generic type-14 dialog (0x4A6060: Return and the pointer, no Esc). Seen live
            // (Check 2): the planning book and its paper ignore Esc.
            (void)h.book(top);
        }
    }

    static ModalStack build(const ModalFlags& f) {
        ModalStack s;
        s.push(ModalLayer::Session);
        if (f.book_open) {
            s.push(ModalLayer::Book);
            if (f.book_targeting) s.push(ModalLayer::BookTargeting);
            if (f.book_news || f.book_saveload)
                s.push(ModalLayer::BookSubPage);
            if (f.book_news && f.book_news_auto)
                s.push(ModalLayer::BookAutoPaper);
            if (f.book_confirm) s.push(ModalLayer::BookConfirm);
        }
        // The week-ended window (type 18) is no modal layer: it is a plain list window and
        // nothing reads Esc for it (0x43DE20 has three exits; the street window 0x709380 still does).
        if (f.reader_open && !f.book_open) s.push(ModalLayer::Reader);
        if (f.pick_armed) s.push(ModalLayer::PickMode);
        if (f.quit_dialog) s.push(ModalLayer::QuitDialog);
        return s;
    }

    ModalLayer top() const { return layers_[size_ - 1]; }
    std::size_t size() const { return size_; }
    ModalLayer at(std::size_t i) const { return layers_[i]; }   // 0 = bottom
    bool contains(ModalLayer l) const {
        for (std::size_t i = 0; i < size_; ++i)
            if (layers_[i] == l) return true;
        return false;
    }

private:
    void push(ModalLayer l) { layers_[size_++] = l; }
    std::array<ModalLayer, 10> layers_{};
    std::size_t size_ = 0;
};

}  // namespace goc::game
