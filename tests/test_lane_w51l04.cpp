// L04 (data loading, 2026-12-02): binary opens through 0x403067's
// ".txt" fallback, the persistent in-place rename of 0x701470, the exact
// locations.dat appearance registry (leading bank, start 0 past the bank, attic tab1),
// the unbounded avenue / rail rolls on the retail map, the command's
// name strings and no joined-name split.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/fire/appearance_gen.h"
#include "core/map/city_gen.h"
#include "core/rng/rng.h"
#include "core/sim/person_identity.h"
#include "assets/pal/palette.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/data_file.h"
#include "data/xtx/token_file.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::DataFile;
using goc::data::read_data_file;
using goc::data::retail_name;

namespace {

fs::path fresh(const std::string& tag) {
    goc::data::reset_retail_names();
    const fs::path d = goctest::temp_fixture_dir("goc_w51l04_" + tag);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d / "Data", ec);
    fs::create_directories(d / "Graphics", ec);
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

std::optional<std::vector<std::uint8_t>> install_bytes(const char* rel) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / rel, std::ios::binary);
    if (!f) return std::nullopt;
    return std::vector<std::uint8_t>{std::istreambuf_iterator<char>(f),
                                     std::istreambuf_iterator<char>()};
}

std::optional<goc::core::World> scene1() {
    const auto raw = install_bytes("Scenarios/Scene1.dat");
    if (!raw) return std::nullopt;
    goc::data::Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// ---- ------------------------------------------------------------------

// A binary name that does not open is re-spelled "...txt" and read PLAIN (@0x701723-0x701754).
GOC_TEST(w51_512_binary_missing_reads_txt_plain) {
    const fs::path root = fresh("b512a");
    put(root / "Graphics" / "shadow.txt", "RAWBYTES");
    DataFile f = read_data_file(root, "graphics\\shadow.spr");
    EXPECT(f.ok());
    EXPECT(f.text == "RAWBYTES");
    EXPECT(!f.decoded);
    put(root / "Graphics" / "shadow.spr", "REALSPR");   // a present .spr wins
    f = read_data_file(root, "graphics\\shadow.spr");
    EXPECT(f.ok() && f.text == "REALSPR");
}

GOC_TEST(w51_512_locations_dat_and_tyl_share_one_txt_fallback) {
    const fs::path root = fresh("b512b");
    put(root / "Graphics" / "Map Graphics" / "locations.txt", "SHARED");
    const DataFile a = read_data_file(root, "graphics\\Map Graphics\\locations.dat");
    const DataFile b = read_data_file(root, "graphics\\Map Graphics\\locations.tyl");
    EXPECT(a.ok() && b.ok());
    EXPECT(a.text == "SHARED" && b.text == "SHARED");
}

GOC_TEST(w51_512_street_files_through_rule) {
    const fs::path root = fresh("b512c");
    // Neither street.ver nor street.hor: both fall to street.txt (plain), found case-blind.
    put(root / "Data" / "STREET.TXT", "Main Street  \nElm Street\n");
    std::vector<std::string> ver, hor;
    EXPECT(goc::core::load_street_pools((root / "Data").string(), ver, hor));
    EXPECT_EQ(ver.size(), 2u);
    EXPECT(!ver.empty() && ver[0] == "Main Street");   // trailing spaces trimmed
    EXPECT_EQ(hor.size(), 2u);
    goc::data::reset_retail_names();
}

GOC_TEST(w51_512_scenario_dat_falls_back_to_txt) {
    const fs::path root = fresh("b512d");
    put(root / "Scenarios" / "Foo.txt", "SCEN");
    const DataFile f = read_data_file(root, "Scenarios\\Foo.dat");
    EXPECT(f.ok() && f.text == "SCEN");
}

// ---- ------------------------------------------------------------------

GOC_TEST(w51_513_txt_appearing_mid_run_is_ignored_after_fallback) {
    const fs::path root = fresh("b513a");
    put(root / "Data" / "x.xtx", encoded("CODED"));
    auto& n = retail_name(0x700001, "Data\\x.txt");
    DataFile f = read_data_file(root, n);
    EXPECT(f.ok() && f.text == "CODED" && f.decoded);
    EXPECT(n.spelling == "Data\\x.xtx");            // rewritten in place, kept
    put(root / "Data" / "x.txt", "PLAIN");           // appears later: ignored
    f = read_data_file(root, n);
    EXPECT(f.ok() && f.text == "CODED");
    goc::data::reset_retail_names();
    EXPECT(n.spelling == "Data\\x.txt");             // the test hook restores
}

GOC_TEST(w51_513_both_missing_alternates_txt_xtx) {
    const fs::path root = fresh("b513b");
    auto& n = retail_name(0x700002, "Data\\y.txt");
    EXPECT(!read_data_file(root, n).ok());
    EXPECT(n.spelling == "Data\\y.xtx");             // the rename stays on failure
    EXPECT(!read_data_file(root, n).ok());
    EXPECT(n.spelling == "Data\\y.txt");
    EXPECT(!read_data_file(root, n).ok());
    EXPECT(n.spelling == "Data\\y.xtx");
    goc::data::reset_retail_names();
}

GOC_TEST(w51_513_scenario_and_new_city_literals_independent) {
    const fs::path root = fresh("b513c");
    auto& scen = retail_name(0x79B068, "Data\\economics.txt");   // 0x450F80's literal
    auto& city = retail_name(0x7C0698, "Data\\economics.txt");   // 0x72BA90's literal
    (void)read_data_file(root, scen);
    EXPECT(scen.spelling == "Data\\economics.xtx");
    EXPECT(city.spelling == "Data\\economics.txt");
    goc::data::reset_retail_names();
}

GOC_TEST(w51_513_stack_buffer_names_do_not_persist) {
    const fs::path root = fresh("b513d");
    put(root / "Tutorials" / "Tutorial1.xtx", encoded("T1"));
    DataFile f = read_data_file(root, "Tutorials\\Tutorial1.txt");   // a wsprintfA buffer
    EXPECT(f.ok() && f.text == "T1");
    put(root / "Tutorials" / "Tutorial1.txt", "PLAIN");
    f = read_data_file(root, "Tutorials\\Tutorial1.txt");            // rebuilt: .txt first
    EXPECT(f.ok() && f.text == "PLAIN");
}

GOC_TEST(w51_513_in_dir_form_keeps_the_prefix) {
    const fs::path root = fresh("b513e");
    put(root / "Data" / "z.xtx", encoded("Z"));
    auto& n = retail_name(0x700003, "Data\\z.txt");
    const DataFile f = goc::data::read_data_file_in_dir(root / "Data", n);
    EXPECT(f.ok() && f.text == "Z");
    EXPECT(n.spelling == "Data\\z.xtx");
    goc::data::reset_retail_names();
}

// ---- ------------------------------------------------------------------

GOC_TEST(w51_514_int_reader_contract) {
    using goc::data::TokenFile;
    std::int32_t v = 99;
    {   // "12x": 12 and ok (a digit was read); the 'x' is left for the next read, which fails
        const std::string t = "12x 5";
        TokenFile f(t);
        EXPECT(f.read_int(v) && v == 12);
        std::int32_t w = 7;
        EXPECT(!f.read_int(w));
        EXPECT_EQ(w, 0);
    }
    {   // "x": 0, fails, one character consumed
        const std::string t = "x";
        TokenFile f(t);
        EXPECT(!f.read_int(v));
        EXPECT_EQ(v, 0);
    }
    {   // "-": no digits, fails
        const std::string t = "-";
        TokenFile f(t);
        EXPECT(!f.read_int(v));
    }
    {   // a comment line, then the number; negative numbers
        const std::string t = "#c\r\n-34 7";
        TokenFile f(t);
        EXPECT(f.read_int(v) && v == -34);
        EXPECT(f.read_int(v) && v == 7);
    }
    {   // a CR-only comment eats one character of the next line (0x701910 L19 / L30)
        const std::string t = "#c\r9 8";
        TokenFile f(t);
        EXPECT(f.read_int(v) && v == 8);   // the '9' was eaten after the CR
    }
    {   // at the end: 0 and fails
        const std::string t = "";
        TokenFile f(t);
        EXPECT(!f.read_int(v));
        EXPECT_EQ(v, 0);
    }
}

GOC_TEST(w51_514_string_token_keeps_spaces_splits_tabs) {
    using goc::data::TokenFile;
    const std::string t = "Big Tony  \tNext\nLast";
    TokenFile f(t);
    std::string s;
    EXPECT(f.read_string(s) && s == "Big Tony  ");   // spaces kept, trailing ones too
    EXPECT(f.read_string(s) && s == "Next");           // a TAB ends the token
    EXPECT(f.read_string(s) && s == "Last");
}

GOC_TEST(w51_514_game_pal_without_magic_loads) {
    // 0x62CB30: three skip-line reads, then 256 x 3 bytes; no magic, count ignored.
    std::string t = "NOPE\n0100\n999\n";
    for (int i = 0; i < 256; ++i)
        t += std::to_string(i) + " " + std::to_string(255 - i) + " 7\n";
    const std::vector<std::uint8_t> bytes(t.begin(), t.end());
    const auto pal = goc::assets::Palette::parse_jasc(bytes);
    EXPECT(pal.has_value());
    if (!pal) return;
    EXPECT_EQ(pal->entries()[0].a, 0);
    EXPECT_EQ(pal->entries()[10].r, 10);
    EXPECT_EQ(pal->entries()[10].g, 245);
    EXPECT_EQ(pal->entries()[255].b, 7);
}

// ---- ------------------------------------------------------------------

namespace {
struct Counting final : goc::core::IRng {
    std::uint32_t next_u32() override { return ++draws; }
    void seed(std::uint32_t) override {}
    int draws = 0;
};

goc::core::AppearanceRegistry tiny_registry() {
    goc::core::AppearanceRegistry r;
    r.type_starts = {0, 2};   // category 0 starts at 0, category 1 at 2
    for (std::uint16_t i = 0; i < 6; ++i) {
        goc::core::AppearanceTemplate t;
        t.base = static_cast<std::uint16_t>(100 + i);
        t.variants = {0};
        r.templates.push_back(t);
    }
    goc::core::AppearanceGroup g;
    g.tab0 = {10, 11};
    g.tab1 = {20};
    g.tab2 = {30, 31};
    r.groups.push_back(g);
    r.lut_a = {1, 2, 3};
    r.lut_b = {4, 5, 6};
    return r;
}
}  // namespace

GOC_TEST(w51_516_out_of_range_category_uses_start_0) {
    const auto reg = tiny_registry();
    goc::core::Cell c;
    Counting rng;
    // Category 9 is past the 2-entry bank: 0x726C40 takes start 0, template = kind.
    EXPECT(goc::core::generate_level_stack(c, 9, 3, 2, 0, nullptr, reg, rng));
    EXPECT_EQ(c.word_0c, 3);
    goc::core::Cell d;
    EXPECT(goc::core::generate_level_stack(d, 1, 3, 2, 0, nullptr, reg, rng));
    EXPECT_EQ(d.word_0c, 5);   // category 1 -> start 2
}

GOC_TEST(w51_516_attic_build_uses_tab1) {
    const auto reg = tiny_registry();
    goc::core::Cell c;
    Counting rng;
    // attic = 1, a5 = 2: n = a5 + 3; draws 0x16B, 0x16C, 0x16D, 2 x 0x170, 0x171, 0x172, 0x173.
    EXPECT(goc::core::generate_level_stack(c, 0, 0, 2, 1, nullptr, reg, rng));
    EXPECT_EQ(c.levels.size(), 5u);
    EXPECT(c.levels.size() == 5u && c.levels[3] == 20);   // the attic seats from tab1
    EXPECT_EQ(rng.draws, 3 + 2 + 1 + 1 + 1);
}

GOC_TEST(w51_516_type_starts_from_leading_bank) {
    const auto raw = install_bytes("Graphics/Map Graphics/locations.dat");
    if (!raw) { std::printf("  (no install - skip)\n"); return; }
    const auto reg = goc::core::AppearanceRegistry::parse_locations(*raw);
    EXPECT(reg.has_value());
    const std::vector<std::int32_t> stock{0,   95,  95,  95,  245, 245, 245,
                                          246, 249, 263, 267, 270, 306, 307};
    EXPECT(reg && reg->type_starts == stock);
    EXPECT(reg && reg->templates.size() == 308u);
    EXPECT(reg && reg->groups.size() == 18u);
}

// ---- ------------------------------------------------------------------

GOC_TEST(w51_518_stock_seeds_have_no_minus_one_avenue) {
    // The retail map's avenue and rail rolls have no try cap and no -1 outcome
    // (0x5330C0 f.843-862 / f.941-1028): every record is a block in its window.
    const fs::path root(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root, ec)) { std::printf("  (no install - skip)\n"); return; }
    auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) { std::printf("  (no tables - skip)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        goc::core::CityGenParams p;
        p.seed = seed;
        const auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
        EXPECT(r.has_value());
        if (!r) continue;
        for (int i = 0; i < 4; ++i) {
            EXPECT(r->avenue_cols[static_cast<std::size_t>(i)] >= 0);
            EXPECT(r->avenue_rows[static_cast<std::size_t>(i)] >= 0);
        }
    }
}

