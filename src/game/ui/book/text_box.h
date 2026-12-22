// (LAY-6): the retail record text row (0x6298E0 -> 0x6AECD0 / 0x6A36C0 / 0x6A3380 /
// 0x6AF1D0, ui_book-14 T2). A text record is {x, y, w, h, colour, ...}; the row is laid out by a
// GREEDY WORD WRAP at the record's width, and NOTHING is truncated or clipped:
//  - a word joins the line while (line so far + word) still fits `right` (0x6A36C0 L44); the line
//    breaks at the last fit point and the next line starts at the next word;
//  - a single word wider than the box answers 9999: 0x6AECD0 widens `right` by
//    10 px and measures the WHOLE string again, until nothing overflows;
//  - 0x0A forces a break;
//  - the lines are drawn left-aligned from (0, 0) at the font's line step (15 at 640, 21 at 800).
// The recode's old gang-page `plan_fit` cut one line mid-word with a ".." tail: retail never does.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace goc::game::ui::book {

struct TextBoxLayout {
    std::vector<std::string> lines;
    int width = 0;   // the final (possibly widened) box width, window px
};

// `measure(s)` = the width of s in window px; `width` = the record width; `widen` = 10 canvas px.
inline TextBoxLayout text_box_layout(const std::function<int(const std::string&)>& measure,
                                     const std::string& s, int width, int widen) {
    TextBoxLayout out;
    out.width = width;
    if (widen < 1) widen = 1;
    for (int guard = 0; guard < 400; ++guard) {
        out.lines.clear();
        bool overflow = false;
        std::string para;
        const auto wrap_para = [&](const std::string& t) {
            std::string line;
            std::size_t i = 0;
            while (i <= t.size()) {
                std::size_t j = t.find_first_of(" \t\x01", i);
                if (j == std::string::npos) j = t.size();
                const std::string word = t.substr(i, j - i);
                i = j + 1;
                if (word.empty() && j >= t.size()) break;
                if (word.empty()) continue;
                const std::string joined = line.empty() ? word : line + " " + word;
                if (line.empty() || measure(joined) <= out.width) {
                    line = joined;
                    if (measure(line) > out.width) overflow = true;   // a lone over-wide word
                } else {
                    out.lines.push_back(line);
                    line = word;
                    if (measure(line) > out.width) overflow = true;
                }
            }
            out.lines.push_back(line);
        };
        std::size_t start = 0;
        for (;;) {
            const std::size_t nl = s.find('\n', start);
            wrap_para(s.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
        if (!overflow) break;
        out.width += widen;
    }
    return out;
}

}  // namespace goc::game::ui::book
