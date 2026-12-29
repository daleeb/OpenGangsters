// (2026-12-01, tester report on OpenGangsters 1.1: a modded install
// with plain Data\*.txt tables and no .xtx showed "LOAD FAILED - NEW CITY"):
//  - data::read_data_file ports retail's data open 0x701470 (name as given
//    first; a ".txt" name falls back to the decoded ".xtx"; any other name
//    falls back to the plain ".txt"), names matched without regard to case;
//  - the table loaders say which file failed and why;
//  - log.txt (game/run_log.h): its path, its guards, its cap, the banner.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "core/sim/world.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/data_file.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/table_copies.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/mp/compat.h"
#include "game/run_log.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::DataFile;
using goc::data::DataLoadError;
using goc::data::read_data_file;

namespace {

// A fresh, empty fixture folder per test.
fs::path fresh_dir(const std::string& tag) {
    // 0x701470's in-place rename of the name literal persists for the process, so
    // each case starts from the literals' first spelling (the test-only hook).
    goc::data::reset_retail_names();
    const fs::path d = goctest::temp_fixture_dir("goc_dl1_" + tag);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d / "Data", ec);
    return d;
}

void put(const fs::path& p, const std::string& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string encoded(const std::string& plain) {
    const std::vector<std::uint8_t> v(plain.begin(), plain.end());
    const std::vector<std::uint8_t> e = goc::data::xtx_encode(v);
    return std::string(e.begin(), e.end());
}

std::string read_all(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool contains(const std::string& s, const std::string& what) {
    return s.find(what) != std::string::npos;
}

// A stock table's plain text (the install's .xtx, decoded), or "" without one.
std::string stock_plain(const char* xtx_name) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Data" / xtx_name;
    std::error_code ec;
    if (!fs::exists(p, ec)) return {};
    const std::string raw = read_all(p);
    const std::vector<std::uint8_t> v(raw.begin(), raw.end());
    const std::vector<std::uint8_t> d = goc::data::xtx_decode(v);
    return std::string(d.begin(), d.end());
}

// The eight economy tables 0x5330C0 opens: {retail's .txt name, the install's .xtx}.
struct EconName {
    const char* txt;
    const char* xtx;
};
constexpr EconName kEconTables[] = {
    {"economics.txt", "Economics.xtx"},
    {"RunningCosts.txt", "RunningCosts.xtx"},
    {"Income Groups.txt", "Income Groups.xtx"},
    {"Empty Land Cost.txt", "Empty Land Cost.xtx"},
    {"Market Share.txt", "Market Share.xtx"},
    {"Land Value Reductions.txt", "Land Value Reductions.xtx"},
    {"illegal economics.txt", "Illegal Economics.xtx"},
    {"illegal profit.txt", "Illegal Profit.xtx"},
};

// B143: every table of the Data folder the simulation reads.
constexpr EconName kTables[] = {
    {"economics.txt", "Economics.xtx"},
    {"RunningCosts.txt", "RunningCosts.xtx"},
    {"Income Groups.txt", "Income Groups.xtx"},
    {"Empty Land Cost.txt", "Empty Land Cost.xtx"},
    {"Market Share.txt", "Market Share.xtx"},
    {"Land Value Reductions.txt", "Land Value Reductions.xtx"},
    {"illegal economics.txt", "Illegal Economics.xtx"},
    {"Illegal Profit.txt", "Illegal Profit.xtx"},
    {"Business Suspicion.txt", "Business Suspicion.xtx"},
    {"CART.txt", "Cart.xtx"},
    {"Character Generation.txt", "Character Generation.xtx"},
    {"Constants.txt", "Constants.xtx"},
    {"crime.txt", "Crime.xtx"},
    {"Damage Table.txt", "Damage Table.xtx"},
    {"Hit Table.txt", "Hit Table.xtx"},
    {"Hoods.txt", "Hoods.xtx"},
};

bool have_install() {
    std::error_code ec;
    return fs::exists(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", ec);
}

// A modded Data folder: every economy table as a plain .txt (the stock text,
// decoded), no .xtx at all; plus the street name pools the generator reads.
bool make_modded_data(const fs::path& root) {
    for (const EconName& n : kEconTables) {
        const std::string t = stock_plain(n.xtx);
        if (t.empty()) return false;
        put(root / "Data" / n.txt, t);
    }
    std::error_code ec;
    for (const char* s : {"Street.ver", "Street.hor"})
        fs::copy_file(fs::path(GOC_GAME_ROOT) / "Data" / s, root / "Data" / s,
                      fs::copy_options::overwrite_existing, ec);
    return !ec;
}

}  // namespace

// ---- 0x701470 port ----------------------------------------------------------

// Step 1: the name as given opens, so a plain modded .txt wins over the .xtx.
GOC_TEST(dl1_plain_txt_wins_over_xtx) {
    const fs::path root = fresh_dir("txtwins");
    put(root / "Data" / "Foo.txt", "PLAIN 1 2 3\n");
    put(root / "Data" / "Foo.xtx", encoded("CODED 4 5 6\n"));
    const DataFile f = read_data_file(root, "Data\\Foo.txt");
    EXPECT(f.ok());
    EXPECT(f.text == "PLAIN 1 2 3\n");
    EXPECT(!f.decoded);
    EXPECT_EQ(f.attempts.size(), static_cast<std::size_t>(1));
    EXPECT(f.opened == "Data\\Foo.txt");
    EXPECT(f.why().empty());
}

// Step 2: no .txt -> the ".xtx" spelling, decoded (dword XOR + NOT tail).
GOC_TEST(dl1_xtx_used_when_txt_missing) {
    const fs::path root = fresh_dir("xtxfallback");
    const std::string plain = "Seven bytes tail: 0123456789\n";   // 29 bytes: a 1-byte tail
    put(root / "Data" / "Foo.xtx", encoded(plain));
    const DataFile f = read_data_file(root, "Data\\Foo.txt");
    EXPECT(f.ok());
    EXPECT(f.text == plain);
    EXPECT(f.decoded);
    EXPECT_EQ(f.attempts.size(), static_cast<std::size_t>(2));
    if (f.attempts.size() == 2) {
        EXPECT(f.attempts[0].name == "Data\\Foo.txt");
        EXPECT(f.attempts[0].result == DataFile::Status::Missing);
        EXPECT(f.attempts[1].name == "Data\\Foo.xtx");
        EXPECT(f.attempts[1].result == DataFile::Status::Ok);
    }
}

// Step 1 + 3: an ".xtx" request reads the .xtx (decoded) when it is there, and
// falls back to the plain ".txt" when it is not; any other extension also
// falls back to the plain ".txt".
GOC_TEST(dl1_xtx_request_falls_back_to_plain_txt) {
    const fs::path root = fresh_dir("xtxreq");
    put(root / "Data" / "Bar.txt", "PLAIN\n");
    DataFile f = read_data_file(root, "Data\\Bar.xtx");
    EXPECT(f.ok());
    EXPECT(f.text == "PLAIN\n");
    EXPECT(!f.decoded);
    EXPECT(f.opened == "Data\\Bar.txt");

    put(root / "Data" / "Bar.xtx", encoded("CODED\n"));
    f = read_data_file(root, "Data\\Bar.xtx");
    EXPECT(f.ok());
    EXPECT(f.text == "CODED\n");   // the name as given wins
    EXPECT(f.decoded);

    f = read_data_file(root, "Data\\Bar.dat");
    EXPECT(f.ok());
    EXPECT(f.text == "PLAIN\n");
    EXPECT(!f.decoded);

    // A name of 4 chars or fewer gets no second try (@0x7015F9).
    put(root / "abc.txt", "X");
    f = read_data_file(root, ".dat");
    EXPECT(!f.ok());
    EXPECT_EQ(f.attempts.size(), static_cast<std::size_t>(1));
}

// Names match without regard to case, component by component (Windows' rule;
// on Linux this is what lets "Data\\economics.txt" find "Data/Economics.xtx").
GOC_TEST(dl1_names_match_without_case) {
    const fs::path root = fresh_dir("nocase");
    put(root / "Data" / "Economics.xtx", encoded("E\n"));
    put(root / "Tutorials" / "TUTORIAL1.TXT", "T\n");
    DataFile f = read_data_file(root, "data\\economics.txt");
    EXPECT(f.ok());
    EXPECT(f.text == "E\n");
    f = read_data_file(root, "Tutorials/Tutorial1.txt");
    EXPECT(f.ok());
    EXPECT(f.text == "T\n");
    EXPECT(!goc::data::resolve_nocase(root, "DATA/ECONOMICS.XTX").empty());
    EXPECT(goc::data::resolve_nocase(root, "Data/Nope.txt").empty());
}

// The full-path form the path loaders use (CartTable::load ...): same rule.
GOC_TEST(dl1_path_loaders_follow_the_rule) {
    const fs::path root = fresh_dir("pathload");
    put(root / "Data" / "Thing.txt", "plain");
    put(root / "Data" / "Thing.xtx", encoded("coded"));
    DataFile f = read_data_file(root / "Data" / "Thing.txt");
    EXPECT(f.ok() && f.text == "plain");
    f = read_data_file(root / "Data" / "Thing.xtx");
    EXPECT(f.ok() && f.text == "coded");
    if (const std::string cart = stock_plain("Cart.xtx"); !cart.empty()) {
        put(root / "Data" / "CART.txt", cart);   // plain, no Cart.xtx beside it
        EXPECT(goc::data::CartTable::load((root / "Data" / "CART.txt").string()).has_value());
        EXPECT(goc::data::CartTable::load((root / "Data" / "Cart.xtx").string()).has_value());
    }
}

// ---- why a table failed -----------------------------------------------------

GOC_TEST(dl1_missing_table_names_the_file) {
    const fs::path root = fresh_dir("missing");
    const DataFile f = read_data_file(root / "Data", "economics.txt", "Data");
    EXPECT(!f.ok());
    EXPECT(f.status == DataFile::Status::Missing);
    EXPECT(contains(f.why(), "Data\\economics.txt could not be read"));
    EXPECT(contains(f.why(), "Data\\economics.txt not found"));
    EXPECT(contains(f.why(), "Data\\economics.xtx not found"));

    DataLoadError err;
    const auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
    EXPECT(!t.has_value());
    EXPECT(err.file == "Data\\economics.txt");
    // Every legal table is tried (retail's `v &= loader(..)`), each named.
    EXPECT_EQ(err.details.size(), static_cast<std::size_t>(6));
    EXPECT(contains(err.retail_text, "can't access the economic model"));
}

GOC_TEST(dl1_malformed_table_names_the_line) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    const fs::path root = fresh_dir("malformed");
    EXPECT(make_modded_data(root));
    // RunningCosts wants rows of 8 numbers: give it only 7-number rows.
    put(root / "Data" / "RunningCosts.txt", "# running costs\n16\n1\t2\t3\t4\t5\t6\t7\n");
    DataLoadError err;
    auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
    EXPECT(!t.has_value());
    EXPECT(err.file == "Data\\RunningCosts.txt");
    EXPECT_EQ(err.details.size(), static_cast<std::size_t>(1));
    if (!err.details.empty()) {
        EXPECT(contains(err.details[0], "Data\\RunningCosts.txt (plain) did not parse"));
        EXPECT(contains(err.details[0], "line 3 has 7 numbers, expected 8"));
    }
    // An economics table that stops being one after the totals (0x46E7D0 reads a count and a group next).
    put(root / "Data" / "RunningCosts.txt", stock_plain("RunningCosts.xtx"));
    put(root / "Data" / "economics.txt", "171\t8\nBar\t1\t2\n");
    err = {};
    t = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
    EXPECT(!t.has_value());
    EXPECT(err.file == "Data\\economics.txt");
    if (!err.details.empty())
        EXPECT(contains(err.details[0], "no count and number of a group after 0 businesses"));
    // A short illegal-economics row: the illegal table's own retail text.
    put(root / "Data" / "economics.txt", stock_plain("Economics.xtx"));
    put(root / "Data" / "illegal economics.txt", "15\nBooze\t1\t2\t3\n");
    err = {};
    t = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
    EXPECT(!t.has_value());
    EXPECT(err.file == "Data\\illegal economics.txt");
    if (!err.details.empty())
        EXPECT(contains(err.details[0], "line 2 (\"Booze\") has 3 numbers before the names, "
                                        "expected 21"));
    EXPECT(contains(err.retail_text, "can't access the illegal economics"));
}

