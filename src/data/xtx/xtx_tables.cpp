#include "data/xtx/xtx_tables.h"

#include <array>
#include <cctype>
#include <filesystem>
#include <map>
#include <sstream>

#include "data/xtx/data_file.h"
#include "data/xtx/token_file.h"

namespace goc::data {
namespace {

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : line) {
        if (ch == '\t') { out.push_back(cur); cur.clear(); }
        else if (ch != '\r') { cur.push_back(ch); }
    }
    out.push_back(cur);
    return out;
}

std::string trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    std::size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

int to_int(const std::string& s) {
    try { return std::stoi(trim(s)); } catch (...) { return 0; }
}

bool is_comment_or_blank(const std::string& line) {
    std::string t = trim(line);
    return t.empty() || t[0] == '#';
}

// A data row for the numeric tables = a line whose first non-space char is a digit or '-'.
bool is_num_row(const std::string& line) {
    std::string t = trim(line);
    if (t.empty() || t[0] == '#') return false;
    return std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-';
}

bool is_int_token(const std::string& t) {
    if (t.empty()) return false;
    return std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-';
}

std::vector<int> parse_ints(const std::string& line) {
    std::vector<int> v;
    for (const std::string& tok : split_tabs(line)) {
        std::string t = trim(tok);
        if (t.empty()) continue;
        if (t[0] == '#') break;  // trailing comment column
        if (is_int_token(t)) v.push_back(to_int(t));
    }
    return v;
}

// 0x46DA80's order, which is the order of the columns in the file.
struct EconColumn {
    const char* name;
    int EconomicsRow::*at;
};
constexpr EconColumn kEconColumns[] = {
    {"Gp", &EconomicsRow::profit_group}, {"CC", &EconomicsRow::city_capacity}, {"CC Min", &EconomicsRow::cc_min},
    {"CC Max", &EconomicsRow::cc_max}, {"NP", &EconomicsRow::number_present}, {"RC", &EconomicsRow::rc_group},
    {"LV Min", &EconomicsRow::lv_min}, {"LV Max", &EconomicsRow::lv_max}, {"Time", &EconomicsRow::setup_time},
    {"Ft Max", &EconomicsRow::float_max}, {"PR", &EconomicsRow::protection}, {"CT", &EconomicsRow::content},
    {"Pop", &EconomicsRow::populace}, {"Prod", &EconomicsRow::produce}, {"Type", &EconomicsRow::type},
    {"Size", &EconomicsRow::size}, {"Clothes", &EconomicsRow::clothes}, {"IC", &EconomicsRow::inherent_costs},
    {"SV", &EconomicsRow::stock_value}, {"IP", &EconomicsRow::inherent_profit}, {"bref", &EconomicsRow::bref},
    {"Set up", &EconomicsRow::setup_cost}, {"Union", &EconomicsRow::union_flag},
    {"mn Pl G", &EconomicsRow::min_police_guard}, {"mx Pl G", &EconomicsRow::max_police_guard},
    {"mn Pl P", &EconomicsRow::min_police_patrol}, {"mx Pl P", &EconomicsRow::max_police_patrol},
    {"FBI Grd", &EconomicsRow::fbi_guard}, {"Capacit", &EconomicsRow::capacity}, {"Liquor", &EconomicsRow::liquor},
    {"Stolen", &EconomicsRow::stolen}, {"C.feit", &EconomicsRow::cfeit}, {"S.plier", &EconomicsRow::supplier},
    {"Consumer", &EconomicsRow::consumer}, {"Mn POut", &EconomicsRow::min_profit_out},
    {"Mx POut", &EconomicsRow::max_profit_out}};
constexpr const char* kEconWords[5] = {"An", "The", "At the", "Of the", "On the"};
constexpr int kMostRows = 4096;   // a count beyond this is no count