// ---- ------------------------------------------------------------------

GOC_TEST(w51_519_scene1_command_strings) {
    auto w = scene1();
    if (!w) { std::printf("  (no install - skip)\n"); return; }
    const auto b1 = w->designated_boss_index1(0);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    const auto& e = w->entities().all()[b1 - 1];
    EXPECT(e.name_first == "Vincente");
    EXPECT(e.name_nick == "Redneck");
    EXPECT(e.name_last == "Fresco");
    goc::core::PersonName pn;
    EXPECT(goc::core::person_name_parts(nullptr, e, pn));
    EXPECT(pn.first == "Vincente" && pn.nick == "Redneck" && pn.sur == "Fresco");
    EXPECT(w->news_person_nick_sur(b1 - 1).empty() ||
           w->news_person_nick_sur(b1 - 1) == "\"Redneck\" Fresco");
}

GOC_TEST(w51_519_refill_restores_stripped_command_strings) {
    auto w = scene1();
    if (!w) { std::printf("  (no install - skip)\n"); return; }
    const auto b1 = w->designated_boss_index1(0);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    auto& e = w->entities_mutable().all_mutable()[b1 - 1];
    e.name_first.clear();
    e.name_nick.clear();
    e.name_last.clear();
    w->refill_authored_command_names();
    EXPECT(e.name_first == "Vincente" && e.name_last == "Fresco");
}

GOC_TEST(w51_519_no_split_left) {
    for (std::uint32_t seed = 1; seed <= 1000; ++seed) {
        std::string f, s;
        goc::core::identity_fallback_parts(seed, f, s);
        EXPECT(goc::core::identity_fallback_name(seed) == f + " " + s);
        EXPECT(!f.empty() && !s.empty());
    }
}
