#include "core/rules/mod_tables.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <utility>

namespace goc::core {
namespace {

constexpr ModFileKind kKinds[] = {
    {"Business Suspicion.txt", "Business Suspicion", false},
    {"CART.txt", "CART", false},
    {"Character Generation.txt", "Character Generation", false},
    {"Constants.txt", "Constants", false},
    {"crime.txt", "crime", false},
    {"Damage Table.txt", "Damage Table", false},
    {"economics.txt", "economics", false},
    {"Empty Land Cost.txt", "Empty Land Cost", true},
    {"Hit Table.txt", "Hit Table", false},
    {"Hoods.txt", "Hoods", false},
    {"illegal economics.txt", "illegal economics", false},
    {"Illegal Profit.txt", "Illegal Profit", true},
    {"Income Groups.txt", "Income Groups", true},
    {"Land Value Reductions.txt", "Land Value Reductions", true},
    {"Market Share.txt", "Market Share", true},
    {"RunningCosts.txt", "RunningCosts", true},
    {"Street.ver", "Street.ver", true},
    {"Street.hor", "Street.hor", true},
    {"Names.dat", "Names", false},
};

// The businesses of economics.txt, record by record. The city's builders go by a record's place, its
// structural type and its size, and the streets' art exists for these only.
constexpr std::size_t kBusinesses = data::kBusinessKinds;
constexpr char kTypes[] =
    "000000000000000000000000000000030000000000000000000000000000000000045000000000000000000000000000000000"
    "600000000000000111111111111111111111191181111111c2b07a000000000000002";
constexpr char kSizes[] =
    "111133111111111311131111113111181111111111111111311111111111111111188113131111131111111111111113311111"
    "331111113111111999999999999999999999999999999999189199999999999999998";
static_assert(sizeof kTypes == kBusinesses + 1 && sizeof kSizes == kBusinesses + 1);
constexpr const auto& kGroups = data::kBusinessGroups;


struct Range { long long lo, hi; };

std::string trim(std::string_view s) {
    const std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string_view::npos) return {};
    return std::string(s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1));
}

std::vector<std::string> lines_of(std::string_view text) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        out.emplace_back(text.substr(at, end - at));
        if (!out.back().empty() && out.back().back() == '\r') out.back().pop_back();
        at = end + 1;
    }
    return out;
}

std::vector<std::string> tab_fields(std::string_view line) {
    std::vector<std::string> out;
    for (std::size_t at = 0;;) {
        const std::size_t end = line.find('\t', at);
        out.push_back(trim(line.substr(at, end == std::string_view::npos ? end : end - at)));
        if (end == std::string_view::npos) return out;
        at = end + 1;
    }
}

bool whole_number(std::string_view t, long long& v) {
    const bool neg = !t.empty() && t.front() == '-';
    if (neg) t.remove_prefix(1);
    if (t.empty() || t.size() > 9) return false;
    v = 0;
    for (const char c : t) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        v = v * 10 + (c - '0');
    }
    if (neg) v = -v;
    return true;
}

// Collects the first problem of one file.
struct Check {
    const char* file;
    std::string problem;

    bool fail(const std::string& what) {
        if (problem.empty()) problem = std::string(file) + " " + what;
        return false;
    }
    bool within(long long v, Range r, const std::string& what) {
        if (v >= r.lo && v <= r.hi) return true;
        return fail(what + " is " + std::to_string(v) + ", it must be " + std::to_string(r.lo) +
                    (r.hi > r.lo ? " to " + std::to_string(r.hi) : std::string{}));
    }