std::array<int*, 21> illegal_numbers(IllegalEconRow& row) {   // 0x4FB0E0's order
    return {&row.profit_group, &row.cc_group, &row.rc_group, &row.lv_min,
            &row.lv_max, &row.setup_weeks, &row.content, &row.populace,
            &row.inherent_costs, &row.stock_value, &row.size,
            &row.inherent_profit, &row.bref, &row.setup_cost, &row.union_flag,
            &row.capacity, &row.liquor, &row.stolen, &row.cfeit,
            &row.supplier, &row.consumer};
}

// A column line that has every name, but in an order of its own: only a mod can have that.
bool columns_moved(const std::map<std::string, std::size_t>& col) {
    std::size_t last = 0;
    bool moved = false;
    const auto one = [&](const char* name) {
        const auto it = col.find(name);
        if (it == col.end()) return false;
        moved |= it->second < last;
        last = it->second;
        return true;
    };
    for (const EconColumn& c : kEconColumns)
        if (!one(c.name)) return false;
    for (const char* w : kEconWords)
        if (!one(w)) return false;
    return moved;
}

// 0x46E7D0: the totals, then for each group its count, its number and its businesses, one field after the other.
// Comments (the line with the columns' names is one) and the tabs between the fields mean nothing to it.
std::optional<std::vector<EconomicsRow>> economics_in_order(const std::string& text, std::string* why = nullptr) {
    const auto fail = [why](std::string s) {
        if (why) *why = std::move(s);
        return std::nullopt;
    };
    TokenFile f(text);
    std::int32_t total = 0, groups = 0;
    if (!f.read_int(total) || !f.read_int(groups) || total <= 0 || total > kMostRows)
        return fail("it does not begin with the number of businesses and of groups");
    std::vector<EconomicsRow> rows;
    for (std::int32_t g = 0; g < groups; ++g) {
        std::int32_t count = 0, group = 0;
        if (!f.read_int(count) || !f.read_int(group))
            return fail("no count and number of a group after " + std::to_string(rows.size()) + " businesses");
        if (group < 0 || group > 7) break;   // the switch's default leaves the loop
        for (std::int32_t i = 0; i < count; ++i) {
            if (static_cast<std::int32_t>(rows.size()) >= total)   // the original writes past its array
                return fail("the groups hold more than the " + std::to_string(total) + " businesses of the first line");
            EconomicsRow row;
            bool ok = f.read_string(row.name);
            row.name = trim(row.name);
            for (const EconColumn& c : kEconColumns) {
                std::int32_t v = 0;
                ok &= f.read_int(v);
                row.*c.at = v;
            }
            for (std::string& w : row.grammar) {
                ok &= f.read_string(w);
                w = trim(w);
            }
            if (!ok)
                return fail("business " + std::to_string(rows.size() + 1) + " (\"" + row.name.substr(0, 40) +
                            "\") is not a name, 36 numbers and five texts");
            row.group = group;
            rows.push_back(std::move(row));
        }
    }
    if (rows.empty()) return fail("no businesses");
    return rows;
}

}  // namespace

bool is_business_line(const std::string& line) {
    const std::vector<std::string> f = split_tabs(line);
    if (f.empty()) return false;
    const std::string name = trim(f[0]);
    bool other = false;
    for (const char c : name) {
        const auto ch = static_cast<unsigned char>(c);
        if (std::isalpha(ch)) return true;
        other |= ch >= 0x80;
    }
    return other && f.size() > 20;   // the stray bytes a packed table ends in have no columns
}

