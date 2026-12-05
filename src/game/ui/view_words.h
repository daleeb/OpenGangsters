// The street window's carried layer word (retail window +0x214).
//
// The street view draws no layer (0x7074E0 has no layer argument; the
// compose 0x5C5400 never reaches the Rooftop's 0x411D30 test). The word is only
// carried between views: set by the other view's hand-over (Rooftop Space
// 0x754E30, footprint press 0x753FD0, City Plan footprint
// 0x4EB730 -> the street handler 0x70E7B0) and read back by the
// street's own 102 / Space arms (0x707B80, 0x709380). A new
// session builds a new street window (0x72BA90 -> 0x706E30 @0x707041 zeroes
// +0x214), so the word starts at 0 per session.
#pragma once

namespace goc::game::ui {

class StreetWord {
public:
    // The word for the given session's street window (any stable id of the
    // session's view); a different session starts again at 0.
    unsigned get(const void* session) {
        reset_if_new(session);
        return word_;
    }
    // 0x70E7B0: the other view hands its word over on the way to the street.
    void set(const void* session, unsigned word) {
        session_ = session;
        word_ = word;
    }

private:
    void reset_if_new(const void* session) {
        if (session_ != session) {
            session_ = session;
            word_ = 0;
        }
    }
    const void* session_ = nullptr;
    unsigned word_ = 0;
};

}  // namespace goc::game::ui
