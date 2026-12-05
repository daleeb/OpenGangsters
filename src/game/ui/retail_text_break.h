// 0x6A3910, the retail word-wrap break (three more callers: 0x4AEF30, 0x5B7AD0,
// 0x751370), over the 0x6A31E0 measure (SprFont::measure_6a31e0).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

#include "game/spr_font.h"

namespace goc::game::ui {

// One line break of `text` from `start`: sets `end` (the line is text[start, end), trailing
// space kept) and returns true, or returns false when the text is used up
// (strlen <= start, @0x6A3940-@0x6A3951). A space candidate (the span INCLUDING the space)
// breaks when wider than `width` (`jg` @0x6A39A6); any other char breaks when the span
// including it is `>= width` (`jge` @0x6A39E8). A first word that does not fit gives a
// one-character line (@0x6A3A71-@0x6A3A7B).
inline bool retail_break_6a3910(const SprFont& f, const std::string& text, int width,
                                std::size_t start, std::size_t& end) {
    const std::size_t len = text.size();
    if (len <= start) return false;
    std::size_t v6 = 0, v5 = 0;
    for (;;) {
        const std::size_t idx = start + v6;
        if (idx >= len) {   // end of string: the rest is one line
            end = len;
            return true;
        }
        if (text[idx] == ' ') {
            ++v6;
            if (f.measure_6a31e0(text.substr(start, v6)) > width) break;
            v5 = v6;
        } else {
            if (f.measure_6a31e0(text.substr(start, v6 + 1)) >= width) break;
            ++v6;
        }
    }
    end = v5 != 0 ? std::min(start + v5, len) : std::min(start + 1, len);
    return true;
}

// 0x6C8350: the Legal Proceedings sentence into rows 1..5 (at most five lines; the rest ""),
// every line broken at row 1's width (168 at 640, 211 at 800 / 1024).
inline std::array<std::string, 5> lawyer_rows_6c8350(const SprFont& f, const std::string& text,
                                                     int width) {
    std::array<std::string, 5> rows;
    std::size_t start = 0, end = 0, n = 0;
    while (n < rows.size() && retail_break_6a3910(f, text, width, start, end)) {
        rows[n++] = text.substr(start, end - start);
        start = end;
    }
    return rows;
}

}  // namespace goc::game::ui
