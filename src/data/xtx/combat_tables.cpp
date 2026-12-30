#include "util/parse_number.h"
#include "data/xtx/combat_tables.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <utility>
#include <sstream>

#include "data/xtx/data_file.h"

namespace goc::data {
namespace {

// Tokenize into ints, skipping '#' comments to end-of-line and any non-numeric
// junk (the stock Hit Table's final int is clipped by the XTX trailer; the
// original int reader stops there too and the loader zero-fills).
std::vector<int> int_stream(const std::string& text) {
    std::vector<int> out;
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n) {
        const char c = text[i];
        if (c == '#') {
            while (i < n && text[i] != '\n') ++i;
        } else if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            std::size_t j = i + 1;
            while (j < n && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            out.push_back(util::int_or(std::string_view(text).substr(i, j - i), 0));
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

// count line, then per row: length line + `length` values (pad 0 on truncation).
std::optional<std::vector<std::vector<int>>> parse_counted(const std::string& text,
                                                           std::size_t max_rows) {
    const std::vector<int> v = int_stream(text);
    if (v.empty()) return std::nullopt;
    std::size_t i = 0;
    const std::size_t rows = static_cast<std::size_t>(v[i++]);
    if (rows == 0 || rows > max_rows) return std::nullopt;
    std::vector<std::vector<int>> out;
    out.reserve(rows);
    for (std::size_t r = 0; r < rows; ++r) {
        if (i >= v.size()) return std::nullopt;
        const std::size_t len = static_cast<std::size_t>(v[i++]);
        if (len == 0 || len > 512) return std::nullopt;
        std::vector<int> row;
        row.reserve(len);
        for (std::size_t k = 0; k < len; ++k)
            row.push_back(i < v.size() ? v[i++] : 0);  // zero-fill clipped tail
        out.push_back(std::move(row));
    }
    return out;
}

// The table's text through 0x701470's rule (plain Data\X.txt first,
// the decoded X.xtx as the fallback); `err` names the file and why on a miss.
std::optional<std::string> read_table(const std::filesystem::path& data_dir, std::uint32_t addr,
                                      const char* retail_name, DataLoadError* err) {
    // The literal at `addr` keeps the spelling 0x701470 left in it.
    RetailName& literal =
        data::retail_name(addr, (std::string("Data\\") + retail_name).c_str());
    DataFile f = read_data_file_in_dir(data_dir, literal);
    if (!f.ok()) {
        if (err) err->add(std::string("Data\\") + retail_name, f.why());
        return std::nullopt;
    }
    return std::move(f.text);
}

}  // namespace

std::optional<HitDamageTables> HitDamageTables::parse(const std::string& hit_text,
                                                      const std::string& damage_text) {
    auto hit = parse_counted(hit_text, 32);
    auto dmg = parse_counted(damage_text, 32);
    if (!hit || !dmg) return std::nullopt;
    HitDamageTables t;
    t.hit_ = std::move(*hit);
    t.dmg_ = std::move(*dmg);
    return t;
}

std::optional<HitDamageTables> HitDamageTables::load_from_dir(const std::filesystem::path& data_dir,
                                                              DataLoadError* err) {
    // 0x5A8200: "Data\Hit Table.txt" @0x5A8238, "Data\Damage Table.txt" @0x5A8300.
    auto hit = read_table(data_dir, 0x7A3E28, "Hit Table.txt", err);
    auto dmg = read_table(data_dir, 0x7A3E3C, "Damage Table.txt", err);
    if (!hit || !dmg) return std::nullopt;
    auto t = parse(*hit, *dmg);
    if (!t && err)
        err->add("Data\\Hit Table.txt",
                 "Data\\Hit Table.txt / Damage Table.txt did not parse: expected a row count, "
                 "then per row a length (1-512) and that many numbers");
    return t;
}

int HitDamageTables::hit(int row, int range_cells) const {
    if (row < 0 || static_cast<std::size_t>(row) >= hit_.size()) return 0;
    const auto& r = hit_[static_cast<std::size_t>(row)];
    if (range_cells < 0 || static_cast<std::size_t>(range_cells) >= r.size()) return 0;
    return r[static_cast<std::size_t>(range_cells)];
}

int HitDamageTables::damage(int row, int range_cells, int roll7) const {
    if (row < 0 || static_cast<std::size_t>(row) >= dmg_.size()) return 0;
    const auto& r = dmg_[static_cast<std::size_t>(row)];
    const std::size_t idx = 8 * static_cast<std::size_t>(range_cells) + (roll7 & 7);
    if (range_cells < 0 || idx >= r.size()) return 0;
    return r[idx];
}

std::optional<CrimeTable> CrimeTable::parse(const std::string& text) {
    CrimeTable t;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        // Strip trailing CR and inline "# type" comments.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        // Tab-separated fields; rows start with the numeric order-time column.
        std::vector<std::string> f;
        std::string cur;
        for (char c : line) {
            if (c == '\t') {
                if (!cur.empty()) f.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) f.push_back(cur);
        if (f.size() < 11) continue;
        const auto num = [](const std::string& s) { return util::int_or(s, 0); };
        if (f[0].find_first_not_of("-0123456789 ") != std::string::npos) continue;
        CrimeRow r;
        r.order_time = num(f[0]);
        r.manpower = num(f[1]);
        r.max_manpower = num(f[2]);
        r.suspicion = num(f[3]);
        r.sentence = num(f[4]);
        r.investigation = num(f[5]);
        r.risk_public = num(f[6]);
        r.risk_private = num(f[7]);
        r.ai_priority = num(f[8]);
        r.crime = f[9];
        r.newspaper = f[10];
        t.rows_.push_back(std::move(r));
    }
    if (t.rows_.empty()) return std::nullopt;
    return t;
}

std::optional<CrimeTable> CrimeTable::load_from_dir(const std::filesystem::path& data_dir,
                                                    DataLoadError* err) {
    // 0x650EE0 @0x6523AC: "Data\crime.txt".
    auto text = read_table(data_dir, 0x7B9D20, "crime.txt", err);
    if (!text) return std::nullopt;
    auto t = parse(*text);
    if (!t && err) err->add("Data\\crime.txt", "Data\\crime.txt did not parse: no crime rows");
    return t;
}

}  // namespace goc::data