    // The numbers of a table that holds nothing but numbers and '#' comments, line by line.
    struct Line {
        std::size_t at;   // in the file, from 1
        std::vector<long long> v;
    };
    bool numbers(const std::string& text, std::vector<Line>& out) {
        const auto lines = lines_of(text);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string_view line = std::string_view(lines[i]).substr(0, lines[i].find('#'));
            Line l{i + 1, {}};
            for (std::size_t a = line.find_first_not_of(" \t\r"); a != std::string_view::npos;) {
                const std::size_t b = std::min(line.find_first_of(" \t\r", a), line.size());
                long long v = 0;
                if (!whole_number(line.substr(a, b - a), v))
                    return fail("line " + std::to_string(l.at) + ": \"" +
                                std::string(line.substr(a, std::min<std::size_t>(b - a, 24))) + "\" is not a number");
                l.v.push_back(v);
                a = line.find_first_not_of(" \t\r", b);
            }
            if (!l.v.empty()) out.push_back(std::move(l));
        }
        return true;
    }
    // The same numbers with tabs between them: the game's table reader takes nothing else.
    std::string tabbed(const std::string& text) {
        std::vector<Line> lines;
        numbers(text, lines);
        std::string out;
        for (const Line& l : lines) {
            for (std::size_t i = 0; i < l.v.size(); ++i) out += (i ? "\t" : "") + std::to_string(l.v[i]);
            out += '\n';
        }
        return out;
    }
    bool flat(const std::string& text, std::vector<long long>& out) {
        std::vector<Line> lines;
        if (!numbers(text, lines)) return false;
        for (const Line& l : lines) out.insert(out.end(), l.v.begin(), l.v.end());
        return true;
    }

    // A count line (`head`), then `rows` lines of `cols` numbers.
    bool matrix(const std::string& text, const std::vector<long long>& head, std::size_t rows, std::size_t cols,
                Range range) {
        std::vector<Line> lines;
        if (!numbers(text, lines)) return false;
        std::size_t first = 0;
        if (!head.empty()) {
            std::string want;
            for (const long long v : head) want += (want.empty() ? "" : " ") + std::to_string(v);
            if (lines.empty() || lines[0].v != head) return fail("must begin with the line \"" + want + "\"");
            first = 1;
        }
        if (lines.size() - first != rows)
            return fail("has " + std::to_string(lines.size() - first) + " rows of numbers, the game needs " +
                        std::to_string(rows));
        for (std::size_t i = first; i < lines.size(); ++i) {
            const std::string at = "line " + std::to_string(lines[i].at);
            if (lines[i].v.size() != cols)
                return fail(at + " has " + std::to_string(lines[i].v.size()) + " numbers, the game needs " +
                            std::to_string(cols));
            for (const long long v : lines[i].v)
                if (!within(v, range, at + ": a number")) return false;
        }
        return true;
    }
};

bool check_constants(Check& c, const std::string& text) {
    std::vector<long long> v;
    if (!c.flat(text, v)) return false;
    constexpr std::size_t n = data::GameConstants::kCount;
    if (v.size() != n)
        return c.fail("has " + std::to_string(v.size()) + " numbers, the game needs " + std::to_string(n));
    using G = data::GameConstants;
    for (std::size_t i = 0; i < n; ++i) {
        Range r{-100000, 100000};
        const char* what = "";
        // Fear and hostility of every kind of person, rolled as base + rand % range: a range, then a base.
        if (i >= G::kOwnerFearRange && i <= G::kMayorHostilityBase)
            r = i % 2 == 0 ? Range{1, 1000} : Range{-1000, 1000};
        // Bribe prices are multiplied by a case's weight in 32 bits; the original's largest is 20,000.
        if (i >= G::kOwnerCaseBribeBase && i < G::kElectionMinBlocks) r = {0, 100000};
        switch (i) {
            case G::kCiviliansInCity: r = {0, 4000}; what = " (citizens)"; break;
            case G::kJudges: r = {1, 100}; what = " (judges)"; break;
            case G::kAttorneys: r = {1, 100}; what = " (attorneys)"; break;
            case G::kStartingExplosives: r = {0, 50}; what = " (dynamite)"; break;
            case G::kStartingVehicles: r = {0, 10}; what = " (cars)"; break;
            case G::kPoliceInCity: r = {0, 800}; what = " (police)"; break;
            case G::kFbiInCity: r = {0, 200}; what = " (F.B.I.)"; break;
            case G::kLoyaltyRange: r = {1, 1000}; break;
            case G::kElectionCostDivisor: r = {1, 1000}; break;
            case G::kMayorPolicePatrolDivisor: r = {1, 100000}; break;
            default: break;
        }
        if (!c.within(v[i], r, "number " + std::to_string(i + 1) + what)) return false;
    }
    return true;
}

constexpr std::size_t kOrders = 61;