// The modded install: plain .txt tables only, every one loads (and the stock
// .xtx install loads exactly the same tables).
GOC_TEST(dl1_modded_plain_tables_load) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    const fs::path root = fresh_dir("moddedload");
    EXPECT(make_modded_data(root));
    DataLoadError err;
    const auto mod = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
    EXPECT(mod.has_value());
    EXPECT(err.empty());
    const auto stock =
        goc::data::EconomyTables::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(stock.has_value());
    if (mod && stock) {
        EXPECT_EQ(mod->economics.rows().size(), stock->economics.rows().size());
        EXPECT_EQ(mod->income_groups.rows(), stock->income_groups.rows());
        EXPECT_EQ(mod->illegal_profit.at(1, 4), stock->illegal_profit.at(1, 4));
    }
    // Constants: a plain Constants.txt wins over Constants.xtx, no sniffing.
    put(root / "Data" / "Constants.txt", "7 8 9\n");
    put(root / "Data" / "Constants.xtx", encoded("1 2 3\n"));
    auto c = goc::data::GameConstants::load_from_dir((root / "Data").string());
    EXPECT(c.has_value() && c->at(0) == 7);
    fs::remove(root / "Data" / "Constants.txt");
    c = goc::data::GameConstants::load_from_dir((root / "Data").string());
    EXPECT(c.has_value() && c->at(0) == 1);
    // ... and an .xtx is always decoded, whatever its bytes look like.
    put(root / "Data" / "Constants.xtx", "4 5 6\n");
    c = goc::data::GameConstants::load_from_dir((root / "Data").string());
    EXPECT(!c.has_value() || c->at(0) != 4);
}

