#include "data/xtx/table_copies.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <mutex>
#include <system_error>
#include <utility>

#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"

namespace goc::data {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// The name without its folder and without ".txt" / ".xtx"; empty for any other file.
std::string stem_of(std::string_view name) {
    const std::size_t sep = name.find_last_of("\\/");
    if (sep != std::string_view::npos) name.remove_prefix(sep + 1);
    const std::string leaf = lower(name);
    if (leaf.size() <= 4) return {};
    const std::string ext = leaf.substr(leaf.size() - 4);
    return ext == ".txt" || ext == ".xtx" ? leaf.substr(0, leaf.size() - 4) : std::string();
}

TableState fits(bool read, bool size) {
    return !read ? TableState::Broken : size ? TableState::Good : TableState::Short;
}
TableState grid(const std::string& text, bool rows_first, std::size_t rows, int cols) {
    const auto t = read_int_table(text, rows_first, cols);
    return fits(t.has_value(), t && t->rows() >= rows && t->cols() >= static_cast<std::size_t>(cols));
}

TableState economics(const std::string& text) {
    const auto t = EconomicsTable::parse(text);
    if (!t) return TableState::Broken;
    if (t->size() != kBusinessKinds) return TableState::Short;
    std::size_t g = 0;
    for (std::size_t i = 0; i < t->size(); ++i) {
        while (g + 1 < std::size(kBusinessGroups) && i >= kBusinessGroups[g + 1].first) ++g;
        if ((*t)[i].group != kBusinessGroups[g].group) return TableState::Short;
    }
    return TableState::Good;
}

// The file's bytes as text: a Unicode file (Notepad, a spreadsheet) as the single bytes the tables are made of.
std::string plain_text(const std::vector<std::uint8_t>& b) {
    std::string out;
    const auto put = [&out](std::uint32_t c) { out += c < 256 ? static_cast<char>(c) : '?'; };
    if (b.size() >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF))) {
        const std::size_t lo = b[0] == 0xFF ? 0 : 1;
        for (std::size_t i = 2; i + 1 < b.size(); i += 2) put(b[i + lo] | static_cast<std::uint32_t>(b[i + 1 - lo]) << 8);
    } else if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
        for (std::size_t i = 3; i < b.size(); ++i) {
            const std::uint32_t c = b[i];
            const bool two = (c & 0xE0) == 0xC0 && i + 1 < b.size();
            put(two ? (c & 0x1F) << 6 | (b[i + 1] & 0x3Fu) : c);
            i += two ? 1 : 0;
        }
    } else {
        out.assign(b.begin(), b.end());
    }
    if (out.find('\n') == std::string::npos) std::replace(out.begin(), out.end(), '\r', '\n');
    return out;
}

std::mutex left_lock;
std::vector<LeftTable>& left_list() {
    static std::vector<LeftTable> list;
    return list;
}

}  // namespace

TableState table_state(std::string_view leaf, const std::string& text) {
    const std::string n = stem_of(leaf);
    if (n == "economics") return economics(text);
    if (n == "runningcosts") return grid(text, false, 16, 8);
    if (n == "income groups") return grid(text, false, 16, 41);
    if (n == "empty land cost") return grid(text, false, 16, 1);
    if (n == "illegal profit") return grid(text, true, 27, 5);
    if (n == "market share") {
        const auto t = MarketShareTable::parse(text);
        return fits(t.has_value(), t && t->size() >= 40);
    }
    if (n == "land value reductions") return fits(read_land_value_reductions(text).has_value(), true);
    if (n == "illegal economics") {
        const auto t = IllegalEconomicsTable::parse(text);
        return fits(t.has_value(), t && t->size() >= 15);
    }
    if (n == "hit table" || n == "damage table") {
        const auto t = HitDamageTables::parse(text, text);
        return fits(t.has_value(), t && t->hit_rows() >= (n == "hit table" ? 9u : 8u));
    }
    if (n == "crime") {
        const auto t = CrimeTable::parse(text);
        return fits(t.has_value(), t && t->size() >= 61);
    }
    if (n == "constants") {
        const auto t = GameConstants::parse(text);
        return fits(t.has_value(), t && t->size() >= static_cast<std::size_t>(GameConstants::kCount));
    }
    if (n == "cart") {
        const auto t = CartTable::parse(text);
        return fits(t.has_value(), t && t->size() >= 16);
    }
    if (n == "character generation") {
        const auto t = CharGenTable::parse(text);
        return fits(t.has_value(), t && t->size() >= 18);
    }
    if (n == "hoods") {
        const auto t = HoodsTable::parse(text);
        return fits(t.has_value(), t && t->size() >= 40);
    }
    if (n == "business suspicion") {
        const auto t = IntTable::parse(text, 15);
        return fits(t.has_value(), t && t->rows() >= 150);
    }
    return TableState::Unknown;
}

void use_readable_copy(const std::filesystem::path& root, std::string_view rel, std::string_view shown_dir, DataFile& f) {
    const std::string stem = stem_of(rel);
    if (stem.empty() || f.attempts.empty()) return;
    if (f.status == DataFile::Status::Missing) return;   // neither name is there
    const TableState picked = table_state(rel, f.ok() ? f.text : std::string());
    if (picked == TableState::Unknown || picked == TableState::Good) return;
    const std::string left = f.ok() ? f.opened : f.attempts.front().name;
    const std::string base(rel.substr(0, rel.size() - 4));
    std::vector<std::string> names;
    if (f.ok()) names.push_back(base + left.substr(left.size() - 4));   // the file that was picked, first
    for (const char* ext : {".txt", ".xtx"})
        if (names.empty() || lower(names.front()) != lower(base + ext)) names.push_back(base + ext);
    for (const std::string& name : names) {
        const std::optional<std::vector<std::uint8_t>> bytes = read_whole_file(root, name);
        if (!bytes) continue;
        const bool packed_name = lower(name.substr(name.size() - 4)) == ".xtx";
        for (const bool decode : {packed_name, !packed_name}) {
            std::string text = plain_text(decode ? xtx_decode(*bytes) : *bytes);
            if (table_state(rel, text) != TableState::Good) continue;
            f.status = DataFile::Status::Ok;
            f.text = std::move(text);
            f.decoded = decode;
            f.opened = shown_dir.empty() ? name : std::string(shown_dir) + "\\" + name;
            std::replace(f.opened.begin(), f.opened.end(), '/', '\\');
            if (lower(f.opened) == lower(left)) return;   // the same file, read another way
            f.instead_of = left;
            const std::lock_guard<std::mutex> lock(left_lock);
            for (const LeftTable& l : left_list())
                if (lower(l.file) == lower(left)) return;
            left_list().push_back({left, f.opened, picked == TableState::Broken});
            return;
        }
    }
}

std::vector<LeftTable> left_tables() {
    const std::lock_guard<std::mutex> lock(left_lock);
    return left_list();
}

std::vector<std::string> check_tables(const std::filesystem::path& root) {
    std::vector<std::string> plain;
    for (const char* name : {"Business Suspicion", "CART", "Character Generation", "Constants", "crime", "Damage Table",
                             "economics", "Empty Land Cost", "Hit Table", "Hoods", "illegal economics", "Illegal Profit",
                             "Income Groups", "Land Value Reductions", "Market Share", "RunningCosts"}) {
        DataFile f = read_data_file(root, std::string("Data\\") + name + ".txt");
        if (f.ok() && !f.decoded) plain.push_back(std::move(f.opened));
    }
    return plain;
}

}  // namespace goc::data