bool check_crime(Check& c, const std::string& text) {
    static constexpr const char* kColumn[9] = {"order time", "manpower", "max manpower", "suspicion", "sentence",
                                              "investigation", "public risk", "private risk", "priority"};
    std::size_t rows = 0;
    const auto lines = lines_of(text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = std::string_view(lines[i]).substr(0, lines[i].find('#'));
        if (trim(line).empty()) continue;
        // The columns as CrimeTable::parse counts them: only an empty one is no column. One that holds
        // spaces would otherwise move every later number along in the game.
        std::vector<std::string> f;
        for (std::size_t a = 0; a <= line.size();) {
            const std::size_t b = std::min(line.find('\t', a), line.size());
            if (b > a) f.emplace_back(line.substr(a, b - a));
            a = b + 1;
        }
        const std::string at = "line " + std::to_string(i + 1);
        if (f.size() < 11)
            return c.fail(at + " has " + std::to_string(f.size()) + " columns, an order needs 11, split by tabs");
        for (std::size_t k = 0; k < 9; ++k) {
            long long v = 0;
            if (!whole_number(trim(f[k]), v))
                return c.fail(at + ": " + kColumn[k] + " \"" + f[k] + "\" is not a number");
            if (!c.within(v, {0, k == 0 ? data::CrimeTable::kWeek : 255}, at + ": " + kColumn[k])) return false;
        }
        if (f[9].size() > 64 || f[10].size() > 64) return c.fail(at + " has a text longer than 64 letters");
        ++rows;
    }
    if (rows != kOrders)
        return c.fail("has " + std::to_string(rows) + " orders, the game needs " + std::to_string(kOrders));
    return true;
}

// Hit Table and Damage Table: the number of weapons, then for each its length and that many numbers. The
// original's own files end one number short (the game reads 0 there), and its Damage Table holds one block
// more than it says, which the game never reads.
bool check_weapons(Check& c, const std::string& text, std::size_t weapons, std::size_t length, Range range) {
    std::vector<long long> v;
    if (!c.flat(text, v)) return false;
    const std::size_t all = 1 + weapons * (length + 1);
    if (v.size() + 1 < all || v.size() > all + length + 1)
        return c.fail("has " + std::to_string(v.size()) + " numbers, the game needs " + std::to_string(all));
    if (v[0] != static_cast<long long>(weapons))
        return c.fail("must begin with the number of weapons, " + std::to_string(weapons));
    for (std::size_t w = 0; w < weapons; ++w) {
        const std::string who = "weapon " + std::to_string(w + 1);
        const std::size_t at = 1 + w * (length + 1);
        if (v[at] != static_cast<long long>(length))
            return c.fail(who + " must begin with its length, " + std::to_string(length));
        for (std::size_t k = 1; k <= length && at + k < v.size(); ++k)
            if (!c.within(v[at + k], range, who + ": a number")) return false;
    }
    return true;
}

bool check_cart(Check& c, const std::string& text) {
    std::vector<long long> v;
    if (!c.flat(text, v)) return false;
    std::size_t at = 0;
    const auto next = [&](Range r, const char* what, long long& out) {
        if (at >= v.size()) return c.fail("ends in the middle of an attack");
        out = v[at++];
        return c.within(out, r, what);
    };
    long long types = 0, x = 0, rows = 0;
    if (!next({16, 16}, "the number of attack types", types)) return false;
    for (long long t = 0; t < types; ++t) {
        if (!next({0, 255}, "an attack type's number", x)) return false;
        for (int section = 0; section < 4; ++section) {
            if (!next({1, 32}, "a section's number of reactions", rows)) return false;
            for (long long r = 0; r < rows; ++r) {
                if (!next({0, 12}, "a reaction (the first number of a row)", x)) return false;
                for (int k = 0; k < 4; ++k)
                    if (!next({0, 255}, "a number", x)) return false;
            }
        }
    }
    if (at != v.size()) return c.fail("has more numbers than its attacks say");
    return true;
}

// A count, then `count` records of `ranges` numbers each.
bool check_records(Check& c, const std::string& text, Range count, const std::vector<Range>& ranges,
                   const char* record) {
    std::vector<long long> v;
    if (!c.flat(text, v)) return false;
    if (v.empty()) return c.fail("holds no numbers");
    if (!c.within(v[0], count, std::string("the number of ") + record + "s")) return false;
    const std::size_t all = 1 + static_cast<std::size_t>(v[0]) * ranges.size();
    if (v.size() != all)
        return c.fail("has " + std::to_string(v.size()) + " numbers, the game needs " + std::to_string(all));
    for (std::size_t i = 1; i < v.size(); ++i) {
        const std::size_t k = (i - 1) % ranges.size();
        if (!c.within(v[i], ranges[k],
                      std::string(record) + " " + std::to_string((i - 1) / ranges.size() + 1) + ", number " +
                          std::to_string(k + 1)))
            return false;
    }
    return true;
}