// A New City starts from a modded Data folder with only plain .txt tables; a
// missing one stops it and names the table.
GOC_TEST(dl1_modded_plain_economics_starts_a_new_city) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::platform::Vfs stock_vfs{GOC_GAME_ROOT};
    auto assets = std::make_unique<goc::game::AppAssets>();
    if (!assets->load(stock_vfs)) {
        std::printf("  [skip] assets\n");
        return;
    }
    const fs::path root = fresh_dir("newcity");
    EXPECT(make_modded_data(root));
    // A modded table: the text changed (a comment line added), still valid.
    put(root / "Data" / "economics.txt",
        "# modded by a player\n" + stock_plain("Economics.xtx"));
    goc::platform::Vfs mod_vfs{root};
    goc::game::AppConfig cfg;
    cfg.game_root = root.string();
    const fs::path ini = fs::path(goctest::temp_fixture_dir("goc_dl1_rig").string() + ".ini");
    std::error_code ec;
    fs::remove(ini, ec);
    goc::game::Settings settings(ini);
    goc::core::World world;
    goc::game::SimCommands cmd(world);
    goc::game::AppContext ctx{cfg, mod_vfs, *assets, settings, world, world, cmd};
    goc::game::Session session(ctx);
    goc::game::Session::StartResult r = session.start_pick("new:4242", 1, 1, "L. T");
    EXPECT(r.started);
    EXPECT(r.data_fail_file.empty());

    fs::remove(root / "Data" / "illegal profit.txt", ec);
    r = session.start_pick("new:4243", 1, 1, "L. T");
    EXPECT(!r.started);
    EXPECT(r.data_fail_file == "Data\\illegal profit.txt");
}

