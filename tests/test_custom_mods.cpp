// A custom game's mod folder. The folders and what is refused, what each file reaches, the save, and
// that the next game has the original's tables again.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "core/map/city_grid.h"
#include "core/police/fbi_pool.h"
#include "core/rules/custom_rules.h"
#include "core/rules/mod_tables.h"
#include "core/sim/save_state.h"
#include "custom_rig.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/data_file.h"
#include "data/xtx/xtx.h"
#include "game/command_log.h"
#include "game/mods.h"
#include "game/world_queries.h"

using goc::core::CustomGame;
using goc::core::ModFile;
using goc::game::list_mods;
using goc::game::load_mod;
using goc::game::make_mod;
using goc::game::ModInfo;
using goc::game::replay_state_hash;
using goctest::CustomRig;
namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kSeed = 20260712;

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void spit(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// A `mods` folder of its own, gone with the test.
struct ModsDir {
    fs::path dir;
    explicit ModsDir(const char* tag) : dir(goctest::temp_fixture_dir(std::string("cg16_mods_") + tag)) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~ModsDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::vector<ModFile> load(const std::string& name) const {
        std::string why;
        auto files = load_mod(dir, name, &why);
        if (!files) std::printf("  %s: %s\n", name.c_str(), why.c_str());
        return files ? *files : std::vector<ModFile>{};
    }
};

// One of the game's tables as plain text.
std::string stock(const char* leaf) {
    const auto f = goc::data::read_data_file(GOC_GAME_ROOT, std::string("Data\\") + leaf);
    const bool streets = std::string_view(leaf).starts_with("Street.");
    return f.ok() ? (streets ? f.text : goc::core::mod_text_clean(f.text)) : std::string{};
}

std::vector<std::string> split(const std::string& s, char by) {
    std::vector<std::string> out{{}};
    for (const char c : s) {
        if (c == by) out.emplace_back();
        else out.back() += c;
    }
    return out;
}

std::string join(const std::vector<std::string>& parts, char by) {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) out += (i ? std::string(1, by) : std::string{}) + parts[i];
    return out;
}

// Every number of a table of numbers, in the order the game reads them.
std::vector<long long> numbers(const std::string& text) {
    std::vector<long long> out;
    for (const std::string& line : split(text, '\n')) {
        std::string word;
        for (const char c : line.substr(0, line.find('#')) + " ") {
            if (c == ' ' || c == '\t' || c == '\r') {
                if (!word.empty()) out.push_back(std::stoll(word));
                word.clear();
            } else {
                word += c;
            }
        }
    }
    return out;
}

// The numbers again, one line each but for the line breaks of `like`.
std::string as_text(const std::vector<long long>& v, const std::string& like) {
    std::string out;
    std::size_t at = 0;
    for (const std::string& line : split(like, '\n')) {
        const std::size_t n = numbers(line).size();
        for (std::size_t i = 0; i < n && at < v.size(); ++i) out += std::to_string(v[at++]) + " ";
        if (n) out += "\r\n";
    }
    return out;
}

std::string edit_numbers(const char* leaf, const std::function<void(std::vector<long long>&)>& change) {
    const std::string text = stock(leaf);
    std::vector<long long> v = numbers(text);
    change(v);
    return as_text(v, text);
}

// A count line is left alone; `change` sees each later number with its place in its line.
std::string edit_rows(const char* leaf, bool count_line, const std::function<long long(std::size_t, long long)>& change) {
    std::string out;
    bool head = count_line;
    for (const std::string& line : split(stock(leaf), '\n')) {
        std::vector<long long> v = numbers(line);
        if (v.empty()) continue;
        if (!head)
            for (std::size_t i = 0; i < v.size(); ++i) v[i] = change(i, v[i]);
        head = false;
        for (const long long n : v) out += std::to_string(n) + " ";
        out += "\r\n";
    }
    return out;
}