bool check_chargen(Check& c, const std::string& text) {
    std::vector<Range> ranges = {{0, 10000}};   // weight
    for (int i = 0; i < 11; ++i) ranges.insert(ranges.end(), {{0, 255}, {0, 256}});   // least, spread
    return check_records(c, text, {18, 18}, ranges, "hood type");
}

bool check_hoods(Check& c, const std::string& text) {
    std::vector<Range> ranges = {{0, 1}, {0, 255}};        // gender, intelligence
    ranges.insert(ranges.end(), 10, Range{0, 255});        // skills
    ranges.insert(ranges.end(), {{0, 14}, {0, 255}, {0, 255}, {0, 255},        // name
                                 {0, 63}, {0, 3}, {0, 7}, {0, 1}, {0, 7}});   // face
    return check_records(c, text, {10, 40}, ranges, "hood");
}

bool check_economics(Check& c, const std::string& text) {
    struct Column { const char* name; Range range; };
    static constexpr Column kColumns[] = {
        {"Gp", {0, 40}},        {"CC", {0, 1000000}},   {"CC Min", {0, 1000000}}, {"CC Max", {0, 1000000}},
        {"NP", {0, 1000000}},   {"RC", {0, 255}},       {"LV Min", {0, 255}},     {"LV Max", {0, 255}},
        {"Time", {0, 255}},     {"Ft Max", {0, 1000000}}, {"PR", {0, 32767}},     {"CT", {0, 4}},
        {"Pop", {0, 255}},      {"Prod", {0, 255}},     {"Type", {0, 12}},        {"Size", {1, 9}},
        {"Clothes", {0, 10}},   {"IC", {0, 32767}},     {"SV", {0, 255}},         {"IP", {0, 32767}},
        {"bref", {0, 7}},       {"Set up", {0, 1000000}}, {"Union", {0, 255}},    {"mn Pl G", {0, 100}},
        {"mx Pl G", {0, 100}},  {"mn Pl P", {0, 100}},  {"mx Pl P", {0, 100}},    {"FBI Grd", {0, 100}},
        {"Capacit", {0, 255}},  {"Liquor", {0, 1}},     {"Stolen", {0, 1}},       {"C.feit", {0, 1}},
        {"S.plier", {0, 1}},    {"Consumer", {0, 1}},   {"Mn POut", {0, 255}},    {"Mx POut", {0, 255}}};
    static constexpr const char* kWords[] = {"An", "The", "At the", "Of the", "On the"};

    const auto lines = lines_of(text);
    std::vector<std::string> header;
    for (const std::string& line : lines)
        if (line.find("bref") != std::string::npos && line.find("Gp") != std::string::npos) {
            header = tab_fields(line);
            break;
        }
    if (header.empty()) return c.fail("has no line of column names (the one with \"Gp\" and \"bref\")");
    const auto column = [&](const char* name) -> std::size_t {
        return static_cast<std::size_t>(std::find(header.begin(), header.end(), name) - header.begin());
    };
    // A name twice would have the game read the other column than the one checked here.
    const auto one = [&](const char* name) {
        const auto n = std::count(header.begin(), header.end(), name);
        return n == 1 ? true : c.fail(std::string(n ? "has two columns \"" : "has no column \"") + name + "\"");
    };
    for (const Column& col : kColumns)
        if (!one(col.name)) return false;
    for (const char* w : kWords)
        if (!one(w)) return false;

    std::size_t row = 0, group = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        if (t.empty() || t.front() == '#') continue;
        const std::vector<std::string> f = tab_fields(lines[i]);
        const std::string name = f.front();
        if (!data::is_business_line(lines[i])) continue;   // a count of a group's businesses
        const std::string at = "line " + std::to_string(i + 1) + " (\"" + name.substr(0, 40) + "\")";
        if (row >= kBusinesses)
            return c.fail("has more than the game's " + std::to_string(kBusinesses) + " businesses");
        if (name.size() > 48) return c.fail(at + ": the name is longer than 48 letters");
        for (const Column& col : kColumns) {
            const std::size_t k = column(col.name);
            long long v = 0;
            if (k >= f.size() || !whole_number(f[k], v))
                return c.fail(at + ": column \"" + col.name + "\" holds no number");
            if (!c.within(v, col.range, at + ": " + col.name)) return false;
            const bool type = std::string_view(col.name) == "Type", size = std::string_view(col.name) == "Size";
            if (type || size) {
                const char ch = (type ? kTypes : kSizes)[row];
                const long long stock = ch <= '9' ? ch - '0' : ch - 'a' + 10;
                if (v != stock)
                    return c.fail(at + ": " + col.name + " must stay " + std::to_string(stock) +
                                  " (the city's buildings go by it)");
            }
        }
        for (const char* w : kWords) {
            const std::size_t k = column(w);
            if (k >= f.size() || f[k].empty() || f[k].size() > 64)
                return c.fail(at + ": column \"" + w + "\" needs a text of up to 64 letters");
        }

        ++row;
    }
    if (row != kBusinesses)
        return c.fail("has " + std::to_string(row) + " businesses, the game needs " + std::to_string(kBusinesses));
    const auto table = data::EconomicsTable::parse(text);
    if (!table || table->size() != kBusinesses) return c.fail("cannot be read");
    for (std::size_t i = 0; i < kBusinesses; ++i) {
        while (group + 1 < std::size(kGroups) && i >= kGroups[group + 1].first) ++group;
        if ((*table)[i].group != kGroups[group].group)
            return c.fail("has \"" + (*table)[i].name + "\" in another group than the game's (the lines that count "
                          "each group's businesses must stay)");
    }
    return true;
}