// ---- log.txt ----------------------------------------------------------------

GOC_TEST(dl1_log_guards_mirror_the_update_check) {
    using goc::game::AppConfig;
    EXPECT(goc::game::run_log_allowed(AppConfig{}));
    auto off = [](void (*set)(AppConfig&)) {
        AppConfig c;
        set(c);
        return !goc::game::run_log_allowed(c);
    };
    EXPECT(off([](AppConfig& c) { c.dump_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_menu_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_portraits_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_clipboard_png = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.dump_help_topic = 3; }));
    EXPECT(off([](AppConfig& c) { c.dump_citygen = "x.png"; }));
    EXPECT(off([](AppConfig& c) { c.qa_script = "x.qa"; }));
    EXPECT(off([](AppConfig& c) { c.autoplay = true; }));
    EXPECT(off([](AppConfig& c) { c.new_game = true; }));
    EXPECT(off([](AppConfig& c) { c.fixed_dt = 1.0 / 60.0; }));
    EXPECT(off([](AppConfig& c) { c.max_frames = 10; }));
    EXPECT(off([](AppConfig& c) { c.shot_after = 10; }));
    EXPECT(off([](AppConfig& c) { c.second_instance = true; }));
    // The suite itself never starts it.
    EXPECT(!goc::game::run_log_active());
}

