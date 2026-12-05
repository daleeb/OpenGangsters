// (2026-12-01, tester report on OpenGangsters 1.1: a modded install
// with plain Data\*.txt tables and no .xtx showed "LOAD FAILED - NEW CITY"):
//  - data::read_data_file ports retail's data open 0x701470 (name as given
//    first; a ".txt" name falls back to the decoded ".xtx"; any other name
//    falls back to the plain ".txt"), names matched without regard to case;
//  - the table loaders say which file failed and why;
//  - log.txt (game/run_log.h): its path, its guards, its cap, the banner.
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
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/app.h"
#include "game/app_assets.h"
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
    // An economics table with no column header.
    put(root / "Data" / "RunningCosts.txt", stock_plain("RunningCosts.xtx"));
    put(root / "Data" / "economics.txt", "171\t8\nBar\t1\t2\n");
    err = {};
    t = goc::data::EconomyTables::load_from_dir((root / "Data").string(), &err);
    EXPECT(!t.has_value());
    EXPECT(err.file == "Data\\economics.txt");
    if (!err.details.empty())
        EXPECT(contains(err.details[0], "no column header line"));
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