bool check_illegal(Check& c, const std::string& text) {
    constexpr std::size_t kTypesOf = 15;
    static constexpr Range kRange[21] = {{0, 40},  {0, 4},     {0, 255}, {0, 255}, {0, 255},   {0, 255},   {0, 4},
                                         {0, 255}, {0, 32767}, {0, 255}, {0, 255}, {0, 32767}, {0, 7},
                                         {0, 1000000},         {0, 255}, {0, 255}, {0, 1},     {0, 1},     {0, 1},
                                         {0, 1},   {0, 1}};
    std::size_t rows = 0;
    const auto lines = lines_of(text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        if (t.empty() || t.front() == '#') continue;
        std::vector<std::string> f = tab_fields(lines[i]);
        std::erase(f, std::string{});
        if (!data::is_business_line(lines[i])) continue;
        const std::string at = "line " + std::to_string(i + 1) + " (\"" + f.front().substr(0, 40) + "\")";
        if (f.size() != 27) return c.fail(at + " needs a name, 21 numbers and 5 texts, split by tabs");
        for (std::size_t k = 0; k < 21; ++k) {
            long long v = 0;
            if (!whole_number(f[k + 1], v)) return c.fail(at + ": \"" + f[k + 1] + "\" is not a number");
            if (!c.within(v, kRange[k], at + ": number " + std::to_string(k + 1))) return false;
        }
        for (const std::string& s : f)
            if (s.size() > 64) return c.fail(at + " has a text longer than 64 letters");
        ++rows;
    }
    if (rows != kTypesOf)
        return c.fail("has " + std::to_string(rows) + " businesses, the game needs " + std::to_string(kTypesOf));
    return true;
}

bool check_names(Check& c, const data::NamesDat& names) {
    if (names.groups().size() != 15) return c.fail("must hold 15 groups of names");
    // A man keeps the place of each of his names in one byte, and the game keeps a mark for every pair of a
    // forename and a surname: longer lists would be of no use and could take all the memory.
    constexpr std::size_t kMost = 256;
    for (const data::NameGroup& g : names.groups()) {
        if (g.male.empty() || g.surname.empty()) return c.fail("has a group with no forenames or no surnames");
        if (g.male.size() > kMost || g.female.size() > kMost || g.surname.size() > kMost)
            return c.fail("has a list of more than 256 names");
    }
    if (names.nicknames().empty()) return c.fail("has no nicknames");
    if (names.nicknames().size() > kMost) return c.fail("has more than 256 nicknames");
    return true;
}