std::optional<EconomicsTable> EconomicsTable::parse(const std::string& text) {
    // Collect all lines up front: the column-header comment sits INSIDE group
    // 0's section (after the totals line and group 0's count row), so the data
    // walk must restart from the top once the header is found.
    std::vector<std::string> lines;
    {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) lines.push_back(std::move(line));
    }

    // 1) Find the header row: it contains "bref" and "Gp".
    std::map<std::string, std::size_t> col;
    for (const std::string& line : lines) {
        if (line.find("bref") != std::string::npos && line.find("Gp") != std::string::npos) {
            auto toks = split_tabs(line);
            for (std::size_t i = 0; i < toks.size(); ++i) {
                std::string k = trim(toks[i]);
                if (!k.empty() && k != "#") col[k] = i;
            }
            break;
        }
    }
    if (!columns_moved(col))
        if (auto rows = economics_in_order(text)) {
            EconomicsTable tbl;
            tbl.rows_ = std::move(*rows);
            return tbl;
        }
    // Not the original's way: a mod's table with columns in another order, or with counts that are not kept.
    if (col.find("bref") == col.end() || col.find("Gp") == col.end()) return std::nullopt;

    auto get = [&](const std::vector<std::string>& f, const char* name) -> int {
        auto it = col.find(name);
        if (it == col.end() || it->second >= f.size()) return 0;
        return to_int(f[it->second]);
    };
    auto get_str = [&](const std::vector<std::string>& f, const char* name) -> std::string {
        auto it = col.find(name);
        if (it == col.end() || it->second >= f.size()) return "";
        return trim(f[it->second]);
    };

    // 2) Data rows: non-comment lines whose first field is a business name.
    // Numeric 2-token rows are the group-section headers {typeCount, groupId}
    // (the very first one is the file totals {171, 8}); the loader 0x46E7D0
    // stamps the current group id onto every record it reads (14 §2 / 05 §2.1).
    EconomicsTable tbl;
    bool seen_totals = false;
    int cur_group = 0;
    for (const std::string& line : lines) {
        if (is_comment_or_blank(line)) continue;
        auto f = split_tabs(line);
        if (f.empty()) continue;
        std::string name = trim(f[0]);
        if (name.empty()) continue;               // section-count rows have empty col 0
        if (!is_business_line(line)) {
            // Group-count row, e.g. "117\t0" ({typeCount, groupId}); the first
            // numeric pair in the file is the totals line "171\t8".
            std::vector<int> ints = parse_ints(line);
            if (ints.size() == 2) {
                if (!seen_totals) seen_totals = true;
                else cur_group = ints[1];
            }
            continue;
        }

        EconomicsRow row;
        row.name = name;
        row.group = cur_group;
        for (const EconColumn& c : kEconColumns) row.*c.at = get(f, c.name);
        for (std::size_t w = 0; w < row.grammar.size(); ++w) row.grammar[w] = get_str(f, kEconWords[w]);
        tbl.rows_.push_back(std::move(row));
    }
    if (tbl.rows_.empty()) return std::nullopt;
    return tbl;
}

std::optional<EconomicsTable> EconomicsTable::load(const std::filesystem::path& path) {
    const DataFile f = read_data_file(std::filesystem::path(path));   // 0x701470's rule
    if (!f.ok()) return std::nullopt;
    return parse(f.text);
}

std::optional<IntTable> IntTable::parse_original(const std::string& text, bool rows_first, int cols) {
    TokenFile f(text);
    std::int32_t r = 16, c = 0;   // 0x46EA10 / 0x46EB10 / 0x46EC10: the columns' count, then 16 bands
    if (rows_first && !f.read_int(r)) return std::nullopt;   // 0x4FB740: rows and columns
    if (!f.read_int(c) || c < cols || c > kMostRows || r <= 0 || r > kMostRows) return std::nullopt;
    IntTable t;
    for (std::int32_t i = 0; i < r; ++i) {
        std::vector<int> row(static_cast<std::size_t>(c));
        for (int& v : row) {
            std::int32_t n = 0;
            if (!f.read_int(n)) return std::nullopt;
            v = n;
        }
        t.rows_.push_back(std::move(row));
    }
    return t;
}

std::optional<IntTable> IntTable::parse(const std::string& text, int expected_cols) {
    std::istringstream in(text);
    std::string line;
    IntTable t;
    // The original grammar opens every table with a lone count line (u32
    // colCount/groupCount) before the 16 fixed rows. Skip exactly ONE leading
    // single-int line — including for 1-column tables: Empty Land Cost's count
    // line "1" was previously kept as row 0, shifting every band.
    bool skipped_count = false;
    while (std::getline(in, line)) {
        if (!is_num_row(line)) continue;
        std::vector<int> row = parse_ints(line);
        if (row.empty()) continue;
        if (!skipped_count && t.rows_.empty() && row.size() == 1) {
            skipped_count = true;
            continue;
        }
        if (expected_cols > 0 && static_cast<int>(row.size()) != expected_cols) continue;
        t.rows_.push_back(std::move(row));
    }
    if (t.rows_.empty()) return std::nullopt;
    return t;
}

