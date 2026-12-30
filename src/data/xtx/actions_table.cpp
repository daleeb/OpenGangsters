#include "util/parse_number.h"
#include "data/xtx/actions_table.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>

#include "data/xtx/data_file.h"

namespace goc::data {

std::optional<ActionsTable> ActionsTable::parse(const std::string& text) {
    // Integer token reader with '#'-to-EOL comments (sub_40170D semantics).
    constexpr auto entries = static_cast<std::size_t>(kRows) * kCols;
    std::vector<int> v;
    v.reserve(entries);
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n && v.size() < entries) {
        const char c = text[i];
        if (c == '#') {
            while (i < n && text[i] != '\n') ++i;
        } else if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            std::size_t j = i + 1;
            while (j < n && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            v.push_back(util::int_or(std::string_view(text).substr(i, j - i), 0));
            i = j;
        } else {
            ++i;
        }
    }
    if (v.size() < entries) return std::nullopt;
    ActionsTable t;
    t.t_.resize(entries);
    for (std::size_t k = 0; k < t.t_.size(); ++k)
        t.t_[k] = (v[k] < 0) ? 0xFFFF : static_cast<std::uint16_t>(v[k]);
    return t;
}

std::optional<ActionsTable> ActionsTable::load(const std::filesystem::path& path) {
    // 0x701470's rule (0x48A6B0 is handed "graphics\\actions.txt",
    // 0x650EE0 @0x65261D): plain .txt first, the decoded .xtx as the fallback.
    const DataFile f = read_data_file(std::filesystem::path(path));
    if (!f.ok() || f.text.empty()) return std::nullopt;
    return parse(f.text);
}

std::uint8_t ActionsTable::anim_for(int anim_set, int action) const {
    if (action < 0 || action >= kCols) return 0;
    std::uint16_t v = raw(anim_set, action);
    if (v == 0xFFFF) {
        for (int r = 0; r < kRows; ++r) {
            const std::uint16_t cand = t_[static_cast<std::size_t>(r) * kCols + action];
            if (cand != 0xFFFF) { v = cand; break; }
        }
    }
    if (v == 0xFFFF) return 0;
    return static_cast<std::uint8_t>(v);
}

}  // namespace goc::data