GOC_TEST(dl1_log_path_rotation_and_cap) {
    const fs::path dir = fresh_dir("log");
    EXPECT(goc::game::run_log_path(dir) == dir / "log.txt");
    // No log yet: nothing to rotate.
    EXPECT(goc::game::rotate_run_log(dir));
    put(dir / "log.txt", "first run\n");
    put(dir / "log.old.txt", "older run\n");
    EXPECT(goc::game::rotate_run_log(dir));
    EXPECT(read_all(dir / "log.old.txt") == "first run\n");
    std::error_code ec;
    EXPECT(!fs::exists(dir / "log.txt", ec));

    {
        goc::game::RunLogFile f;
        EXPECT(f.open(dir / "log.txt", 64, "[log] head"));
        f.write("0123456789\n", 11);
        EXPECT(!f.capped());
        for (int i = 0; i < 10; ++i) f.write("0123456789\n", 11);
        EXPECT(f.capped());
        EXPECT_EQ(f.written(), static_cast<std::size_t>(64));
        f.write("more\n", 5);   // dropped
    }
    const std::string text = read_all(dir / "log.txt");
    EXPECT(text.rfind("[log] head", 0) == 0);
    EXPECT(contains(text, "stopped at its size cap (64 bytes)"));
    EXPECT(!contains(text, "more"));
}

GOC_TEST(dl1_failure_banner_fits_the_plate) {
    const std::string b = goc::game::data_fail_banner("Data\\economics.txt", true);
    EXPECT(b == "LOAD FAILED - DATA\\ECONOMICS.TXT\n"
                "COULD NOT BE READ - SEE LOG.TXT IN THE SAVES FOLDER");
    EXPECT(goc::game::data_fail_banner("Data\\economics.txt", false) ==
           "LOAD FAILED - DATA\\ECONOMICS.TXT COULD NOT BE READ");
    EXPECT(goc::game::data_fail_banner("Data", true).rfind("LOAD FAILED - DATA FOLDER\n", 0) == 0);
    // Every line of every economy table's banner fits the 52-char plate.
    for (const EconName& n : kEconTables) {
        const std::string s = goc::game::data_fail_banner(std::string("Data\\") + n.txt, true);
        const std::size_t nl = s.find('\n');
        EXPECT(nl != std::string::npos && nl <= 52);
        EXPECT(nl != std::string::npos && s.size() - nl - 1 <= 52);
    }
}