// As load_street_pools splits them.
bool read_streets(Check& c, std::string_view text, std::vector<std::string>& out) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    for (std::string line : lines_of(text)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        if (line.size() > 32 ||
            std::any_of(line.begin(), line.end(), [](unsigned char ch) { return ch < 32; }))
            return c.fail("has a street name that is longer than 32 letters or holds odd characters");
        out.push_back(std::move(line));
    }
    if (out.empty() || out.size() > 1000) return c.fail("needs 1 to 1000 street names, one to a line");
    return true;
}

bool read_one(Check& c, const ModFile& f, ModTables& out) {
    const std::string_view name = c.file;
    if (name == "Names.dat") {
        out.names = data::NamesDat::from_file_bytes(data::Bytes(f.text.begin(), f.text.end()));
        if (!out.names) return c.fail("cannot be read: it is not a names file of the game");
        return check_names(c, *out.names);
    }
    if (f.text.find('\0') != std::string::npos)
        return c.fail("is not a plain text file (save it as ANSI or UTF-8, not UTF-16)");
    if (name == "Street.ver") return read_streets(c, f.text, out.street_ver);
    if (name == "Street.hor") return read_streets(c, f.text, out.street_hor);

    const std::string text = mod_text_clean(f.text);
    const auto matrix = [&](std::optional<data::IntTable>& table, const std::vector<long long>& head,
                            std::size_t rows, std::size_t cols, Range range) {
        if (!c.matrix(text, head, rows, cols, range)) return false;
        table = data::IntTable::parse(c.tabbed(text), static_cast<int>(cols));
        return table && table->rows() == rows ? true : c.fail("cannot be read");
    };
    const auto parsed = [&c](const auto& table) { return table ? true : c.fail("cannot be read"); };
    constexpr Range kMoney{0, 32767};

    if (name == "Constants.txt") {
        if (!check_constants(c, text)) return false;
        out.constants = data::GameConstants::parse(text);
        return parsed(out.constants);
    }
    if (name == "crime.txt") {
        if (!check_crime(c, text)) return false;
        out.crime = data::CrimeTable::parse(text);
        return out.crime && out.crime->size() == kOrders ? true : c.fail("cannot be read");
    }
    if (name == "Hit Table.txt" || name == "Damage Table.txt") {
        const bool hit = name == "Hit Table.txt";
        if (!check_weapons(c, text, hit ? 9 : 8, hit ? 8 : 56, {0, hit ? 1000 : 4})) return false;
        auto both = data::HitDamageTables::parse(text, text);
        if (!both) return c.fail("cannot be read");
        (hit ? out.hit : out.damage) = std::move(both->edit_hit());
        return true;
    }
    if (name == "economics.txt") {
        if (!check_economics(c, text)) return false;
        out.economics = data::EconomicsTable::parse(text);
        return parsed(out.economics);
    }
    if (name == "illegal economics.txt") {
        if (!check_illegal(c, text)) return false;
        out.illegal_economics = data::IllegalEconomicsTable::parse(text);
        return out.illegal_economics && out.illegal_economics->size() == 15 ? true : c.fail("cannot be read");
    }
    if (name == "Business Suspicion.txt") return matrix(out.suspicion, {}, 150, 15, {0, 255});
    if (name == "Income Groups.txt") return matrix(out.income_groups, {41}, 16, 41, {-32768, 32767});
    if (name == "RunningCosts.txt") return matrix(out.running_costs, {8}, 16, 8, kMoney);
    if (name == "Empty Land Cost.txt") return matrix(out.empty_land_cost, {1}, 16, 1, kMoney);
    if (name == "Illegal Profit.txt") return matrix(out.illegal_profit, {27, 5}, 27, 5, kMoney);
    if (name == "Market Share.txt") {
        if (!c.matrix(text, {40}, 40, 2, {0, 1000})) return false;
        out.market_share = data::MarketShareTable::parse(c.tabbed(text));
        return parsed(out.market_share);
    }
    if (name == "Land Value Reductions.txt") {
        if (!c.matrix(text, {}, 1, 5, {0, 255})) return false;
        std::vector<long long> v;
        c.flat(text, v);
        auto& to = out.land_value_reductions.emplace();
        for (std::size_t i = 0; i < to.size(); ++i) to[i] = static_cast<std::uint8_t>(v[i]);
        return true;
    }
    if (name == "CART.txt") {
        if (!check_cart(c, text)) return false;
        out.cart = data::CartTable::parse(text);
        return parsed(out.cart);
    }
    if (name == "Character Generation.txt") {
        if (!check_chargen(c, text)) return false;
        out.chargen = data::CharGenTable::parse(text);
        return parsed(out.chargen);
    }
    if (name == "Hoods.txt") {
        if (!check_hoods(c, text)) return false;
        out.hoods = data::HoodsTable::parse(text);
        return parsed(out.hoods);
    }
    return c.fail("is not one of the game's files");
}

}  // namespace