std::optional<IntTable> IntTable::load(const std::filesystem::path& path, int expected_cols) {
    const DataFile f = read_data_file(std::filesystem::path(path));   // 0x701470's rule
    if (!f.ok()) return std::nullopt;
    return parse(f.text, expected_cols);
}

std::optional<MarketShareTable> MarketShareTable::parse(const std::string& text) {
    {   // 0x46ED10: a count, then so many {owned, factor}
        TokenFile f(text);
        std::int32_t n = 0;
        MarketShareTable t;
        bool ok = f.read_int(n) && n > 0 && n <= 255;
        for (std::int32_t i = 0; ok && i < n; ++i) {
            std::int32_t owned = 0, factor = 0;
            ok = f.read_int(owned) && f.read_int(factor);
            t.factor_.push_back(factor);
        }
        if (ok) return t;
    }
    std::istringstream in(text);
    std::string line;
    MarketShareTable t;
    while (std::getline(in, line)) {
        if (!is_num_row(line)) continue;
        std::vector<int> row = parse_ints(line);
        if (row.size() == 1) continue;      // the leading "40" count line
        if (row.size() >= 2) t.factor_.push_back(row[1]);  // {owned, factor}
    }
    if (t.factor_.empty()) return std::nullopt;
    return t;
}

std::optional<MarketShareTable> MarketShareTable::load(const std::filesystem::path& path) {
    const DataFile f = read_data_file(std::filesystem::path(path));   // 0x701470's rule
    if (!f.ok()) return std::nullopt;
    return parse(f.text);
}

int MarketShareTable::factor(int owned) const {
    if (factor_.empty()) return 100;
    if (owned < 1) owned = 1;
    std::size_t i = static_cast<std::size_t>(owned - 1);
    if (i >= factor_.size()) i = factor_.size() - 1;
    return factor_[i];
}

// Illegal Economics: token-order parse (the original reader 0x4FB0E0 walks
// sequential tokens; the stock file's name column has a variable tab count,
// so header-position mapping would mis-align — unlike the legal table).
std::optional<IllegalEconomicsTable> IllegalEconomicsTable::parse(const std::string& text) {
    {   // 0x4FB6A0: 15 records and no count; 0x4FB0E0: the name, 21 numbers, five texts
        TokenFile f(text);
        IllegalEconomicsTable t;
        bool ok = true;
        for (int i = 0; ok && i < 15; ++i) {
            IllegalEconRow row;
            ok = f.read_string(row.name);
            row.name = trim(row.name);
            for (int* v : illegal_numbers(row)) {
                std::int32_t n = 0;
                ok &= f.read_int(n);
                *v = n;
            }
            for (std::string& w : row.grammar) {
                ok &= f.read_string(w);
                w = trim(w);
            }
            t.rows_.push_back(std::move(row));
        }
        if (ok) return t;
    }
    std::istringstream in(text);
    std::string line;
    IllegalEconomicsTable tbl;
    while (std::getline(in, line)) {
        if (is_comment_or_blank(line)) continue;
        auto f = split_tabs(line);
        if (f.empty()) continue;
        std::string name = trim(f[0]);
        if (!is_business_line(line)) continue;   // header/count rows

        // 21 numeric tokens in file order, then the 5 grammar strings.
        IllegalEconRow row;
        row.name = name;
        const std::array<int*, 21> slots = illegal_numbers(row);
        std::size_t ni = 0, gi = 0;
        for (std::size_t i = 1; i < f.size(); ++i) {
            std::string t = trim(f[i]);
            if (t.empty()) continue;
            if (ni < slots.size()) {
                if (!is_int_token(t)) break;   // malformed row: stop
                *slots[ni++] = to_int(t);
            } else if (gi < row.grammar.size()) {
                row.grammar[gi++] = t;
            }
        }
        if (ni == slots.size()) tbl.rows_.push_back(std::move(row));
    }
    if (tbl.rows_.empty()) return std::nullopt;
    return tbl;
}