// B139: 0x46E7D0 / 0x46DA80, 0x46EA10-0x46EDF0, 0x4FB6A0 and 0x4FB740 read one field after the other. Another edition's
// comments, column names, tabs and names in any alphabet change nothing.
GOC_TEST(b139_the_tables_of_any_edition_are_read) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    const auto lines_of = [](const std::string& text) {
        std::vector<std::string> v;
        std::size_t i = 0;
        while (i < text.size()) {
            const std::size_t e = std::min(text.find('\n', i), text.size());
            v.push_back(text.substr(i, e - i));
            i = e + 1;
        }
        return v;
    };
    const auto numbers = [](const goc::data::EconomyTables& t) {   // everything but the names
        std::vector<int> v;
        for (const auto& r : t.economics.rows())
            v.insert(v.end(), {r.profit_group, r.city_capacity, r.cc_min, r.cc_max, r.number_present, r.rc_group, r.lv_min,
                               r.lv_max, r.setup_time, r.float_max, r.protection, r.content, r.populace, r.produce, r.type,
                               r.size, r.clothes, r.inherent_costs, r.stock_value, r.inherent_profit, r.bref, r.setup_cost,
                               r.union_flag, r.min_police_guard, r.max_police_guard, r.min_police_patrol,
                               r.max_police_patrol, r.fbi_guard, r.capacity, r.liquor, r.stolen, r.cfeit, r.supplier,
                               r.consumer, r.min_profit_out, r.max_profit_out, r.group});
        for (const auto& r : t.illegal_economics.rows())
            v.insert(v.end(), {r.profit_group, r.cc_group, r.rc_group, r.lv_min, r.lv_max, r.setup_weeks, r.content,
                               r.populace, r.inherent_costs, r.stock_value, r.size, r.inherent_profit, r.bref, r.setup_cost,
                               r.union_flag, r.capacity, r.liquor, r.stolen, r.cfeit, r.supplier, r.consumer});
        for (const auto* m : {&t.income_groups, &t.running_costs, &t.empty_land_cost, &t.illegal_profit})
            for (std::size_t i = 0; i < m->rows(); ++i)
                for (std::size_t k = 0; k < m->cols(); ++k) v.push_back(m->at(i, k));
        for (int n = 1; n <= static_cast<int>(t.market_share.size()); ++n) v.push_back(t.market_share.factor(n));
        for (const auto x : t.land_value_reductions) v.push_back(x);
        return v;
    };
    const char* const files[] = {"Economics", "RunningCosts", "Income Groups", "Empty Land Cost", "Market Share",
                                 "Land Value Reductions", "Illegal Economics", "Illegal Profit"};
    DataLoadError none;
    const auto stock = goc::data::EconomyTables::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string(), &none);
    EXPECT(stock.has_value());
    if (!stock) return;
    EXPECT_EQ(stock->economics.size(), std::size_t{171});
    EXPECT_EQ(stock->income_groups.rows(), std::size_t{16});
    EXPECT_EQ(stock->income_groups.cols(), std::size_t{41});
    EXPECT_EQ(stock->running_costs.cols(), std::size_t{8});
    EXPECT_EQ(stock->illegal_profit.rows(), std::size_t{27});
    EXPECT_EQ(stock->market_share.size(), std::size_t{40});
    // 0 no line of column names, 1 the names of the columns translated, 2 no comments, 3 one tab where there were
    // several, 4 names in Cyrillic letters and no comments, 5 every field on a line of its own
    for (int edition = 0; edition < 6; ++edition) {
        const fs::path root = fresh_dir("edition");
        for (const char* file : files) {
            std::string out;
            for (std::string line : lines_of(stock_plain((std::string(file) + ".xtx").c_str()))) {
                const bool comment = line.find_first_not_of(" \t\r") != std::string::npos &&
                                     line[line.find_first_not_of(" \t\r")] == '#';
                const bool heads = comment && line.find("bref") != std::string::npos;
                if ((edition == 0 && heads) || (edition >= 2 && edition != 3 && comment)) continue;
                if (edition == 1 && heads) line = "#\t\t\tGewinn\tStadt\r";
                if (edition == 3) {
                    std::string one;
                    for (const char c : line)
                        if (c != '\t' || one.empty() || one.back() != '\t') one += c;
                    line = one;
                }
                if (edition == 4)
                    for (char& c : line) {
                        if (c == '\t') break;
                        if (c >= 'a' && c <= 'z') c = static_cast<char>(0xE0 + (c - 'a'));
                        else if (c >= 'A' && c <= 'Z') c = static_cast<char>(0xC0 + (c - 'A'));
                    }
                if (edition == 5) {   // without the remarks behind the numbers: they would become fields
                    line = line.substr(0, line.find('#'));
                    std::replace(line.begin(), line.end(), '\t', '\n');
                }
                out += line + "\n";
            }
            put(root / "Data" / (std::string(file) + ".xtx"), encoded(out));
        }
        DataLoadError err;
        const auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
        EXPECT(t.has_value());
        if (!t) {
            for (const auto& d : err.details) std::printf("  edition %d: %s\n", edition, d.c_str());
            continue;
        }
        const auto got = numbers(*t), want = numbers(*stock);
        for (std::size_t i = 0; i < std::max(got.size(), want.size()); ++i)
            if (i >= got.size() || i >= want.size() || got[i] != want[i]) {
                std::printf("  edition %d: value %zu of %zu / %zu differs: %lld, %lld\n", edition, i, got.size(), want.size(),
                            i < got.size() ? static_cast<long long>(got[i]) : -1LL, i < want.size() ? static_cast<long long>(want[i]) : -1LL);
                break;
            }
        EXPECT(got == want);
        EXPECT(edition == 4 || t->economics[0].name == stock->economics[0].name);
        EXPECT(t->economics[170].grammar == stock->economics[170].grammar);
        EXPECT(t->illegal_economics[14].grammar == stock->illegal_economics[14].grammar);
    }
}