// A table of tab columns: `change` gets the fields of each line that has at least `columns`.
std::string edit_fields(const char* leaf, std::size_t columns,
                        const std::function<void(std::vector<std::string>&)>& change) {
    std::vector<std::string> lines = split(stock(leaf), '\n');
    for (std::string& line : lines) {
        const bool cr = !line.empty() && line.back() == '\r';
        if (cr) line.pop_back();
        std::vector<std::string> f = split(line, '\t');
        // Lines of numbers alone count a group's businesses; crime's rows begin with an empty column.
        const bool row = std::any_of(line.begin(), line.end(),
                                     [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
        if (f.size() >= columns && row && !line.starts_with("#") && line.find("bref") == std::string::npos) {
            change(f);
            line = join(f, '\t');
        }
        if (cr) line += '\r';
    }
    return join(lines, '\n');
}

void bump(std::string& field, long long times, long long plus, long long most) {
    if (field.empty() || field.find_first_not_of("0123456789 ") != std::string::npos) return;
    field = std::to_string(std::min(most, std::stoll(field) * times + plus));
}

// The n-th field that holds something, the name being 0 (the illegal economics' lines have empty ones).
std::string& nth(std::vector<std::string>& f, std::size_t n) {
    for (std::string& s : f)
        if (!s.empty() && n-- == 0) return s;
    return f.back();
}

std::size_t economics_column(const char* name) {
    for (const std::string& line : split(stock("economics.txt"), '\n'))
        if (line.find("bref") != std::string::npos) {
            const std::vector<std::string> f = split(line, '\t');
            for (std::size_t i = 0; i < f.size(); ++i)
                if (f[i] == name) return i;
        }
    return 0;
}

// Names.dat with every forename and surname begun with another letter, packed as the original is.
std::string other_names() {
    const std::string raw = slurp(fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat");
    const goc::data::Bytes packed(raw.begin(), raw.end());
    goc::data::Bytes b = goc::data::decompress(packed);
    std::size_t at = 0;
    const auto count = [&] {
        std::uint32_t n = 0;
        for (int i = 0; i < 4; ++i) n |= static_cast<std::uint32_t>(b.at(at++)) << (8 * i);
        return n;
    };
    for (std::uint32_t g = 0, groups = count(); g < groups; ++g)
        for (int pool = 0; pool < 3; ++pool)
            for (std::uint32_t i = 0, n = count(); i < n; ++i, at += 32)
                if (b.at(at) != 0) b[at] = 'S';
    const goc::data::Bytes out = goc::data::recompress(b, packed);
    return {out.begin(), out.end()};
}

// The original's files as a mod: the tables as make_mod writes them, and the names file.
bool stock_mod(const ModsDir& mods, const std::string& name) {
    std::string why;
    if (!make_mod(mods.dir, name, GOC_GAME_ROOT, &why)) {
        std::printf("  %s\n", why.c_str());
        return false;
    }
    spit(mods.dir / name / "Data" / "Names" / "Names.dat",
         slurp(fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat"));
    return true;
}

goc::game::Session::CustomGamePtr with_files(std::vector<ModFile> files) {
    return std::make_shared<const CustomGame>(CustomGame{{}, std::move(files)});
}

bool start(CustomRig& rig, const std::string& pick, std::vector<ModFile> files = {}) {
    return rig.session
        ->start_pick(pick, 1, 1, "", files.empty() ? nullptr : with_files(std::move(files)))
        .started;
}

int police(const goc::core::World& w) {
    int n = 0;
    for (const auto& e : w.entities().all()) n += e.alive && (e.raw_tag == 17 || e.raw_tag == 18);
    return n;
}

int fbi(const goc::core::World& w) {
    return static_cast<int>(w.justice().fbi().pool.size());   // the agents the game has
}

}  // namespace

GOC_TEST(cg16_mod_folders_are_listed) {
    ModsDir mods("list");
    EXPECT(list_mods(mods.dir / "not there").empty());
    EXPECT(list_mods(mods.dir).empty());
    const std::string constants = stock("Constants.txt");
    if (constants.empty()) { std::puts("  (skipped: no install)"); return; }

    spit(mods.dir / "b second" / "CONSTANTS.TXT", constants);
    spit(mods.dir / "b second" / "data" / "crime.TXT", stock("crime.txt"));
    spit(mods.dir / "b second" / "ReadMe.txt", "what it does");
    spit(mods.dir / "b second" / "Export Ratio.txt", "1");
    spit(mods.dir / "b second" / "pictures" / "Constants.txt", "rubbish that nobody reads");
    spit(mods.dir / "A first" / "Data" / "Street.ver", "One\r\nTwo\r\n");
    spit(mods.dir / "empty" / "readme.txt", "nothing yet");
    spit(mods.dir / "twice" / "Constants.txt", constants);
    spit(mods.dir / "twice" / "Data" / "Constants.txt", constants);
    spit(mods.dir / "huge" / "Constants.txt", constants + std::string(300 * 1024, ' '));
    spit(mods.dir / "a file, not a mod.txt", "x");

    const std::vector<ModInfo> got = list_mods(mods.dir);
    EXPECT_EQ(got.size(), 5u);
    if (got.size() != 5) return;
    for (const ModInfo& m : got) {
        std::printf("  %-8s %zu files, %zu notes%s%s\n", m.name.c_str(), m.files.size(), m.notes.size(),
                    m.problem.empty() ? "" : ": ", m.problem.c_str());
        for (const std::string& n : m.notes) std::printf("    %s\n", n.c_str());
        for (const std::string& n : m.map_notes) std::printf("    on a map: %s\n", n.c_str());
    }
    EXPECT(got[0].name == "A first" && got[1].name == "b second" && got[2].name == "empty" &&
           got[3].name == "huge" && got[4].name == "twice");
    EXPECT(got[0].problem.empty());
    EXPECT(got[0].files == std::vector<std::string>{"Street.ver"});
    EXPECT(got[1].problem.empty());
    EXPECT((got[1].files == std::vector<std::string>{"Constants", "crime"}));
    const auto noted = [](const ModInfo& m, const char* part) {
        return std::any_of(m.notes.begin(), m.notes.end(),
                           [part](const std::string& n) { return n.find(part) != std::string::npos; });
    };
    EXPECT(!noted(got[1], "ReadMe.txt"));   // every mod may have one
    EXPECT(noted(got[1], "Export Ratio.txt: not used by the game"));
    EXPECT(noted(got[1], "pictures: a folder the game does not look into"));
    EXPECT(got[0].notes.empty());
    EXPECT(got[0].map_notes ==
           std::vector<std::string>{"Only a new city takes these, a ready-made map has its own: Street.ver."});
    EXPECT(got[2].problem == "The folder holds none of the game's files.");
    EXPECT(got[3].problem == "Constants.txt is larger than 256 KB.");
    EXPECT(got[4].problem == "Constants.txt and Data\\Constants.txt are the same file of the game: keep one of them.");

    // The files come under the game's names, in the game's order.
    const std::vector<ModFile> files = mods.load("b second");
    EXPECT(files.size() == 2 && files[0].name == "Constants.txt" && files[1].name == "crime.txt");
    EXPECT(files.size() == 2 && files[0].text == constants);
    std::string why;
    EXPECT(!load_mod(mods.dir, "twice", &why) && why == got[4].problem);
    for (const char* bad : {"", ".", "..", "b second/data", "..\\x", "C:\\Windows", "nul", "nobody"}) {
        why.clear();
        EXPECT(!load_mod(mods.dir, bad, &why));
        EXPECT(why.starts_with("There is no mod folder called"));
    }
}

GOC_TEST(cg16_mod_to_start_from) {
    ModsDir mods("make");
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    std::string why;
    const fs::path folder = mods.dir / "mods";   // not there yet
    EXPECT(make_mod(folder, "My mod", GOC_GAME_ROOT, &why));
    const std::vector<ModInfo> got = list_mods(folder);
    EXPECT(got.size() == 1 && got[0].problem.empty());
    if (got.size() == 1) {
        if (!got[0].problem.empty()) std::printf("  %s\n", got[0].problem.c_str());
        std::printf("  %zu files: ", got[0].files.size());
        for (const std::string& f : got[0].files) std::printf("%s; ", f.c_str());
        std::printf("\n");
        EXPECT_EQ(got[0].files.size(), goc::core::mod_file_kinds().size() - 1);   // all but Names
    }
    EXPECT(fs::exists(folder / "My mod" / "readme.txt"));
    // Never over what is there.
    spit(folder / "My mod" / "Constants.txt", "mine");
    EXPECT(!make_mod(folder, "My mod", GOC_GAME_ROOT, &why));
    EXPECT(why == "There is a folder or file called \"My mod\" already.");
    EXPECT(slurp(folder / "My mod" / "Constants.txt") == "mine");
    for (const char* bad : {"", "..", "a/b", "a\\b", "con", "x.", "what?"}) EXPECT(!make_mod(folder, bad, GOC_GAME_ROOT, &why));
    EXPECT(!make_mod(folder, "from nowhere", mods.dir / "no game here", &why));
    EXPECT(!fs::exists(folder / "from nowhere"));
    std::printf("  %s\n", why.c_str());
}

GOC_TEST(cg16_mod_broken_files_are_refused) {
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    const auto refused = [](const char* name, const std::string& text, const std::string& says) {
        goc::core::ModTables t;
        std::string why, file;
        const bool ok = goc::core::read_mod_tables({{name, text}}, t, &why, &file);
        const bool right = !ok && file == name && why.starts_with(name) && why.find(says) != std::string::npos;
        std::printf("  %s\n", ok ? (std::string(name) + " WAS TAKEN").c_str() : why.c_str());
        EXPECT(right);
    };
    const auto first_lines = [](const std::string& text, std::size_t n) {
        std::vector<std::string> lines = split(text, '\n');
        lines.resize(std::min(n, lines.size()));
        return join(lines, '\n');
    };
    const auto drop = [](std::vector<long long>& v, std::size_t n) { v.resize(v.size() - n); };

    refused("Constants.txt", edit_numbers("Constants.txt", [&](auto& v) { drop(v, 8); }),
            "has 130 numbers, the game needs 138");
    refused("Constants.txt", "2000 12 12 5 3 1 1 6000 4O0", "\"4O0\" is not a number");
    refused("Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[8] = 9000; }), "number 9 (police)");
    refused("Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[121] = 0; }), "it must be 1 to 1000");
    refused("Constants.txt", "", "has 0 numbers");
    refused("Constants.txt", std::string("2\0" "0\0", 4), "not a plain text file");
    refused("crime.txt", first_lines(stock("crime.txt"), 30), "orders, the game needs 61");
    refused("crime.txt", edit_fields("crime.txt", 11, [](auto& f) { f[2] = "many"; }), "manpower \"many\"");
    refused("economics.txt", first_lines(stock("economics.txt"), 60), "businesses, the game needs 171");
    const std::size_t lv = economics_column("LV Max"), type = economics_column("Type");
    refused("economics.txt", edit_fields("economics.txt", 40, [&](auto& f) { f[lv] = "900"; }), "LV Max is 900");
    refused("economics.txt", edit_fields("economics.txt", 40, [&](auto& f) { f[type] = "5"; }), "must stay");
    refused("economics.txt", "hello", "has no line of column names");
    refused("illegal economics.txt", first_lines(stock("illegal economics.txt"), 9), "the game needs 15");
    refused("Hit Table.txt", edit_numbers("Hit Table.txt", [&](auto& v) { drop(v, 5); }), "numbers, the game needs 82");
    refused("Damage Table.txt", edit_numbers("Damage Table.txt", [](auto& v) { v[3] = 40; }), "it must be 0 to 4");
    refused("CART.txt", edit_numbers("CART.txt", [&](auto& v) { drop(v, 1); }), "ends in the middle");
    refused("CART.txt", edit_numbers("CART.txt", [](auto& v) { v[0] = 4; }), "number of attack types");
    refused("Character Generation.txt", first_lines(stock("Character Generation.txt"), 6), "the game needs 415");
    refused("Hoods.txt", edit_numbers("Hoods.txt", [](auto& v) { v[1] = 7; }), "hood 1, number 1 is 7");
    refused("Business Suspicion.txt", first_lines(stock("Business Suspicion.txt"), 40), "rows of numbers");
    refused("Income Groups.txt", edit_rows("Income Groups.txt", false, [](auto, auto v) { return v; }) + "1 2 3\r\n",
            "rows of numbers, the game needs 16");
    refused("RunningCosts.txt", "7\r\n1 2 3\r\n", "must begin with the line \"8\"");
    refused("Empty Land Cost.txt", edit_rows("Empty Land Cost.txt", true, [](auto, auto) { return 99999; }),
            "it must be 0 to 32767");
    refused("Market Share.txt", "40\r\n1 100\r\n", "has 1 rows of numbers, the game needs 40");
    refused("Illegal Profit.txt", "27 5\r\n", "has 0 rows of numbers");
    refused("Land Value Reductions.txt", "1 2 3 4", "line 1 has 4 numbers, the game needs 5");
    refused("Street.ver", "\r\n\r\n", "needs 1 to 1000 street names");
    refused("Names.dat", "not a names file", "cannot be read");
    refused("Export Ratio.txt", "1", "is not one of the game's files");
    // A file the other half of which is fine stops the whole mod, and names itself.
    goc::core::ModTables t;
    std::string why, file;
    EXPECT(!goc::core::read_mod_tables({{"Constants.txt", stock("Constants.txt")}, {"crime.txt", "x"}}, t, &why, &file));
    EXPECT(file == "crime.txt");
}

GOC_TEST(cg16_mod_broken_file_starts_no_city) {
    CustomRig rig("mod_broken");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    EXPECT(start(rig, "new:" + std::to_string(kSeed)));
    const auto before = replay_state_hash(rig.world);
    for (const std::string& pick : {"new:" + std::to_string(kSeed + 1), std::string("Scene1")}) {
        const auto res = rig.session->start_pick(pick, 1, 1, "", with_files({{"Constants.txt", "1 2 3"}}));
        EXPECT(!res.started);
        EXPECT(!res.rebuilt);
        EXPECT(res.data_fail_file == "Constants.txt");
        EXPECT_EQ(replay_state_hash(rig.world), before);   // the live game is as it was
    }
    EXPECT(start(rig, "Scene1"));
}

GOC_TEST(cg16_mod_of_the_originals_files_is_the_normal_game) {
    CustomRig normal("mod_normal"), custom("mod_stock");
    if (!normal.ok || !custom.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("stock");
    if (!stock_mod(mods, "stock")) return;
    const std::vector<ModFile> files = mods.load("stock");
    EXPECT_EQ(files.size(), goc::core::mod_file_kinds().size());
    for (const std::string& pick : {"new:" + std::to_string(kSeed), std::string("Scene1")}) {
        EXPECT(start(normal, pick));
        EXPECT(start(custom, pick, files));
        EXPECT(custom.world.custom_game() != nullptr);
        EXPECT(goctest::differing_parts(custom.world, normal.world).empty());
        EXPECT_EQ(replay_state_hash(custom.world), replay_state_hash(normal.world));
        normal.weeks(3);
        custom.weeks(3);
        const std::string parts = goctest::differing_parts(custom.world, normal.world);
        std::printf("  %s after 3 weeks: %s\n", pick.c_str(), parts.empty() ? "the same" : parts.c_str());
        EXPECT_EQ(replay_state_hash(custom.world), replay_state_hash(normal.world));
    }
}

GOC_TEST(cg16_mod_xtx_and_txt_are_the_same) {
    ModsDir mods("xtx");
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    for (const auto& kind : goc::core::mod_file_kinds()) {
        const std::string leaf = kind.name;
        if (!leaf.ends_with(".txt")) continue;
        const fs::path xtx = fs::path(GOC_GAME_ROOT) / "Data" / (leaf.substr(0, leaf.size() - 4) + ".xtx");
        EXPECT(fs::exists(xtx));
        if (!fs::exists(xtx)) continue;
        spit(mods.dir / "packed" / "Data" / xtx.filename(), slurp(xtx));
        spit(mods.dir / "plain" / leaf, stock(leaf.c_str()));
    }
    const std::vector<ModFile> packed = mods.load("packed"), plain = mods.load("plain");
    EXPECT_EQ(packed.size(), plain.size());
    EXPECT(packed.size() > 10);
    for (std::size_t i = 0; i < packed.size() && i < plain.size(); ++i) {
        EXPECT(packed[i].name == plain[i].name);
        EXPECT(goc::core::mod_text_clean(packed[i].text) == plain[i].text);
    }
    // A packed file that was edited counts, and a .txt beside it wins.
    const std::string edited = edit_numbers("Constants.txt", [](auto& v) { v[8] = 75; });
    const auto packed_bytes = goc::data::xtx_decode(std::vector<std::uint8_t>(edited.begin(), edited.end()));
    spit(mods.dir / "one" / "constants.XTX", {packed_bytes.begin(), packed_bytes.end()});
    std::vector<ModFile> one = mods.load("one");
    EXPECT(one.size() == 1 && one[0].text == edited);   // the codec is its own inverse
    spit(mods.dir / "one" / "Constants.txt", stock("Constants.txt"));
    one = mods.load("one");
    EXPECT(one.size() == 1 && one[0].text == stock("Constants.txt"));
}

// What players did: fewer police and F.B.I.
GOC_TEST(cg16_mod_constants_police_and_fbi) {
    CustomRig rig("mod_police");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("police");
    spit(mods.dir / "quiet" / "Constants.txt", edit_numbers("Constants.txt", [](auto& v) {
             EXPECT_EQ(v[8], 400);
             EXPECT_EQ(v[9], 100);
             v[8] = 75;
             v[9] = 25;
         }));
    const std::string pick = "new:" + std::to_string(kSeed);
    EXPECT(start(rig, pick));
    const int police0 = police(rig.world), fbi0 = fbi(rig.world);
    EXPECT(start(rig, pick, mods.load("quiet")));
    const int police1 = police(rig.world), fbi1 = fbi(rig.world);
    rig.weeks(3);
    std::printf("  police %d -> %d, F.B.I. %d -> %d; with the mod after 3 weeks %d and %d\n", police0, police1,
                fbi0, fbi1, police(rig.world), fbi(rig.world));
    EXPECT_EQ(police0, 400);
    EXPECT_EQ(police1, 75);
    EXPECT(fbi1 < fbi0);
    EXPECT(police(rig.world) <= 75);
    // A setting of the custom game goes on top of the mod.
    goc::core::CustomRules r;
    r.set(goc::core::Rule::Police, 200);
    EXPECT(rig.city(kSeed, &r, mods.load("quiet")));
    EXPECT_EQ(police(rig.world), 200);
    EXPECT_EQ(fbi(rig.world), fbi1);
    // And the next game is the original's again.
    EXPECT(start(rig, pick));
    EXPECT_EQ(police(rig.world), police0);
    EXPECT_EQ(fbi(rig.world), fbi0);
}

namespace {

struct Edit {
    const char* file;
    std::string text;
};

// Each file alone, edited, against the original's game: a New City, then weeks until the two differ.
void each_changes_the_game(const char* tag, const std::vector<Edit>& edits) {
    CustomRig normal((std::string(tag) + "_normal").c_str()), custom(tag);
    if (!normal.ok || !custom.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods(tag);
    const std::string pick = "new:" + std::to_string(kSeed);
    for (const Edit& e : edits) {
        const fs::path dir = mods.dir / "one";
        std::error_code ec;
        fs::remove_all(dir, ec);
        spit(dir / e.file, e.text);
        const std::vector<ModFile> files = mods.load("one");
        EXPECT_EQ(files.size(), 1u);
        EXPECT(start(normal, pick));
        EXPECT(start(custom, pick, files));
        // Some tables are read when the city is made, others only as it is played.
        int week = 0;
        std::string parts = goctest::differing_parts(custom.world, normal.world);
        for (; parts.empty() && week < 12; ++week) {
            normal.weeks(1);
            custom.weeks(1);
            parts = goctest::differing_parts(custom.world, normal.world);
        }
        std::printf("  %-26s %s after %d weeks:%s\n", e.file, parts.empty() ? "NOTHING" : "differs", week,
                    parts.c_str());
        EXPECT(!parts.empty());
    }
}

auto add(long long n, long long most) {
    return [n, most](std::size_t, long long v) { return std::min(most, v + n); };
}

}  // namespace

namespace {

using goc::core::OrderKind;
using goc::core::World;

// A hood of `gang` who is not its boss (test_close_combat's way).
std::size_t find_hood(const World& w, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (w.designated_boss_index1(static_cast<std::size_t>(gang)) == i + 1) continue;
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (e.raw_tag == 31 || e.raw_tag == 29))
            return i;
    }
    return all.size();
}

goc::core::Entity& man(World& w, std::size_t i) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[i];
}

// The second man beside the first, on open ground near him.
void stage_adjacent(World& w, std::size_t att, std::size_t tgt) {
    auto& a = man(w, att);
    auto& t = man(w, tgt);
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = w.grid()->at(static_cast<std::uint32_t>(a.fine_col + c),
                                          static_cast<std::uint32_t>(a.fine_row + r));
            const auto* c1 = w.grid()->at(static_cast<std::uint32_t>(a.fine_col + c + 1),
                                          static_cast<std::uint32_t>(a.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                a.fine_col = static_cast<std::uint16_t>(a.fine_col + c);
                a.fine_row = static_cast<std::uint16_t>(a.fine_row + r);
                t.fine_col = static_cast<std::uint16_t>(a.fine_col + 1);
                t.fine_row = a.fine_row;
                a.sub_x = a.sub_y = t.sub_x = t.sub_y = 48;
                return;
            }
        }
}

// Scene1, two hoods of two gangs side by side in the street; `go` sets them on each other.
void staged(CustomRig& rig, const std::vector<ModFile>& files, int burn,
            const std::function<void(World&, std::size_t, std::size_t)>& go) {
    EXPECT(start(rig, "Scene1", files));
    World& w = rig.world;
    w.set_planning_enabled(false);
    if (w.planning()) w.begin_working_week();
    w.scheduler().set_speed_level(0);
    w.debug_burn_rng(burn);
    w.advance(w.scheduler().tick_seconds());
    const std::size_t a = find_hood(w, 0), t = find_hood(w, 1);
    stage_adjacent(w, a, t);
    go(w, a, t);
}

// Of three ordered killings with a gun, how many leave the man dead.
int killings(CustomRig& rig, const std::vector<ModFile>& files) {
    int dead = 0;
    for (int n = 0; n < 3; ++n) {
        std::size_t target = 0;
        staged(rig, files, n * 7, [&](World& w, std::size_t a, std::size_t t) {
            man(w, a).weapon = 1;
            goc::core::Order o;
            o.kind = OrderKind::KillPerson;
            o.target_index1 = static_cast<std::uint32_t>(t) + 1;
            o.target_id = w.entities().all()[t].id;
            w.orders().set_order(a, o);
            target = t;
        });
        for (int i = 0; i < 400 && rig.world.entities().all()[target].alive; ++i)
            rig.world.advance(rig.world.scheduler().tick_seconds());
        dead += !rig.world.entities().all()[target].alive;
        std::printf("  shot %d: %s\n", n, rig.world.entities().all()[target].alive ? "lives" : "dead");
        std::fflush(stdout);
    }
    return dead;
}

// How a fist fight went: the game's state after it, for three of them.
std::vector<std::uint64_t> brawls(CustomRig& rig, const std::vector<ModFile>& files) {
    std::vector<std::uint64_t> out;
    for (int n = 0; n < 3; ++n) {
        staged(rig, files, n * 7, [](World& w, std::size_t a, std::size_t t) {
            w.set_close_combat(true);
            man(w, a).skills_aux[1] = man(w, a).skills_aux[4] = 255;
            man(w, t).stealth = 0;
            w.debug_stage_fight(a, t, 0x8000u | (15u << 10));
        });
        for (int i = 0; i < 600 && !rig.world.orders().bouts().empty(); ++i)
            rig.world.advance(rig.world.scheduler().tick_seconds());
        out.push_back(replay_state_hash(rig.world));
    }
    return out;
}

}  // namespace

// The three tables only a fight reads: shooting by the Hit and Damage Tables, fists by CART.
GOC_TEST(cg16_mod_fight_tables) {
    CustomRig rig("mod_fight");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("fight");
    const auto each_number = [](std::size_t row, long long value) {
        return [row, value](std::vector<long long>& v) {
            for (std::size_t i = 2; i < v.size(); ++i)
                if ((i - 1) % row != 0) v[i] = value;
        };
    };
    spit(mods.dir / "stock" / "Hit Table.txt", stock("Hit Table.txt"));
    spit(mods.dir / "poor shots" / "Hit Table.txt", edit_numbers("Hit Table.txt", each_number(9, 1)));
    spit(mods.dir / "scratches" / "Damage Table.txt", edit_numbers("Damage Table.txt", each_number(57, 0)));
    spit(mods.dir / "other fists" / "CART.txt", edit_numbers("CART.txt", [](auto& v) {
             std::size_t at = 1;
             for (long long t = 0; t < v[0]; ++t) {
                 ++at;   // the attack's number
                 for (int s = 0; s < 4; ++s)
                     for (long long r = v[at++]; r > 0; --r, at += 5) v[at] = (v[at] + 5) % 13;
             }
         }));
    const int as_is = killings(rig, mods.load("stock"));
    const int poor = killings(rig, mods.load("poor shots"));
    const int scratches = killings(rig, mods.load("scratches"));
    std::printf("  of 3 ordered killings: %d as the original, %d with every Hit number 1, %d with no damage\n",
                as_is, poor, scratches);
    EXPECT(as_is >= 2);
    EXPECT(poor < as_is);
    EXPECT_EQ(scratches, 0);

    const auto plain = brawls(rig, {}), modded = brawls(rig, mods.load("other fists"));
    int differ = 0;
    for (std::size_t i = 0; i < plain.size(); ++i) differ += plain[i] != modded[i];
    std::printf("  of 3 fist fights: %d go otherwise with CART edited\n", differ);
    EXPECT(differ > 0);
    EXPECT(brawls(rig, {}) == plain);   // the fights themselves repeat
}

// The files a game is made from and then plays by. With cg16_mod_every_money_file, the fighting ones
// (cg16_mod_fight_tables) and Names.dat (cg16_mod_names_are_the_ones_shown), every file a mod may hold.
GOC_TEST(cg16_mod_every_rule_file_changes_the_game) {
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    each_changes_the_game("mod_rules", {
        {"Business Suspicion.txt", edit_rows("Business Suspicion.txt", false, [](auto, long long v) { return 2 - v; })},
        {"Character Generation.txt", edit_numbers("Character Generation.txt", [](auto& v) {
             for (std::size_t i = 1; i < v.size(); ++i) {
                 const std::size_t k = (i - 1) % 23;
                 if (k % 2 == 1) v[i] = std::min<long long>(255, v[i] + 40);
             }
         })},
        {"Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[8] = 75; })},
        {"crime.txt", edit_fields("crime.txt", 11, [](auto& f) { bump(f[1], 3, 0, 12000); })},
        {"Hoods.txt", edit_numbers("Hoods.txt", [](auto& v) {
             for (std::size_t i = 1; i < v.size(); ++i) {
                 const std::size_t k = (i - 1) % 21;
                 if (k >= 2 && k < 12) v[i] = 255 - v[i];
             }
         })},
    });
}

// The money files and the street names are what a New City is made from: each must reach the city's own
// copy, which the game plays by.
GOC_TEST(cg16_mod_every_money_file_changes_the_game) {
    CustomRig rig("mod_money");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("money");
    const std::size_t ip = economics_column("IP");
    const Edit edits[] = {
        {"economics.txt", edit_fields("economics.txt", 40, [&](auto& f) { bump(f[ip], 2, 1, 32767); })},
        {"Empty Land Cost.txt", edit_rows("Empty Land Cost.txt", true, add(25, 32767))},
        {"Illegal Profit.txt", edit_rows("Illegal Profit.txt", true, add(25, 32767))},
        {"Income Groups.txt", edit_rows("Income Groups.txt", true, add(25, 32767))},
        {"Land Value Reductions.txt", edit_rows("Land Value Reductions.txt", false, add(3, 255))},
        {"Market Share.txt", edit_rows("Market Share.txt", true, [](std::size_t i, long long v) { return i ? v / 2 : v; })},
        {"RunningCosts.txt", edit_rows("RunningCosts.txt", true, add(25, 32767))},
        {"Street.ver", "Alpha\r\nBeta\r\nGamma\r\n"},
        {"Street.hor", "Delta\r\nEpsilon\r\n"},
    };
    // The two lists, the three of cg16_mod_fight_tables, illegal economics (below) and Names.dat.
    EXPECT_EQ(goc::core::mod_file_kinds().size(), 5u + std::size(edits) + 3u + 1u + 1u);

    // What the city holds of each file, and its state as a whole.
    const auto held = [&](std::string_view file) -> std::string {
        const auto& st = rig.world.economy()->state();
        std::string out;
        const auto put = [&out](long long v) { out += std::to_string(v) + " "; };
        const auto rows = [&](const std::vector<std::vector<int>>& t) {
            for (const auto& r : t)
                for (const int v : r) put(v);
        };
        if (file == "economics.txt")
            for (const auto& r : st.records) put(r.inherent_profit);
        else if (file == "Empty Land Cost.txt") rows(st.empty_land_cost);
        else if (file == "Illegal Profit.txt") rows(st.illegal_profit);
        else if (file == "Income Groups.txt") rows(st.income_groups);
        else if (file == "Land Value Reductions.txt")
            for (const auto v : st.land_value_reductions) put(v);
        else if (file == "Market Share.txt")
            for (const int v : st.market_share) put(v);
        else if (file == "RunningCosts.txt") rows(st.running_costs);
        else   // the streets
            for (const std::string& n : file == "Street.ver" ? rig.world.grid()->street_names_vertical()
                                                            : rig.world.grid()->street_names_horizontal())
                out += n + " ";
        return out;
    };
    const std::string pick = "new:" + std::to_string(kSeed);
    for (const Edit& e : edits) {
        const fs::path dir = mods.dir / "one";
        std::error_code ec;
        fs::remove_all(dir, ec);
        spit(dir / e.file, e.text);
        const std::vector<ModFile> files = mods.load("one");
        EXPECT_EQ(files.size(), 1u);
        EXPECT(start(rig, pick));
        const std::string was = held(e.file);
        EXPECT(start(rig, pick, files));
        const bool differs = held(e.file) != was;
        std::printf("  %-26s %s\n", e.file, differs ? "differs in the new city" : "NOTHING");
        EXPECT(differs && !was.empty());
    }

    // And the money moves by them: the same weeks end with other cash.
    for (const Edit& e : edits) spit(mods.dir / "all" / e.file, e.text);
    const auto cash = [&] {
        std::vector<long long> out;
        for (const auto& g : rig.world.gangs()) out.push_back(g.cash);
        return out;
    };
    EXPECT(start(rig, pick));
    rig.weeks(2);
    const std::vector<long long> plain = cash();
    EXPECT(start(rig, pick, mods.load("all")));
    EXPECT(rig.world.economy()->state().money_stops_at_top);
    rig.weeks(2);
    const std::vector<long long> modded = cash();
    std::printf("  cash after 2 weeks:");
    for (std::size_t g = 0; g < plain.size() && g < modded.size(); ++g)
        std::printf("  %lld -> %lld", plain[g], modded[g]);
    std::printf("\n");
    EXPECT(plain != modded);
}

// The price of setting up a racket is in the city's economy from the start; a racket has to be set up before
// the state shows it, so the economy is read here.
GOC_TEST(cg16_mod_illegal_economics) {
    CustomRig rig("mod_illegal");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("illegal");
    spit(mods.dir / "dear" / "illegal economics.txt", edit_fields("illegal economics.txt", 22, [](auto& f) {
             bump(nth(f, 14), 2, 7, 1000000);
         }));
    const std::string pick = "new:" + std::to_string(kSeed);
    const auto prices = [&] {
        std::vector<long long> out;
        for (const auto& r : rig.world.economy()->state().illegal_records) out.push_back(r.setup_cost);
        return out;
    };
    EXPECT(start(rig, pick));
    const std::vector<long long> was = prices();
    EXPECT(start(rig, pick, mods.load("dear")));
    const std::vector<long long> is = prices();
    EXPECT_EQ(was.size(), 15u);
    EXPECT_EQ(is.size(), was.size());
    for (std::size_t i = 0; i < was.size() && i < is.size(); ++i) EXPECT_EQ(is[i], 2 * was[i] + 7);
    if (!was.empty() && !is.empty()) std::printf("  the first racket: %lld -> %lld\n", was[0], is[0]);
    // A save brings the prices back with the files.
    const fs::path file = goctest::temp_fixture("cg16_mod_illegal");
    EXPECT(goc::core::save_world_state(rig.world, rig.session->scene_name, file.string()));
    EXPECT(start(rig, pick));
    EXPECT(prices() == was);
    EXPECT(rig.session->start_save(file.string(), 1, 1, "").started);
    EXPECT(prices() == is);
    std::error_code ec;
    fs::remove(file, ec);
}

GOC_TEST(cg16_mod_names_are_the_ones_shown) {
    CustomRig rig("mod_names");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("names");
    spit(mods.dir / "new names" / "Data" / "Names" / "Names.dat", other_names());
    spit(mods.dir / "new names" / "economics.txt", edit_fields("economics.txt", 40, [](auto& f) {
             if (f[0] != "Empty Land" && f[0] != "Residential" && f[0] != "Warehouse" && f[0] != "Soup kitchen" &&
                 f[0] != "City Hall" && f[0] != "Tenement block")
                 f[0] = "Modded " + f[0].substr(0, 30);
         }));
    // As the app builds it: once, over the player's own tables.
    const goc::game::WorldQueries wq{rig.world, &*rig.assets.names_dat, &*rig.assets.econ};
    const std::string pick = "new:" + std::to_string(kSeed);
    const auto first_hood = [&]() -> std::string {
        for (const auto& e : rig.world.entities().all())
            if (e.raw_tag >= 26 && e.raw_tag <= 29) return wq.person_name(e);
        return {};
    };
    EXPECT(start(rig, pick));
    const std::string hood = first_hood(), business = (*wq.economics())[0].name;
    EXPECT(start(rig, pick, mods.load("new names")));
    const std::string hood_mod = first_hood(), business_mod = (*wq.economics())[0].name;
    std::printf("  %s -> %s; %s -> %s\n", hood.c_str(), hood_mod.c_str(), business.c_str(), business_mod.c_str());
    EXPECT(!hood.empty() && hood_mod != hood && hood_mod.starts_with("S"));
    EXPECT(business_mod == "Modded " + business);
    EXPECT(start(rig, pick));
    EXPECT(first_hood() == hood && (*wq.economics())[0].name == business);
    // A query that was given no tables still has none.
    const goc::game::WorldQueries bare{rig.world, nullptr, nullptr};
    EXPECT(bare.economics() == nullptr);

    // The custom game's amounts of a business go by the player's name for it, whatever the mod calls it.
    goc::core::CustomRules r;
    goc::core::ModTables t;
    EXPECT(goc::core::read_mod_tables(mods.load("new names"), t));
    goc::data::EconomyTables tables = *goc::data::EconomyTables::load_from_dir(std::string(GOC_GAME_ROOT) + "/Data");
    t.overlay(tables);
    EXPECT(tables.economics[0].name == business);
}

GOC_TEST(cg16_mod_save_brings_the_files_back) {
    CustomRig a("mod_save_from"), b("mod_save_to"), fresh("mod_save_after");
    if (!a.ok || !b.ok || !fresh.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("save");
    if (!stock_mod(mods, "mine")) return;
    spit(mods.dir / "mine" / "Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[8] = 75; }));
    spit(mods.dir / "mine" / "Income Groups.txt",
         edit_rows("Income Groups.txt", true, [](std::size_t, long long v) { return std::min(32767LL, v + 25); }));
    const std::vector<ModFile> files = mods.load("mine");
    const fs::path file = goctest::temp_fixture("cg16_mod_save");
    for (const std::string& pick : {std::string("Scene1"), "new:" + std::to_string(kSeed)}) {
        spit(mods.dir / "mine" / "Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[8] = 75; }));
        EXPECT(start(a, pick, files));
        a.weeks(1);
        EXPECT(goc::core::save_world_state(a.world, a.session->scene_name, file.string()));
        const auto hash = replay_state_hash(a.world);
        std::printf("  %s: save of %ju KB\n", pick.c_str(), fs::file_size(file) / 1024);
        // The folder changes, then goes: the save has its own copy.
        spit(mods.dir / "mine" / "Constants.txt", "broken");
        const auto back = b.session->start_save(file.string(), 1, 1, "");
        EXPECT(back.started);
        if (!back.started) { std::printf("  %s\n", back.load_fail_detail.c_str()); continue; }
        EXPECT(b.world.custom_game() && b.world.custom_game()->files == files);
        EXPECT_EQ(replay_state_hash(b.world), hash);
        a.weeks(1);
        b.weeks(1);
        EXPECT_EQ(replay_state_hash(b.world), replay_state_hash(a.world));
    }
    std::error_code ec;
    fs::remove_all(mods.dir, ec);
    EXPECT(b.session->start_save(file.string(), 1, 1, "").started);
    EXPECT(b.world.custom_game() && b.world.custom_game()->files == files);
    // The next game is a normal one with the player's own tables, after the load too.
    EXPECT(start(b, "Scene1"));
    EXPECT(b.world.custom_game() == nullptr);
    EXPECT(b.world.economics_table() == &*b.assets.econ);
    EXPECT(b.world.names() == &*b.assets.names_dat);
    // Against a new rig: the one that played the mod game (a load also carries the save's leader names on, so
    // `b` is not byte for byte a new start, with or without a mod).
    for (const std::string& pick : {std::string("Scene1"), "new:" + std::to_string(kSeed + 1)}) {
        EXPECT(start(a, pick));
        EXPECT(start(fresh, pick));
        EXPECT(a.world.custom_game() == nullptr);
        std::string parts = goctest::differing_parts(a.world, fresh.world);
        if (!parts.empty()) std::printf("  %s at the start:%s\n", pick.c_str(), parts.c_str());
        EXPECT(parts.empty());
        a.weeks(1);
        fresh.weeks(1);
        parts = goctest::differing_parts(a.world, fresh.world);
        if (!parts.empty()) std::printf("  %s after a week:%s\n", pick.c_str(), parts.c_str());
        EXPECT_EQ(replay_state_hash(a.world), replay_state_hash(fresh.world));
    }
    fs::remove(file, ec);
}

// A ready-made map's file holds its economy, its streets and its people: what the notes of such a mod say.
GOC_TEST(cg16_mod_on_a_ready_made_map) {
    CustomRig normal("mod_map_normal"), custom("mod_map");
    if (!normal.ok || !custom.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("map");
    const auto more = [](std::size_t, long long v) { return std::min(32767LL, v + 25); };
    for (const char* f : {"Income Groups.txt", "RunningCosts.txt", "Empty Land Cost.txt", "Illegal Profit.txt"})
        spit(mods.dir / "city only" / f, edit_rows(f, true, more));
    spit(mods.dir / "city only" / "Land Value Reductions.txt", edit_rows("Land Value Reductions.txt", false, more));
    spit(mods.dir / "city only" / "Market Share.txt",
         edit_rows("Market Share.txt", true, [](std::size_t i, long long v) { return i ? v / 2 : v; }));
    spit(mods.dir / "city only" / "Street.ver", "Alpha\r\n");
    const std::vector<ModFile> files = mods.load("city only");
    EXPECT_EQ(files.size(), 7u);
    EXPECT(start(normal, "Scene1"));
    EXPECT(start(custom, "Scene1", files));
    normal.weeks(3);
    custom.weeks(3);
    EXPECT(goctest::differing_parts(custom.world, normal.world).empty());
    EXPECT_EQ(replay_state_hash(custom.world), replay_state_hash(normal.world));

    spit(mods.dir / "police" / "Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[8] = 75; }));
    EXPECT(start(normal, "Scene1"));
    EXPECT(start(custom, "Scene1", mods.load("police")));
    std::printf("  police on Scene1: %d, with a limit of 75: %d\n", police(normal.world), police(custom.world));
    EXPECT_EQ(police(custom.world), police(normal.world));
}

// --mod <folder>, as main() hands it to the boot game.
GOC_TEST(cg16_mod_command_line) {
    CustomRig rig("mod_boot");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("boot");
    spit(mods.dir / "quiet" / "Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[8] = 75; }));
    rig.cfg.new_game = true;
    rig.cfg.new_game_seed = kSeed;
    rig.cfg.mod = (mods.dir / "quiet").string() + static_cast<char>(fs::path::preferred_separator);
    EXPECT(rig.session->boot());
    EXPECT(rig.world.custom_game() && rig.world.custom_game()->files.size() == 1);
    EXPECT_EQ(police(rig.world), 75);
    rig.cfg.new_game = false;
    rig.cfg.mod = (mods.dir / "quiet").string();
    EXPECT(rig.session->boot());   // --scene Scene1
    EXPECT(rig.world.custom_game() != nullptr);
    rig.cfg.mod = (mods.dir / "nobody").string();
    EXPECT(!rig.session->boot());
}

namespace {

// A tree of the packed format that gives every byte its own eight bits, so any contents can be packed.
void flat_tree(goc::data::Bytes& out, unsigned code, int depth) {
    if (depth == 8) {
        out.push_back(0);
        out.push_back(static_cast<std::uint8_t>(code));
        return;
    }
    out.push_back(2);
    out.push_back('L');
    flat_tree(out, code * 2, depth + 1);
    out.push_back('R');
    flat_tree(out, code * 2 + 1, depth + 1);
    out.push_back(0);
}

// A names file of 15 groups with `first` forenames in the first and one name everywhere else.
std::string names_of(std::uint32_t first, std::uint32_t nicks) {
    goc::data::Bytes b;
    const auto count = [&b](std::uint32_t n) {
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(n >> (8 * i)));
    };
    const auto cells = [&](std::uint32_t n) {
        count(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            b.push_back('A');
            b.insert(b.end(), 31, 0);
        }
    };
    count(15);
    for (int g = 0; g < 15; ++g) {
        cells(g ? 1 : first);
        cells(1);
        cells(1);
    }
    cells(nicks);
    goc::data::Bytes out;
    flat_tree(out, 0, 0);
    const goc::data::Bytes runs = goc::data::rle_encode(b);
    out.insert(out.end(), runs.begin(), runs.end());
    return {out.begin(), out.end()};
}

std::string why_refused(const char* name, const std::string& text) {
    goc::core::ModTables t;
    std::string why;
    return goc::core::read_mod_tables({{name, text}}, t, &why) ? std::string{} : why;
}

}  // namespace

// What the check passes must be what the game reads: the columns as its parsers count them.
GOC_TEST(cg16_mod_columns_are_read_as_the_game_reads_them) {
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    // A column of spaces is a column to the game's crime parser: every later number would move along.
    const std::string spaced =
        why_refused("crime.txt", edit_fields("crime.txt", 11, [](auto& f) { f.insert(f.begin() + 2, " "); }));
    std::printf("  %s\n", spaced.empty() ? "a column of spaces WAS TAKEN" : spaced.c_str());
    EXPECT(spaced.find("manpower") != std::string::npos);
    const std::string wordy =
        why_refused("crime.txt", edit_fields("crime.txt", 11, [](auto& f) { f[10] = std::string(2000, 'x'); }));
    std::printf("  %s\n", wordy.empty() ? "a text of 2000 letters WAS TAKEN" : wordy.c_str());
    EXPECT(wordy.find("longer than 64 letters") != std::string::npos);
    // Of two columns with one name the game's economics parser reads the last, so the first says nothing.
    std::string twice = stock("economics.txt");
    std::vector<std::string> lines = split(twice, '\n');
    for (std::string& line : lines) {
        const bool cr = !line.empty() && line.back() == '\r';
        if (cr) line.pop_back();
        if (line.find("bref") != std::string::npos) line += "\tLV Max";
        else if (!line.empty() && line[0] != '#') line += "\t900";
        if (cr) line += '\r';
    }
    const std::string two = why_refused("economics.txt", join(lines, '\n'));
    std::printf("  %s\n", two.empty() ? "a column twice WAS TAKEN" : two.c_str());
    EXPECT(two.find("has two columns \"LV Max\"") != std::string::npos);
    // A case's weight times a bribe of a million does not fit the game's 32 bits.
    const std::string dear = why_refused("Constants.txt", edit_numbers("Constants.txt", [](auto& v) { v[111] = 1000000; }));
    std::printf("  %s\n", dear.empty() ? "a bribe of a million WAS TAKEN" : dear.c_str());
    EXPECT(dear.find("it must be 0 to 100000") != std::string::npos);
    // The reason is one line whatever the file holds.
    const std::string odd = why_refused("Constants.txt", "1 2 a\x01\x0c b");
    EXPECT(!odd.empty() && std::none_of(odd.begin(), odd.end(), [](char c) { return static_cast<unsigned char>(c) < 32; }));
}

// The game keeps a mark for every pair of names: a list of thousands would take all the memory.
GOC_TEST(cg16_mod_name_lists_have_a_limit) {
    EXPECT(why_refused("Names.dat", names_of(256, 256)).empty());
    const std::string many = why_refused("Names.dat", names_of(257, 1));
    std::printf("  %s\n", many.empty() ? "257 forenames WERE TAKEN" : many.c_str());
    EXPECT(many.find("more than 256 names") != std::string::npos);
    EXPECT(why_refused("Names.dat", names_of(1, 257)).find("more than 256 nicknames") != std::string::npos);
}

// A folder that cannot be opened by its name says so in the list, not only when it is picked.
GOC_TEST(cg16_mod_folder_with_a_long_name_says_why) {
    ModsDir mods("long");
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    const std::string name = "a mod " + std::string(60, 'm');
    spit(mods.dir / name / "Constants.txt", stock("Constants.txt"));
    spit(mods.dir / "Fewer police, v2.1 (caf\xE9)" / "Constants.txt", stock("Constants.txt"));
    spit(mods.dir / L"\u4E2D\u6587" / "Constants.txt", stock("Constants.txt"));   // no such letters in a western Windows
    const std::vector<ModInfo> got = list_mods(mods.dir);
    EXPECT_EQ(got.size(), 3u);
    for (const ModInfo& m : got) {
        std::printf("  %zu letters: %s\n", m.name.size(), m.problem.empty() ? "can be used" : m.problem.c_str());
        const bool loads = load_mod(mods.dir, m.name).has_value();
        EXPECT_EQ(loads, m.problem.empty());
        EXPECT_EQ(loads, m.name != name && m.name != "??");
    }
}

// Ten times the market share makes ten times the running costs, past what 16 bits hold.
GOC_TEST(cg16_mod_market_share_stops_the_money) {
    CustomRig rig("mod_share");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("share");
    spit(mods.dir / "dear" / "Market Share.txt",
         edit_rows("Market Share.txt", true, [](std::size_t i, long long v) { return i ? 1000 : v; }));
    spit(mods.dir / "same" / "Market Share.txt", stock("Market Share.txt"));
    const std::string pick = "new:" + std::to_string(kSeed);
    EXPECT(start(rig, pick, mods.load("same")));
    EXPECT(!rig.world.economy()->state().money_stops_at_top);
    EXPECT(start(rig, pick, mods.load("dear")));
    EXPECT(rig.world.economy()->state().money_stops_at_top);
}

// Nothing outside the mod's folder is read: a linked folder is left alone, and so is a folder with a file's name.
GOC_TEST(cg16_mod_links_are_not_followed) {
    ModsDir mods("links");
    if (stock("Constants.txt").empty()) { std::puts("  (skipped: no install)"); return; }
    spit(mods.dir / "elsewhere" / "Constants.txt", stock("Constants.txt"));
    spit(mods.dir / "mine" / "Hit Table.txt", stock("Hit Table.txt"));
    fs::create_directories(mods.dir / "mine" / "crime.txt");
    const fs::path link = mods.dir / "mine" / "Data";
    // A junction needs no rights, unlike a symbolic link.
    const std::string make = "mklink /J \"" + link.string() + "\" \"" + (mods.dir / "elsewhere").string() + "\" >nul";
    if (std::system(make.c_str()) != 0) { goctest::skip("  (skipped: no junction here)"); return; }
    EXPECT(fs::exists(link / "Constants.txt"));
    const std::vector<ModInfo> got = list_mods(mods.dir);
    EXPECT_EQ(got.size(), 2u);
    for (const ModInfo& m : got) {
        if (m.name != "mine") continue;
        for (const std::string& n : m.notes) std::printf("  %s\n", n.c_str());
        EXPECT(m.problem.empty());
        EXPECT(m.files == std::vector<std::string>{"Hit Table"});
        EXPECT_EQ(m.notes.size(), 2u);
        EXPECT(m.notes.size() == 2 && m.notes[0] == "Data: a link, which is not followed" &&
               m.notes[1] == "crime.txt: a folder the game does not look into");
    }
    EXPECT_EQ(mods.load("mine").size(), 1u);
    std::error_code ec;
    fs::remove(link, ec);
}

// B31: a mod that only changes the number of customers changes the money too, so the week's sums may pass 16 bits.
GOC_TEST(b31_a_mods_customers_are_money) {
    CustomRig rig("b31");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("b31");
    for (const char* column : {"CC", "CC Min", "CC Max", "bref"}) {
        const std::size_t c = economics_column(column);
        const fs::path name = std::string("more ") + column;
        spit(mods.dir / name / "economics.txt", edit_fields("economics.txt", 40, [&](auto& f) { f[c] = std::to_string(std::atoi(f[c].c_str()) + 1); }));
        EXPECT(start(rig, "new:" + std::to_string(kSeed), mods.load(name.string())));
        std::printf("  %s: %d\n", column, rig.world.economy()->state().money_stops_at_top);
        EXPECT(rig.world.economy()->state().money_stops_at_top);
    }
}

// B30: a mod's street names are drawn from its own list, however short, and so are nearly all of the city's.
GOC_TEST(b30_the_streets_have_the_mods_names) {
    CustomRig rig("b30");
    if (!rig.ok) { std::puts("  (skipped: no install)"); return; }
    ModsDir mods("b30");
    std::string ver, hor;
    for (int i = 0; i < 20; ++i) {
        ver += "Modver" + std::string(1, static_cast<char>('a' + i)) + "\r\n";
        hor += "Modhor" + std::string(1, static_cast<char>('a' + i)) + "\r\n";
    }
    spit(mods.dir / "streets" / "Street.ver", ver);
    spit(mods.dir / "streets" / "Street.hor", hor);
    EXPECT(start(rig, "new:" + std::to_string(kSeed), mods.load("streets")));
    const auto share = [](const std::vector<std::string>& names, const char* mine) {
        std::size_t named = 0, own = 0;
        std::set<std::string> kinds;
        for (const std::string& n : names) {
            if (n.empty()) continue;
            ++named;
            const std::size_t at = n.find(mine);
            if (at == std::string::npos) continue;
            ++own;
            kinds.insert(n);
        }
        std::printf("  %zu streets with a name, %zu of the mod's, %zu different\n", named, own, kinds.size());
        return std::pair{own * 10 >= named * 5, kinds.size()};
    };
    const auto v = share(rig.world.grid()->street_names_vertical(), "Modver"), h = share(rig.world.grid()->street_names_horizontal(), "Modhor");
    EXPECT(v.first && v.second >= 10);
    EXPECT(h.first && h.second >= 10);
}
