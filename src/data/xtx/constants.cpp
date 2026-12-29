#include "data/xtx/constants.h"

#include <cctype>
#include <filesystem>

#include "data/xtx/data_file.h"

namespace goc::data {

// The original loader does 138 sequential Int_ReadToken calls over the shared
// tokenizer (whitespace-separated, '#' comments to EOL) — parse the same way.
std::optional<GameConstants> GameConstants::parse(const std::string& text) {
    GameConstants out;
    out.values_.reserve(kCount);
    std::size_t i = 0;
    while (i < text.size() && out.values_.size() < kCount) {
        const char c = text[i];
        if (c == '#') {                       // comment to end of line
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        const bool neg = c == '-';
        std::size_t j = i + (neg ? 1 : 0);
        if (j >= text.size() || !std::isdigit(static_cast<unsigned char>(text[j]))) {
            // Non-numeric junk token: skip it (the original's zero-first read
            // contract would leave 0; stock data never hits this).
            while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])) &&
                   text[i] != '#')
                ++i;
            continue;
        }
        long v = 0;
        while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) {
            v = v * 10 + (text[j] - '0');
            ++j;
        }
        out.values_.push_back(static_cast<std::int32_t>(neg ? -v : v));
        i = j;
    }
    if (out.values_.empty()) return std::nullopt;
    return out;
}

std::optional<GameConstants> GameConstants::load_from_dir(const std::filesystem::path& data_dir,
                                                          DataLoadError* err) {
    // 0x72AED0 opens "Data\Constants.txt" (@0x72AEF3) through 0x701470:
    // a plain Constants.txt wins, Constants.xtx (decoded) is the fallback. Retail
    // never looks at the bytes to choose (the old head-is-ASCII sniff is gone).
    RetailName& literal = retail_name(0x7C05BC, "Data\\Constants.txt");
    const DataFile f = read_data_file_in_dir(data_dir, literal);
    if (!f.ok()) {
        if (err) err->add("Data\\Constants.txt", f.why());
        return std::nullopt;
    }
    auto parsed = parse(f.text);
    if (!parsed && err)
        err->add("Data\\Constants.txt",
                 f.opened + (f.decoded ? " (decoded)" : " (plain)") + " did not parse: no numbers");
    return parsed;
}

}  // namespace goc::data