// B143: a mod's table in the Data folder that nobody can read gives way to the copy beside it; one that can be
// read is used with the mod's own numbers.
GOC_TEST(b143_every_stock_table_is_a_good_one) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    for (const auto& n : kTables) {
        const DataFile f = read_data_file(GOC_GAME_ROOT, std::string("Data\\") + n.txt);
        EXPECT(f.ok());
        const auto st = goc::data::table_state(n.txt, f.text);
        if (st != goc::data::TableState::Good) std::printf("  %s: state %d\n", n.txt, static_cast<int>(st));
        EXPECT(st == goc::data::TableState::Good);
        EXPECT(f.instead_of.empty());
        // The same table as plain text is as good, and half of it is not.
        EXPECT(goc::data::table_state(n.xtx, f.text) == goc::data::TableState::Good);
        EXPECT(goc::data::table_state(n.txt, "<html>not a table</html>") == goc::data::TableState::Broken);
    }
    EXPECT(goc::data::table_state("OrderFailed.txt", "x") == goc::data::TableState::Unknown);
    EXPECT(goc::data::table_state("crime.dat", "x") == goc::data::TableState::Unknown);
}

GOC_TEST(b143_a_broken_table_of_a_mod_gives_way_to_the_copy_beside_it) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    const auto stock_dir = fs::path(GOC_GAME_ROOT) / "Data";
    const auto stock = goc::data::EconomyTables::load_from_dir(stock_dir);
    EXPECT(stock.has_value());
    if (!stock) return;
    const fs::path root = fresh_dir("b143_broken");
    for (const auto& n : kTables) fs::copy_file(stock_dir / n.xtx, root / "Data" / n.xtx);
    const auto economics = [&root] { return read_data_file(root, "Data\\economics.txt"); };
    const auto loads_stock = [&](const char* what) {
        goc::data::reset_retail_names();   // a new start of the game
        DataLoadError err;
        const auto t = goc::data::EconomyTables::load_from_dir(root / "Data", &err);
        const bool ok = t && t->economics.size() == stock->economics.size() &&
                        t->economics[40].inherent_profit == stock->economics[40].inherent_profit &&
                        t->income_groups.at(3, 7) == stock->income_groups.at(3, 7);
        if (!ok) std::printf("  %s: %s\n", what, err.file.c_str());
        return ok;
    };
    EXPECT(economics().decoded && economics().instead_of.empty());

    // Not a table; a table cut off half way; an empty file; another table under this name.
    const std::string text = stock_plain("Economics.xtx");
    for (const std::string& bad : {std::string("Economics for Gangsters, see the readme\n"), text.substr(0, text.size() / 2),
                                   std::string(), stock_plain("RunningCosts.xtx")}) {
        put(root / "Data" / "economics.txt", bad);
        const DataFile f = economics();
        EXPECT(f.ok() && f.decoded);
        EXPECT(f.opened == "Data\\economics.xtx");
        EXPECT(f.instead_of == "Data\\economics.txt");
        EXPECT(f.text == text);
        EXPECT(loads_stock("economics.txt"));
    }
    // ... and it is told, once.
    int told = 0;
    for (const auto& l : goc::data::left_tables()) told += l.file == "Data\\economics.txt" ? 1 : 0;
    EXPECT_EQ(told, 1);
    const goc::data::LeftTable one{"Data\\economics.txt", "Data\\economics.xtx", true};
    EXPECT(goc::game::left_tables_banner({}, true).empty());
    EXPECT(goc::game::left_tables_banner({one}, true) ==
           "DATA\\ECONOMICS.TXT CANNOT BE USED\nTHE COPY BESIDE IT IS READ INSTEAD - SEE LOG.TXT");
    for (const auto& banner : {goc::game::left_tables_banner({{"Data\\Land Value Reductions.txt", "", true}}, true),
                               goc::game::left_tables_banner({one, one}, true)}) {
        const std::size_t cut = banner.find('\n');
        EXPECT(cut != std::string::npos && cut <= 52 && banner.size() - cut - 1 <= 52);   // the status plate's lines
    }

    // Every other table as well, all at once.
    for (const auto& n : kTables) put(root / "Data" / n.txt, "nothing\n");
    EXPECT(loads_stock("all of them"));
    EXPECT(goc::data::HitDamageTables::load_from_dir(root / "Data").has_value());
    EXPECT(goc::data::CrimeTable::load_from_dir(root / "Data").has_value());
    EXPECT(goc::data::GameConstants::load_from_dir(root / "Data").has_value());
    EXPECT(goc::data::check_tables(root).empty());
    // A player who has them plays in a match with one who has not.
    const goc::platform::Vfs with{root}, without{fs::path(GOC_GAME_ROOT)};
    for (const auto& n : kTables)
        EXPECT(goc::game::mp::data_file_hash(with, std::string("Data\\") + n.txt) ==
               goc::game::mp::data_file_hash(without, std::string("Data\\") + n.txt));

    // With nothing beside it the start still stops, and names it.
    fs::remove(root / "Data" / "Economics.xtx");
    DataLoadError err;
    EXPECT(!goc::data::EconomyTables::load_from_dir(root / "Data", &err).has_value());
    EXPECT(err.file == "Data\\economics.txt");
}