std::optional<IllegalEconomicsTable> IllegalEconomicsTable::load(const std::filesystem::path& path) {
    const DataFile f = read_data_file(std::filesystem::path(path));   // 0x701470's rule
    if (!f.ok()) return std::nullopt;
    return parse(f.text);
}

// Land Value Reductions.txt: one data line of 5 u8 tokens
// {Fires, Bombs, Kills, Kidnaps, Robberies} (loader 0x46EDF0).
std::optional<std::array<std::uint8_t, 5>> read_land_value_reductions(const std::string& text) {
    {
        TokenFile f(text);
        std::array<std::uint8_t, 5> v{};
        bool ok = true;
        for (std::uint8_t& x : v) ok &= f.read_byte(x);
        if (ok) return v;
    }
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        std::vector<int> v = parse_ints(line);
        if (v.size() >= 5) {
            std::array<std::uint8_t, 5> out{};
            for (int i = 0; i < 5; ++i)
                out[static_cast<std::size_t>(i)] =
                    static_cast<std::uint8_t>(v[static_cast<std::size_t>(i)]);
            return out;
        }
    }
    return std::nullopt;
}

// The original's way first; a table of a mod may be laid out more freely.
std::optional<IntTable> read_int_table(const std::string& text, bool rows_first, int cols) {
    auto t = IntTable::parse_original(text, rows_first, cols);
    return t ? t : IntTable::parse(text, cols);
}

namespace {
// ---- why a table did not parse (run only after a parse failed; the
// parsers above skip lines they cannot use, so a table fails only when no row
// of the wanted shape is left - these name the first line that missed it) ----
std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> v;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) v.push_back(std::move(line));
    return v;
}

std::string diag_economics(const std::string& text) {
    std::string why;
    (void)economics_in_order(text, &why);
    return why + " (" + std::to_string(text.size()) + " bytes, " + std::to_string(lines_of(text).size()) + " lines)";
}

std::string diag_int_table(const std::string& text, int cols) {
    const auto lines = lines_of(text);
    bool skipped_count = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!is_num_row(lines[i])) continue;
        const std::vector<int> row = parse_ints(lines[i]);
        if (row.empty()) continue;
        if (!skipped_count && row.size() == 1) {
            skipped_count = true;
            continue;
        }
        if (cols > 0 && static_cast<int>(row.size()) != cols)
            return "line " + std::to_string(i + 1) + " has " + std::to_string(row.size()) +
                   " numbers, expected " + std::to_string(cols);
    }
    return "no rows of " + std::to_string(cols) + " numbers (after the count line)";
}

std::string diag_market_share(const std::string&) {
    return "no {owned, factor} rows (lines of two or more numbers)";
}

std::string diag_lvr(const std::string&) {
    return "no line of 5 numbers {Fires, Bombs, Kills, Kidnaps, Robberies}";
}

std::string diag_illegal(const std::string& text) {
    const auto lines = lines_of(text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (is_comment_or_blank(lines[i])) continue;
        const auto f = split_tabs(lines[i]);
        const std::string name = f.empty() ? std::string() : trim(f[0]);
        if (!is_business_line(lines[i])) continue;
        std::size_t n = 0;
        for (std::size_t k = 1; k < f.size(); ++k) {
            const std::string t = trim(f[k]);
            if (t.empty()) continue;
            if (!is_int_token(t)) break;
            ++n;
        }
        if (n < 21)
            return "line " + std::to_string(i + 1) + " (\"" + name + "\") has " +
                   std::to_string(n) + " numbers before the names, expected 21";
    }
    return "no rows (a name then 21 numbers)";
}