std::span<const ModFileKind> mod_file_kinds() { return kKinds; }

std::string mod_text_clean(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    while (!text.empty() && (static_cast<unsigned char>(text.back()) >= 0x80 || text.back() == '\x1A' ||
                             text.back() == '\0'))
        text.remove_suffix(1);
    return std::string(text);
}

bool read_mod_tables(const std::vector<ModFile>& files, ModTables& out, std::string* problem, std::string* file) {
    out = {};
    for (std::size_t i = 0; i < files.size(); ++i) {
        const ModFile& f = files[i];
        const auto kind = std::find_if(std::begin(kKinds), std::end(kKinds),
                                       [&f](const ModFileKind& k) { return f.name == k.name; });
        Check c{kind == std::end(kKinds) ? f.name.c_str() : kind->name, {}};
        const bool twice = std::any_of(files.begin(), files.begin() + static_cast<std::ptrdiff_t>(i),
                                       [&f](const ModFile& g) { return g.name == f.name; });
        if (twice) c.fail("is there twice");
        else if (kind == std::end(kKinds)) c.fail("is not one of the game's files");
        else read_one(c, f, out);
        if (!c.problem.empty()) {
            // A line of the file may be quoted in it: nothing that would break the line it is shown on.
            for (char& ch : c.problem)
                if (static_cast<unsigned char>(ch) < 32) ch = '?';
            if (problem) *problem = c.problem;
            if (file) *file = f.name;
            return false;
        }
    }
    return true;
}

void ModTables::overlay(data::EconomyTables& own) const {
    if (economics) {
        data::EconomicsTable mine = *economics;
        mine.take_names(own.economics);
        own.economics = std::move(mine);
    }
    if (illegal_economics) own.illegal_economics = *illegal_economics;
    if (income_groups) own.income_groups = *income_groups;
    if (running_costs) own.running_costs = *running_costs;
    if (empty_land_cost) own.empty_land_cost = *empty_land_cost;
    if (market_share) own.market_share = *market_share;
    if (illegal_profit) own.illegal_profit = *illegal_profit;
    if (land_value_reductions) own.land_value_reductions = *land_value_reductions;
}

bool ModTables::changes_money(const data::EconomyTables& own) const {
    const auto differs = [](const std::optional<data::IntTable>& mine, const data::IntTable& theirs) {
        if (!mine) return false;
        if (mine->rows() != theirs.rows() || mine->cols() != theirs.cols()) return true;
        for (std::size_t r = 0; r < theirs.rows(); ++r)
            for (std::size_t c = 0; c < theirs.cols(); ++c)
                if (mine->at(r, c) != theirs.at(r, c)) return true;
        return false;
    };
    if (differs(income_groups, own.income_groups) || differs(running_costs, own.running_costs) ||
        differs(illegal_profit, own.illegal_profit))
        return true;
    // The share multiplies the running costs, up to ten times in a mod.
    if (market_share)
        for (int owned = 1; owned <= 40; ++owned)
            if (market_share->factor(owned) != own.market_share.factor(owned)) return true;
    // The columns a week's income and costs are made of (Economy::weekly_income, weekly_cost, illegal_income).
    const auto rows_differ = [](const auto& mine, const auto& theirs, const auto& more) {
        if (!mine) return false;
        if (mine->size() != theirs.size()) return true;
        for (std::size_t i = 0; i < theirs.size(); ++i) {
            const auto &a = (*mine)[i], &b = theirs[i];
            if (a.inherent_profit != b.inherent_profit || a.inherent_costs != b.inherent_costs ||
                a.profit_group != b.profit_group || a.bref != b.bref || more(a) != more(b))
                return true;
        }
        return false;
    };
    return rows_differ(economics, own.economics,
                       [](const data::EconomicsRow& r) { return std::array{r.city_capacity, r.cc_min, r.cc_max}; }) ||
           rows_differ(illegal_economics, own.illegal_economics,
                       [](const data::IllegalEconRow& r) { return r.cc_group; });
}

}  // namespace goc::core