GOC_TEST(b143_a_mods_own_numbers_are_read_however_it_was_saved) {
    if (!have_install()) {
        std::printf("  [skip] no install\n");
        return;
    }
    const auto stock_dir = fs::path(GOC_GAME_ROOT) / "Data";
    const auto stock = goc::data::EconomyTables::load_from_dir(stock_dir);
    EXPECT(stock.has_value());
    if (!stock) return;
    const fs::path root = fresh_dir("b143_numbers");
    for (const auto& n : kTables) fs::copy_file(stock_dir / n.xtx, root / "Data" / n.xtx);
    // The mod: the first number of the first row of the running costs becomes 777.
    std::string text = stock_plain("RunningCosts.xtx");
    const std::string first = std::to_string(stock->running_costs.at(0, 0));
    std::size_t at = 0;
    for (int line = 0; line < 200; ++line) {
        const std::size_t end = text.find('\n', at);
        if (end == std::string::npos) break;
        const std::string row = text.substr(at, end - at);
        if (row.rfind(first + "\t", 0) == 0 && std::count(row.begin(), row.end(), '\t') >= 7) break;
        at = end + 1;
    }
    EXPECT(text.compare(at, first.size(), first) == 0);
    text.replace(at, first.size(), "777");
    const auto cost = [&root] {
        goc::data::reset_retail_names();   // each one a new start of the game: a missed name keeps its .xtx spelling
        const auto t = goc::data::EconomyTables::load_from_dir(root / "Data");
        return t ? t->running_costs.at(0, 0) : -1;
    };
    EXPECT(cost() == stock->running_costs.at(0, 0));
    std::string wide = "\xFF\xFE";
    for (const char c : text) (wide += c) += '\0';
    std::string mac;
    for (const char c : text)
        if (c != '\r') mac += c == '\n' ? '\r' : c;
    const fs::path txt = root / "Data" / "RunningCosts.txt", xtx = root / "Data" / "RunningCosts.xtx";
    for (const std::string& saved : {text, "\xEF\xBB\xBF" + text, wide, mac, encoded(text)}) {
        put(txt, saved);
        EXPECT_EQ(cost(), 777);
        EXPECT(read_data_file(root, "Data\\RunningCosts.txt").instead_of.empty());
    }
    fs::remove(txt);
    for (const std::string& saved : {encoded(text), text}) {   // a mod may bring the .xtx, packed or not
        put(xtx, saved);
        EXPECT_EQ(cost(), 777);
    }
}