// One table: open through 0x701470's rule, then parse; on a failure say why.
template <class Parse, class Diag>
auto load_one(const std::filesystem::path& data_dir, std::uint32_t addr, const char* retail_name,
              DataLoadError* err, Parse parse, Diag diag) -> decltype(parse(std::string())) {
    // The literal at `addr` keeps the spelling 0x701470 left in it.
    RetailName& literal =
        data::retail_name(addr, (std::string("Data\\") + retail_name).c_str());
    const DataFile f = read_data_file_in_dir(data_dir, literal);
    const std::string shown_name = std::string("Data\\") + retail_name;
    if (!f.ok()) {
        if (err) err->add(shown_name, f.why());
        return std::nullopt;
    }
    auto t = parse(f.text);
    if (!t && err)
        err->add(shown_name, f.opened + " (" + (f.decoded ? "decoded" : "plain") +
                                 ") did not parse: " + diag(f.text));
    return t;
}
}  // namespace

std::optional<EconomyTables> EconomyTables::load_from_dir(const std::filesystem::path& data_dir,
                                                          DataLoadError* err) {
    // 0x5330C0 (New City) / 0x450F80 (scenario): retail calls every legal loader
    // even after one fails (`v &= loader(..)`, @0x533122-0x53317B), then the two
    // illegal ones (@0x5331D9 / 0x5331EE). Names exactly as retail passes them.
    auto econ = load_one(data_dir, 0x7C0698, "economics.txt", err,
                         [](const std::string& t) { return EconomicsTable::parse(t); },
                         diag_economics);
    auto rc = load_one(data_dir, 0x79D064, "RunningCosts.txt", err,
                       [](const std::string& t) { return read_int_table(t, false, 8); },
                       [](const std::string& t) { return diag_int_table(t, 8); });
    auto ig = load_one(data_dir, 0x79D07C, "Income Groups.txt", err,
                       [](const std::string& t) { return read_int_table(t, false, 41); },
                       [](const std::string& t) { return diag_int_table(t, 41); });
    auto el = load_one(data_dir, 0x79D094, "Empty Land Cost.txt", err,
                       [](const std::string& t) { return read_int_table(t, false, 1); },
                       [](const std::string& t) { return diag_int_table(t, 1); });
    auto ms = load_one(data_dir, 0x79D0B0, "Market Share.txt", err,
                       [](const std::string& t) { return MarketShareTable::parse(t); },
                       diag_market_share);
    auto lv = load_one(data_dir, 0x79D0C8, "Land Value Reductions.txt", err,
                       [](const std::string& t) { return read_land_value_reductions(t); }, diag_lvr);
    if (!econ || !rc || !ig || !el || !ms || !lv) {
        // 0x5330C0 @0x5331AC (MessageBoxA, caption "Error...").
        if (err && err->retail_text.empty())
            err->retail_text =
                "Sorry..\n\nUnable to start game as I can't access the economic model";
        return std::nullopt;
    }
    auto ie = load_one(data_dir, 0x79D15C, "illegal economics.txt", err,
                       [](const std::string& t) { return IllegalEconomicsTable::parse(t); },
                       diag_illegal);
    auto ip = load_one(data_dir, 0x79D178, "illegal profit.txt", err,
                       [](const std::string& t) { return read_int_table(t, true, 5); },
                       [](const std::string& t) { return diag_int_table(t, 5); });
    if (!ie || !ip) {
        // 0x5330C0 @0x53321F.
        if (err && err->retail_text.empty())
            err->retail_text =
                "Sorry..\n\nUnable to start game as I can't access the illegal economics";
        return std::nullopt;
    }

    EconomyTables t;
    t.economics = std::move(*econ);
    t.income_groups = std::move(*ig);
    t.running_costs = std::move(*rc);
    t.empty_land_cost = std::move(*el);
    t.market_share = std::move(*ms);
    t.illegal_economics = std::move(*ie);
    t.illegal_profit = std::move(*ip);
    t.land_value_reductions = *lv;
    return t;
}

}  // namespace goc::data
